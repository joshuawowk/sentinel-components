#!/usr/bin/env python3
"""Talk to the C5 radio service from a PC (Sentinel radio protocol, sapp_radio/shared/srp.h).

For bench tests of firmware/c5_radio without a Tab5: flash the bench build (sdkconfig.bench),
which carries the protocol on the C5's own USB port, then

    tools/srp.py --port /dev/ttyACM0 hello
    tools/srp.py --port /dev/ttyACM0 ping 100 2048
    tools/srp.py --port /dev/ttyACM0 stat
    tools/srp.py --port /dev/ttyACM0 region us|lab [--sold]
    tools/srp.py --port /dev/ttyACM0 mode idle
    tools/srp.py --port /dev/ttyACM0 reboot
    tools/srp.py selftest            # codec checks against the C encoder's bytes; no device

A UART build can be reached the same way through a USB-UART adapter on the C5's link pins
(--baud 115200, the boot rate).
"""
import argparse
import struct
import sys
import time
import zlib

SYNC = b"\xa5\xc3"
VERSION = 1
F_REPLY, F_ERROR, F_EVENT = 0x1, 0x2, 0x4
MAX_PAYLOAD = 2048
T_HELLO, T_PING, T_STATUS, T_SET_BAUD, T_REBOOT, T_SET_REGION, T_SET_MODE, T_LOG = 1, 2, 3, 4, 5, 6, 7, 0x7F
ERRORS = {1: "unknown message", 2: "bad request", 3: "busy", 4: "not allowed", 5: "not in this C5 firmware",
          6: "module not fitted", 7: "C5 internal error", 8: "radio mode not running"}
MODES = ["idle", "802.15.4", "thread-rcp", "wifi", "ble", "esp-now"]
REGIONS = {0: "none", 1: "US/Canada", 2: "Licensed Laboratory"}


