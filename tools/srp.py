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
T_154_CONFIG, T_154_RX, T_154_ED_SCAN, T_154_TX, T_154_STATS = 0x10, 0x11, 0x12, 0x13, 0x14
CH_MIN, CH_MAX = 11, 26
TX_RESULTS = ["sent", "no ack", "channel busy", "aborted", "timeout"]
LINKTYPE_IEEE802_15_4_WITHFCS = 195
ERRORS = {1: "unknown message", 2: "bad request", 3: "busy", 4: "not allowed", 5: "not in this C5 firmware",
          6: "module not fitted", 7: "C5 internal error", 8: "radio mode not running"}
MODES = ["idle", "802.15.4", "thread-rcp", "wifi", "ble", "esp-now"]
REGIONS = {0: "none", 1: "US/Canada", 2: "Licensed Laboratory"}
T_CC_INFO, T_CC_CONFIG, T_CC_SWEEP, T_CC_PACKETS, T_CC_PULSES, T_CC_RSSI, T_CC_TX, T_CC_STOP = range(0x50, 0x58)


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
            reply = None
            # Read what has arrived, or wait for one byte: read(4096) would wait out the timeout.
            data = self.ser.read(max(1, self.ser.in_waiting))
            # take the whole batch: an event can follow the reply in the same read
            for flags, t, seq, pl in self.parser.feed(data):
                if flags & F_EVENT:
                    self.events.append((t, pl))
                elif flags & F_REPLY and t == mtype and seq == self.seq:
                    reply = (flags, pl)
            if reply:
                flags, pl = reply
                if flags & F_ERROR:
                    code = pl[0] if pl else 7
                    text = pl[1:].decode(errors="replace")
                    raise RadioError(ERRORS.get(code, "error %d" % code) + (": " + text if text else ""))
                return pl
        raise RadioError("no answer from the C5")

    def pump(self, seconds):
        """Read for `seconds`; returns the events (type, payload) that came, calls' included."""
        end = time.monotonic() + seconds
        while True:
            for flags, t, seq, pl in self.parser.feed(self.ser.read(max(1, self.ser.in_waiting))):
                if flags & F_EVENT:
                    self.events.append((t, pl))
            if time.monotonic() >= end:
                break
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
    for t, pl in link.pump(secs):
        show_cc_event(t, pl)
    link.call(T_CC_STOP)


def fcs(data):
    """The IEEE 802.15.4 FCS: CRC-16/KERMIT (reflected 0x8408, init 0), sent low byte first."""
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0x8408 if c & 1 else c >> 1
    return c


def build_154_config(channel, dbm, flags=0, pan_id=0xFFFF, short_addr=0xFFFF):
    return struct.pack("<BbBBHH", channel, dbm, flags, 0, pan_id, short_addr)


def parse_154_config(pl):
    if len(pl) < 8:
        raise RadioError("config reply too short")
    channel, dbm, flags, _, pan_id, short_addr = struct.unpack_from("<BbBBHH", pl, 0)
    return dict(channel=channel, tx_dbm=dbm, flags=flags, pan_id="0x%04x" % pan_id, short_addr="0x%04x" % short_addr)


def parse_154_frame(pl):
    """A 154_RX event: the C5's microsecond clock, RSSI, LQI, channel, flags and the PSDU."""
    if len(pl) < 9 or pl[8] == 0 or pl[8] > 127 or len(pl) < 9 + pl[8]:
        raise RadioError("frame event too short")
    ts, rssi, lqi, channel, flags, n = struct.unpack_from("<IbBBBB", pl, 0)
    return dict(ts=ts, rssi=rssi, lqi=lqi, channel=channel, flags=flags, psdu=bytes(pl[9:9 + n]))


def build_154_ed_req(mask, dwell_ms):
    return struct.pack("<IH", mask, dwell_ms)


def parse_154_ed(pl):
    """A 154_ED_SCAN event: a list of (channel, dBm)."""
    if len(pl) < 1 or pl[0] > 16 or len(pl) < 1 + 2 * pl[0]:
        raise RadioError("scan event too short")
    out = []
    for i in range(pl[0]):
        ch, dbm = struct.unpack_from("<Bb", pl, 1 + 2 * i)
        if not CH_MIN <= ch <= CH_MAX:
            raise RadioError("scan event names channel %d" % ch)
        out.append((ch, dbm))
    return out


def parse_154_stats(pl):
    if len(pl) < 22:
        raise RadioError("stats reply too short")
    keys = ("rx_frames", "rx_dropped", "rx_bad_fcs", "tx_frames", "tx_failed", "channel", "receiving")
    return dict(zip(keys, struct.unpack_from("<5IBB", pl, 0)))


def parse_channels(spec):
    """'11-26', '15' or '11,15,20-22' -> the channel mask (bit n = channel n)."""
    mask = 0
    for part in spec.split(","):
        lo, _, hi = part.partition("-")
        lo, hi = int(lo), int(hi or lo)
        if not CH_MIN <= lo <= hi <= CH_MAX:
            raise ValueError("channels are %d-%d" % (CH_MIN, CH_MAX))
        for ch in range(lo, hi + 1):
            mask |= 1 << ch
    return mask


