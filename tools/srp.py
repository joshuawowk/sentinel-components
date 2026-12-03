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
    tools/srp.py --port /dev/ttyACM0 cc info                   # CC1101 module (srp_cc1101.h)
    tools/srp.py --port /dev/ttyACM0 cc sweep 425e6 25e3 1001 [seconds]
    tools/srp.py --port /dev/ttyACM0 cc rssi 433.92e6 [seconds]
    tools/srp.py --port /dev/ttyACM0 cc pulses 433.92e6 [seconds]
    tools/srp.py --port /dev/ttyACM0 cc packets [seconds]
    tools/srp.py --port /dev/ttyACM0 cc stop
    tools/srp.py --port /dev/ttyACM0 nrf info                  # nRF24 module (srp_nrf24.h)
    tools/srp.py --port /dev/ttyACM0 nrf scan [first last] [seconds]    # one number: seconds
    tools/srp.py --port /dev/ttyACM0 nrf carrier 40 [seconds]
    tools/srp.py --port /dev/ttyACM0 nrf packets [seconds]
    tools/srp.py --port /dev/ttyACM0 nrf stop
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
T_CC_INFO, T_CC_CONFIG, T_CC_SWEEP, T_CC_PACKETS, T_CC_PULSES, T_CC_RSSI, T_CC_TX, T_CC_STOP = range(0x50, 0x58)
T_NRF_INFO, T_NRF_CONFIG, T_NRF_SCAN, T_NRF_PACKETS, T_NRF_CARRIER, T_NRF_TX, T_NRF_STOP = range(0x58, 0x5F)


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
            for flags, t, seq, pl in self.parser.feed(self.ser.read(4096)):
                if flags & F_EVENT:
                    self.events.append((t, pl))
                elif flags & F_REPLY and t == mtype and seq == self.seq:
                    if flags & F_ERROR:
                        code = pl[0] if pl else 7
                        text = pl[1:].decode(errors="replace")
                        raise RadioError(ERRORS.get(code, "error %d" % code) + (": " + text if text else ""))
                    return pl
        raise RadioError("no answer from the C5")

    def watch(self, seconds):
        """Collect events for a while (and those that came with replies)."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            for flags, t, seq, pl in self.parser.feed(self.ser.read(4096)):
                if flags & F_EVENT:
                    self.events.append((t, pl))
        out, self.events = self.events, []
        return out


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


def show_cc_event(t, pl):
    """One CC1101 event as a line (layouts in sapp_radio/shared/srp_cc1101.h)."""
    if t == T_CC_SWEEP and len(pl) >= 16:
        sweep, start, step, total, first, n = struct.unpack_from("<HIIHHH", pl)
        v = struct.unpack_from("<%dh" % n, pl, 16)
        peak = max(range(n), key=lambda i: v[i])
        print("sweep %d: points %d-%d of %d, peak %.1f dBm at %.4f MHz, floor %.1f dBm" %
              (sweep, first, first + n - 1, total, v[peak] / 2, (start + (first + peak) * step) / 1e6,
               sorted(v)[n // 2] / 2))
    elif t == T_CC_RSSI and len(pl) >= 12:
        t_ms, freq, every, n = struct.unpack_from("<IIHH", pl)
        v = struct.unpack_from("<%dh" % n, pl, 12)
        print("rssi %.4f MHz: %s dBm" % (freq / 1e6, " ".join("%.1f" % (x / 2) for x in v)))
    elif t == T_CC_PULSES and len(pl) >= 12:
        t_ms, freq, rssi, n = struct.unpack_from("<IIhH", pl)
        us = struct.unpack_from("<%dH" % n, pl, 12)
        print("burst at %u ms, %.1f dBm, %d durations: %s%s" %
              (t_ms, rssi / 2, n, " ".join(str(x) for x in us[:24]), " ..." if n > 24 else ""))
    elif t == T_CC_PACKETS and len(pl) >= 10:
        t_ms, rssi, lqi, crc, n = struct.unpack_from("<IhBBH", pl)
        print("packet at %u ms, %.1f dBm, LQI %d, CRC %s: %s" %
              (t_ms, rssi / 2, lqi, {0: "bad", 1: "good"}.get(crc, "-"), pl[10:10 + n].hex()))
    elif t == T_CC_TX and len(pl) >= 8:
        sent, n, air = struct.unpack_from("<HHI", pl)
        print("sent %d x %d bytes in %d ms" % (sent, n, air))
    else:
        print("event 0x%02x, %d bytes" % (t, len(pl)))


def cc_command(link, args):
    sub = args[0] if args else "info"
    num = lambda i, d: float(args[i]) if len(args) > i else d
    if sub == "info":
        pl = link.call(T_CC_INFO)
        part, ver, job, marc, freq, lo, hi, pk, bu, tx = struct.unpack_from("<BBBBIIIIII", pl)
        print("CC1101 partnum 0x%02x version 0x%02x, job 0x%02x, state %d, %.4f MHz, rated %.1f-%.1f MHz, "
              "%d packets, %d bursts, %d sent" % (part, ver, job, marc, freq / 1e6, lo / 1e6, hi / 1e6, pk, bu, tx))
        return
    if sub == "stop":
        link.call(T_CC_STOP)
        print("stopped")
        return
    if sub == "sweep":
        start, step, count = int(num(1, 425e6)), int(num(2, 25e3)), int(num(3, 1001))
        link.call(T_CC_SWEEP, struct.pack("<IIHHIH", start, step, count, 0, 58000, 0))
        secs = num(4, 5)
    elif sub == "rssi":
        link.call(T_CC_RSSI, struct.pack("<IIHH", int(num(1, 433.92e6)), 0, 50, 10))
        secs = num(2, 5)
    elif sub == "pulses":
        link.call(T_CC_PULSES, struct.pack("<IIhHHH", int(num(1, 433.92e6)), 270000, 0, 0, 0, 0))
        secs = num(2, 10)
    elif sub == "packets":
        link.call(T_CC_PACKETS, b"\x01")
        secs = num(1, 10)
    else:
        raise RadioError("cc: info, sweep, rssi, pulses, packets or stop")
    for t, pl in link.watch(secs):
        show_cc_event(t, pl)
    link.call(T_CC_STOP)


def nrf_scan_req(first, last, dwell_us=0, samples=20, repeat=0):
    """SRP_T_NRF_SCAN request, srp_nrf_scan_t (7 bytes)."""
    return struct.pack("<BBHBH", first, last, dwell_us, samples, repeat)


def nrf_carrier_req(channel, interval_ms=20, batch=50, samples=50):
    """SRP_T_NRF_CARRIER request, srp_nrf_carrier_req_t (6 bytes)."""
    return struct.pack("<BHHB", channel, interval_ms, batch, samples)


def show_nrf_event(t, pl):
    """One nRF24 event as a line (layouts in sapp_radio/shared/srp_nrf24.h)."""
    if t == T_NRF_SCAN and len(pl) >= 5:
        sweep, first, n, samples = struct.unpack_from("<HBBB", pl)
        hits = pl[5:5 + n]
        busy = sorted(((h, first + i) for i, h in enumerate(hits) if h), reverse=True)[:6]
        print("sweep %d: channels %d-%d, %d passes, %s" % (
            sweep, first, first + n - 1, samples,
            ", ".join("ch %d (%d MHz) %d%%" % (ch, 2400 + ch, 100 * h // samples) for h, ch in busy)
            if busy else "quiet"))
    elif t == T_NRF_CARRIER and len(pl) >= 8:
        t_ms, ch, samples, n = struct.unpack_from("<IBBH", pl)
        hits = pl[8:8 + n]
        print("carrier ch %d (%d MHz) at %u ms: %s of %d" % (ch, 2400 + ch, t_ms, " ".join(str(h) for h in hits), samples))
    elif t == T_NRF_PACKETS and len(pl) >= 7:
        t_ms, pipe, rpd, n = struct.unpack_from("<IBBB", pl)
        print("packet at %u ms, pipe %d, RPD %d: %s" % (t_ms, pipe, rpd, pl[7:7 + n].hex()))
    elif t == T_NRF_TX and len(pl) >= 8:
        sent, acked, retries, lost = struct.unpack_from("<HHHH", pl)
        print("sent %d, acked %d, retries %d, lost %d" % (sent, acked, retries, lost))
    else:
        print("event 0x%02x, %d bytes" % (t, len(pl)))


def nrf_command(link, args):
    sub = args[0] if args else "info"
    num = [float(a) for a in args[1:]]
    if sub == "info":
        pl = link.call(T_NRF_INFO)
        plus, st, job, ch, rf, cfg, pk, ok, fail = struct.unpack_from("<BBBBBBIII", pl)
        print("nRF24%s status 0x%02x, job 0x%02x, channel %d (%d MHz), RF_SETUP 0x%02x, CONFIG 0x%02x, "
              "%d packets, %d sent, %d failed" % ("L01+" if plus else "", st, job, ch, 2400 + ch, rf, cfg, pk, ok, fail))
        return
    if sub == "stop":
        link.call(T_NRF_STOP)
        print("stopped")
        return
    if sub == "scan":
        first, last = (int(num[0]), int(num[1])) if len(num) >= 2 else (0, 125)
        link.call(T_NRF_SCAN, nrf_scan_req(first, last))
        secs = num[2] if len(num) >= 3 else num[0] if len(num) == 1 else 5
    elif sub == "carrier" and num:
        link.call(T_NRF_CARRIER, nrf_carrier_req(int(num[0])))
        secs = num[1] if len(num) > 1 else 5
    elif sub == "packets":
        link.call(T_NRF_PACKETS, b"\x01")
        secs = num[0] if num else 10
    else:
        raise RadioError("nrf: info, scan, carrier CH, packets or stop")
    for t, pl in link.watch(secs):
        show_nrf_event(t, pl)
    link.call(T_NRF_STOP)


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
    # nRF24 payloads: the layouts that tests/host/test_nrf24.c checks in C
    check(nrf_scan_req(0, 125, 300, 20, 5).hex() == "007d2c01140500", "nrf scan request")
    check(nrf_carrier_req(40, 20, 100, 50).hex() == "281400640032", "nrf carrier request")
    check(struct.calcsize("<BBBBBBIII") == 18, "nrf info size")
    check(struct.calcsize("<HHHH") == 8, "nrf txdone size")
    print("selftest: %s" % ("ok" if fails == 0 else "%d failed" % fails))
    return 1 if fails else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port of the C5 (bench build: its USB port)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("cmd", choices=["hello", "ping", "stat", "region", "mode", "reboot", "cc", "nrf", "selftest"])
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
        elif a.cmd == "cc":
            cc_command(link, a.args)
        elif a.cmd == "nrf":
            nrf_command(link, a.args)
    except RadioError as e:
        print("error:", e)
        return 1
    for t, pl in link.events:
        print("event 0x%02x, %d bytes" % (t, len(pl)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