def crc8(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = ((c << 1) ^ 0x07) & 0xFF if c & 0x80 else (c << 1) & 0xFF
    return c


def encode(flags, mtype, seq, payload=b""):
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload too long")
    hdr = bytes([(VERSION << 4) | (flags & 0x0F), mtype, seq]) + struct.pack("<H", len(payload))
    hdr += bytes([crc8(hdr)])
    body = hdr + payload
    return SYNC + body + struct.pack("<I", zlib.crc32(body) & 0xFFFFFFFF)


class Parser:
    """Byte-stream parser with the same resync rules as srp.c."""

    def __init__(self):
        self.buf = bytearray()
        self.skipped = 0
        self.bad = 0

    def feed(self, data):
        self.buf += data
        out = []
        while self.buf:
            i = self.buf.find(SYNC[:1])
            if i != 0:
                k = len(self.buf) if i < 0 else i
                self.skipped += k
                del self.buf[:k]
                continue
            if len(self.buf) < 2:
                break
            if self.buf[1] != SYNC[1]:
                self.skipped += 1
                del self.buf[:1]
                continue
            if len(self.buf) < 8:
                break
            length = struct.unpack_from("<H", self.buf, 5)[0]
            if crc8(self.buf[2:7]) != self.buf[7] or self.buf[2] >> 4 != VERSION or length > MAX_PAYLOAD:
                self.bad += 1
                self.skipped += 1
                del self.buf[:1]
                continue
            need = 12 + length
            if len(self.buf) < need:
                break
            body = bytes(self.buf[2:8 + length])
            if zlib.crc32(body) & 0xFFFFFFFF != struct.unpack_from("<I", self.buf, 8 + length)[0]:
                self.bad += 1
                self.skipped += 1
                del self.buf[:1]
                continue
            out.append((self.buf[2] & 0x0F, self.buf[3], self.buf[4], bytes(self.buf[8:8 + length])))
            del self.buf[:need]
        return out


class RadioError(Exception):
    pass


class Link:
    def __init__(self, port, baud=115200):
        import serial  # pyserial
        self.ser = serial.Serial(port, baud, timeout=0.05)
        self.parser = Parser()
        self.seq = 0
        self.events = []

    def call(self, mtype, payload=b"", timeout=0.5):
        self.seq = (self.seq + 1) & 0xFF
        self.ser.write(encode(0, mtype, self.seq, payload))
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            # Read what has arrived, or wait for one byte: read(4096) would wait out the timeout.
            data = self.ser.read(max(1, self.ser.in_waiting))
            for flags, t, seq, pl in self.parser.feed(data):
                if flags & F_EVENT:
                    self.events.append((t, pl))
                elif flags & F_REPLY and t == mtype and seq == self.seq:
                    if flags & F_ERROR:
                        code = pl[0] if pl else 7
                        text = pl[1:].decode(errors="replace")
                        raise RadioError(ERRORS.get(code, "error %d" % code) + (": " + text if text else ""))
                    return pl
        raise RadioError("no answer from the C5")


def parse_hello(pl):
    major, minor = pl[0], pl[1]
    mac = ":".join("%02x" % b for b in pl[2:8])
    caps, max_payload, max_baud, region, mode = struct.unpack_from("<IHIBB", pl, 8)
    fw = pl[20:52].split(b"\0")[0].decode(errors="replace")
    return dict(proto="%d.%d" % (major, minor), mac=mac, caps="0x%08x" % caps, max_payload=max_payload,
                max_baud=max_baud, region=REGIONS.get(region, "?"), mode=MODES[mode] if mode < len(MODES) else "?",
                firmware=fw)


def parse_status(pl):
    keys = ("uptime_ms", "free_heap", "min_free_heap", "rx_frames", "rx_bad", "rx_skipped", "baud")
    vals = struct.unpack_from("<7I3B", pl, 0)
    d = dict(zip(keys, vals[:7]))
    d.update(mode=MODES[vals[7]] if vals[7] < len(MODES) else "?", region=REGIONS.get(vals[8], "?"),
             reset_reason=vals[9])
    return d


def selftest():
    fails = 0

    def check(cond, what):
        nonlocal fails
        if not cond:
            fails += 1
            print("FAIL", what)

    check(crc8(b"123456789") == 0xF4, "crc8")
    check(zlib.crc32(b"123456789") == 0xCBF43926, "crc32")
    # bytes from the C encoder (sapp_radio/shared/srp.c)
    check(encode(0, T_PING, 1, b"hi").hex() == "a5c310020102005f6869702e30c1", "ping frame")
    check(encode(F_REPLY | F_ERROR, T_SET_REGION, 0x80, b"\x04no").hex() == "a5c31306800300d4046e6f3347e533",
          "error frame")
    p = Parser()
    stream = b"ESP-ROM:esp32c5\r\n" + encode(F_EVENT, T_HELLO, 0, bytes(52)) + b"\xa5\xc3\x10junk" + \
        encode(F_REPLY, T_PING, 7, b"x" * MAX_PAYLOAD)
    frames = []
    for i in range(0, len(stream), 7):
        frames += p.feed(stream[i:i + 7])
    check([f[1] for f in frames] == [T_HELLO, T_PING], "parser frames")
    check(frames[1][3] == b"x" * MAX_PAYLOAD, "parser payload")
    print("selftest: %s" % ("ok" if fails == 0 else "%d failed" % fails))
    return 1 if fails else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port of the C5 (bench build: its USB port)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("cmd", choices=["hello", "ping", "stat", "region", "mode", "reboot", "selftest"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--sold", action="store_true", help="region: mark the unit as sold")
    a = ap.parse_args()
    if a.cmd == "selftest":
        return selftest()
    if not a.port:
        ap.error("--port is needed")
    link = Link(a.port, a.baud)
    try:
        if a.cmd == "hello":
            for k, v in parse_hello(link.call(T_HELLO, bytes([1, 0]))).items():
                print("%-12s %s" % (k, v))
        elif a.cmd == "ping":
            count = int(a.args[0]) if a.args else 10
            size = int(a.args[1]) if len(a.args) > 1 else 32
            data = bytes((i * 13 + 1) & 0xFF for i in range(size))
            times = []
            for _ in range(count):
                t0 = time.perf_counter()
                if link.call(T_PING, data) != data:
                    raise RadioError("ping came back different")
                times.append((time.perf_counter() - t0) * 1e6)
            print("%d of %d, %d bytes, min %.0f us, avg %.0f us, max %.0f us" %
                  (len(times), count, size, min(times), sum(times) / len(times), max(times)))
        elif a.cmd == "stat":
            for k, v in parse_status(link.call(T_STATUS)).items():
                print("%-14s %s" % (k, v))
        elif a.cmd == "region":
            region = {"us": 1, "lab": 2}[a.args[0]]
            now = link.call(T_SET_REGION, bytes([region, 1 if a.sold else 0]))
            print("region:", REGIONS.get(now[0], "?"))
        elif a.cmd == "mode":
            now = link.call(T_SET_MODE, bytes([MODES.index(a.args[0])]), timeout=2.0)
            print("mode:", MODES[now[0]])
        elif a.cmd == "reboot":
            link.call(T_REBOOT)
            print("restarting")
    except RadioError as e:
        print("error:", e)
        return 1
    for t, pl in link.events:
        print("event 0x%02x, %d bytes" % (t, len(pl)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