def pcap_header():
    return struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, LINKTYPE_IEEE802_15_4_WITHFCS)


def pcap_record(t_us, data):
    return struct.pack("<IIII", t_us // 1000000, t_us % 1000000, len(data), len(data)) + data


class Clock:
    """The C5's u32 microsecond clock (it wraps after about 71 minutes) as one rising time."""

    def __init__(self):
        self.last = None
        self.wraps = 0
        self.first = None

    def unwrap(self, ts):
        if self.last is not None and ts < self.last and self.last - ts > 0x80000000:
            self.wraps += 1
        self.last = ts
        us = ts + (self.wraps << 32)
        if self.first is None:
            self.first = us
        return us - self.first      # microseconds since the first frame


class RxLog:
    """Prints captured frames, one line each, and writes them to a PCAP when asked."""

    def __init__(self, pcap_path):
        self.clock = Clock()
        self.count = 0
        self.wall0 = None
        self.out = open(pcap_path, "wb") if pcap_path else None
        if self.out:
            self.out.write(pcap_header())

    def add(self, events):
        for t, pl in events:
            if t != T_154_RX:
                continue
            try:
                f = parse_154_frame(pl)
            except RadioError as e:
                print("bad frame event:", e)
                continue
            rel = self.clock.unwrap(f["ts"])
            if self.wall0 is None:
                self.wall0 = time.time()        # the first frame is taken to have just arrived
            print("%10.6f  rssi %4d  lqi %3d  len %3d  %s" % (rel / 1e6, f["rssi"], f["lqi"], len(f["psdu"]),
                                                              f["psdu"].hex()))
            if self.out:
                self.out.write(pcap_record(int(self.wall0 * 1e6) + rel, f["psdu"]))
            self.count += 1

    def close(self):
        if self.out:
            self.out.close()


def in_mode(link, mode):
    """Switch the C5 into `mode` unless it is there already (a restart would drop its settings)."""
    if parse_status(link.call(T_STATUS))["mode"] != MODES[mode]:
        link.call(T_SET_MODE, bytes([mode]), timeout=2.0)


def set_154(link, channel, power):
    in_mode(link, 1)
    applied = parse_154_config(link.call(T_154_CONFIG, build_154_config(channel, power)))
    if applied["tx_dbm"] != power:
        print("power: asked for %d dBm, the C5 applies %d dBm" % (power, applied["tx_dbm"]))
    return applied


def run_154(link, a):
    if a.cmd in ("154-config", "154-rx", "154-tx") and a.channel is None:
        raise RadioError("--channel is needed")
    if a.cmd == "154-config":
        for k, v in set_154(link, a.channel, a.power).items():
            print("%-12s %s" % (k, v))
    elif a.cmd == "154-scan":
        try:
            mask = parse_channels(a.channels)
        except ValueError as e:
            raise RadioError(str(e))
        in_mode(link, 1)
        link.call(T_154_ED_SCAN, build_154_ed_req(mask, a.dwell))
        wait = bin(mask).count("1") * a.dwell / 1000.0 + 3.0
        end = time.monotonic() + wait
        found = None
        while found is None and time.monotonic() < end:
            for t, pl in link.pump(0.1):
                if t == T_154_ED_SCAN:
                    found = parse_154_ed(pl)
        if found is None:
            raise RadioError("the scan did not finish in %.0f s" % wait)
        print("channel  dBm")
        for ch, dbm in found:
            print("%7d  %s" % (ch, "-" if dbm == -128 else dbm))
    elif a.cmd == "154-rx":
        set_154(link, a.channel, a.power)
        log = RxLog(a.pcap)
        try:
            link.call(T_154_RX, bytes([1]))
            end = time.monotonic() + a.seconds
            while time.monotonic() < end:
                log.add(link.pump(0.1))
            link.call(T_154_RX, bytes([0]))
            log.add(link.pump(0.1))
        finally:
            log.close()
        print("%d frames%s" % (log.count, " -> " + a.pcap if a.pcap else ""))
    elif a.cmd == "154-tx":
        if len(a.args) != 1:
            raise RadioError("154-tx needs the frame as hex")
        try:
            frame = bytes.fromhex(a.args[0])
        except ValueError:
            raise RadioError("the frame is not hex")
        if not 3 <= len(frame) <= 125:
            raise RadioError("the frame is 3-125 bytes, without its FCS")
        set_154(link, a.channel, a.power)
        res = link.call(T_154_TX, bytes([1 if a.cca else 0]) + frame)
        code = res[0] if res else 4
        print("tx: %s (FCS %04x added by the radio)" % (TX_RESULTS[code] if code < len(TX_RESULTS) else code,
                                                       fcs(frame)))
        return 0 if code == 0 else 1
    elif a.cmd == "154-stats":
        in_mode(link, 1)
        for k, v in parse_154_stats(link.call(T_154_STATS)).items():
            print("%-12s %s" % (k, v))
    return 0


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
    # the 802.15.4 payloads: bytes from the C codecs (sapp_radio/shared/srp_154.c)
    check(fcs(b"123456789") == 0x2189, "fcs check value")
    check(fcs(bytes.fromhex("03085affffffff07")) == 0x4057, "fcs beacon request")
    check(build_154_config(26, -12, 1, 0xBEEF, 0x1234).hex() == "1af40100efbe3412", "154 config bytes")
    check(parse_154_config(bytes.fromhex("1af40100efbe3412")) ==
          dict(channel=26, tx_dbm=-12, flags=1, pan_id="0xbeef", short_addr="0x1234"), "154 config parse")
    fr = parse_154_frame(bytes.fromhex("98badcfeb7c80f000a03085affffffff075740") + b"\x99")
    check(fr["ts"] == 0xFEDCBA98 and fr["rssi"] == -73 and fr["lqi"] == 200 and fr["channel"] == 15 and
          fr["flags"] == 0 and fr["psdu"].hex() == "03085affffffff075740", "154 frame parse")
    check(fcs(fr["psdu"]) == 0, "frame from the C5 ends in a good FCS")
    for bad in ("98badcfeb7c80f000a03085affffffff0757", "98badcfeb7c80f00", "98badcfeb7c80f0000",
                "98badcfeb7c80f0080" + "00" * 128):
        try:
            parse_154_frame(bytes.fromhex(bad))
            check(False, "short frame event " + bad)
        except RadioError:
            pass
    check(build_154_ed_req(0x07FFF800, 100).hex() == "00f8ff076400", "154 scan request bytes")
    check(parse_154_ed(bytes.fromhex("030ba10fc41aa8")) == [(11, -95), (15, -60), (26, -88)], "154 scan parse")
    for bad in ("", "0b", "030ba10fc41a", "010a00", "011b00", "11" + "0b00" * 17):
        try:
            parse_154_ed(bytes.fromhex(bad))
            check(False, "bad scan event " + bad)
        except RadioError:
            pass
    st = parse_154_stats(bytes.fromhex("e8030000020000000000000005000000010000000f01"))
    check(st == dict(rx_frames=1000, rx_dropped=2, rx_bad_fcs=0, tx_frames=5, tx_failed=1, channel=15, receiving=1),
          "154 stats parse")
    try:
        parse_154_stats(bytes(21))
        check(False, "short stats")
    except RadioError:
        pass
    check(parse_channels("11-26") == 0x07FFF800 and parse_channels("15") == 1 << 15 and
          parse_channels("11,15,20-22") == (1 << 11) | (1 << 15) | (7 << 20), "channel list")
    for bad in ("10", "27", "26-11", "x"):
        try:
            parse_channels(bad)
            check(False, "channel list " + bad)
        except ValueError:
            pass
    # the clock wraps at 2^32 us; the PCAP header and a record
    c = Clock()
    check([c.unwrap(t) for t in (4294967000, 100, 600)] == [0, 396, 896], "clock unwrap")
    check(pcap_header().hex() == "d4c3b2a1020004000000000000000000ffff0000c3000000", "pcap header")
    check(pcap_record(1700000000123456, b"\x01\x02\x03").hex() ==
          "00f1536540e2010003000000030000000102" "03", "pcap record")
    print("selftest: %s" % ("ok" if fails == 0 else "%d failed" % fails))
    return 1 if fails else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port of the C5 (bench build: its USB port)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("cmd", choices=["hello", "ping", "stat", "region", "mode", "reboot", "cc", "selftest",
                                    "154-config", "154-scan", "154-rx", "154-tx", "154-stats"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--sold", action="store_true", help="region: mark the unit as sold")
    ap.add_argument("--channel", type=int, help="154-*: channel 11-26")
    ap.add_argument("--power", type=int, default=0, help="154-*: transmit power in dBm (the C5 caps it); default 0")
    ap.add_argument("--channels", default="11-26", help="154-scan: e.g. 11-26 or 11,15,20-22")
    ap.add_argument("--dwell", type=int, default=100, help="154-scan: ms per channel, 1-1000")
    ap.add_argument("--seconds", type=float, default=10, help="154-rx: how long to capture")
    ap.add_argument("--pcap", help="154-rx: also write the frames to this PCAP file")
    ap.add_argument("--cca", action="store_true", help="154-tx: listen first, give up if the channel is busy")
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
            name = a.args[0]
            mode = int(name) if name.isdigit() else MODES.index(name)
            now = link.call(T_SET_MODE, bytes([mode]), timeout=2.0)
            print("mode:", MODES[now[0]] if now[0] < len(MODES) else now[0])
        elif a.cmd == "reboot":
            link.call(T_REBOOT)
            print("restarting")
        elif a.cmd == "cc":
            cc_command(link, a.args)
        elif a.cmd.startswith("154-"):
            link.events = []
            return run_154(link, a)
    except (RadioError, ValueError) as e:
        print("error:", e)
        return 1
    for t, pl in link.events:
        print("event 0x%02x, %d bytes" % (t, len(pl)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
