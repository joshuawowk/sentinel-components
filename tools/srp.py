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
    tools/srp.py --port /dev/ttyACM0 espnow config CHANNEL [FILTERHEX]  # ESP-NOW mode (srp_espnow.h)
    tools/srp.py --port /dev/ttyACM0 espnow send MAC HEX|text [seconds] # ff:ff:ff:ff:ff:ff is a broadcast
    tools/srp.py --port /dev/ttyACM0 espnow rx [seconds]
    tools/srp.py --port /dev/ttyACM0 espnow stat
    tools/srp.py --port /dev/ttyACM0 ble info [dBm]               # BLE mode (srp_ble.h)
    tools/srp.py --port /dev/ttyACM0 ble scan [seconds] [active] [all] [-RSSI]
    tools/srp.py --port /dev/ttyACM0 ble connect aa:bb:cc:dd:ee:ff[/random] [MTU]
    tools/srp.py --port /dev/ttyACM0 ble discover | read HANDLE | write HANDLE HEX [norsp]
    tools/srp.py --port /dev/ttyACM0 ble subscribe CCCD_HANDLE [indicate|off] | listen [seconds] | disconnect
    tools/srp.py --port /dev/ttyACM0 mesh start [OWN_ADDR] [fresh] | stop [erase]   # Bluetooth Mesh provisioner
    tools/srp.py --port /dev/ttyACM0 mesh unprov [seconds] | prov UUIDHEX [UNICAST] [gatt] | nodes
    tools/srp.py --port /dev/ttyACM0 mesh cfg comp|appkey-add|bind|pub-set|sub-add|sub-del|reset|ttl|pub-get|sub-get DST [numbers]
    tools/srp.py --port /dev/ttyACM0 mesh msg onoff-get|onoff-set|onoff-set-unack|fault-get|attention|fault-test|fault-clear DST [numbers]
    tools/srp.py --port /dev/ttyACM0 mesh keys | node-del UNICAST    # keys: fingerprints only
    tools/srp.py --port /dev/ttyACM0 zb state | stats | nbr | route | devices   # Zigbee mode (srp_zigbee.h; the zigbee C5 image)
    tools/srp.py --port /dev/ttyACM0 zb scan [beacon|energy] [CHANNELS] [dwell-ms] [wait-s]    # sends beacon requests only; nothing joins
    tools/srp.py --port /dev/ttyACM0 zb link [seconds [interval]]
    tools/srp.py --port /dev/ttyACM0 zb form CHANNELS [seconds]    # form a private network (random PAN, ext PAN, key); name the channel
    tools/srp.py --port /dev/ttyACM0 zb join CHANNELS [seconds [EXTPAN]]    # join a network that permits joining (router), with that ext PAN (hex, as printed) if given; never on a network that is not yours
    tools/srp.py --port /dev/ttyACM0 zb permit SECONDS|open [TARGET] | leave | stop [factory]   # TARGET default 0xfffe (this C5); 0 is the coordinator
    tools/srp.py --port /dev/ttyACM0 zb lqi SHORT [start] | discover SHORT ep|simple [EP] | read SHORT EP CLUSTER ATTR...   # to a device of the network
    tools/srp.py selftest            # codec checks against the C encoder's bytes; no device

Wi-Fi mode (each command switches the C5 into Wi-Fi mode first when it is not in it; the C5 keeps
its connection between runs). The passphrase comes from the environment variable SRP_WIFI_PASS or
a prompt, never from an argument, and is never printed:

    tools/srp.py --port /dev/ttyACM0 wifi-scan [--band 2|5|both] [--passive] [--hidden]
    SRP_WIFI_PASS=... tools/srp.py --port /dev/ttyACM0 wifi-connect SSID [--bridge] [--5g|--2g] [--bssid X] [--kv] [--ft]
    tools/srp.py --port /dev/ttyACM0 wifi-state
    tools/srp.py --port /dev/ttyACM0 wifi-ping [IP] [--count N] [--interval MS] [--ssid SSID]
    tools/srp.py --port /dev/ttyACM0 wifi-ftm BSSID --channel N
    tools/srp.py --port /dev/ttyACM0 wifi-csi --seconds S [--rate HZ] [--csv FILE] [--ssid SSID]
    tools/srp.py --port /dev/ttyACM0 wifi-config [--power dBm]
    tools/srp.py --port /dev/ttyACM0 wifi-disconnect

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
          6: "module not fitted", 7: "C5 internal error", 8: "radio mode not running",
          9: "not on a network"}
MODES = ["idle", "802.15.4", "thread-rcp", "wifi", "ble", "esp-now", "fpv", "zigbee", "wifi-promisc"]
REGIONS = {0: "none", 1: "US/Canada", 2: "Licensed Laboratory"}
T_CC_INFO, T_CC_CONFIG, T_CC_SWEEP, T_CC_PACKETS, T_CC_PULSES, T_CC_RSSI, T_CC_TX, T_CC_STOP = range(0x50, 0x58)
T_NRF_INFO, T_NRF_CONFIG, T_NRF_SCAN, T_NRF_PACKETS, T_NRF_CARRIER, T_NRF_TX, T_NRF_STOP = range(0x58, 0x5F)
T_NOW_CONFIG, T_NOW_SEND, T_NOW_RX, T_NOW_STAT = range(0x40, 0x44)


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

    def wait_event(self, types, timeout):
        """The next event whose type is in types, as (type, payload); None after timeout seconds."""
        end = time.monotonic() + timeout
        while True:
            for i, (t, pl) in enumerate(self.events):
                if t in types:
                    del self.events[i]
                    return t, pl
            if time.monotonic() >= end:
                return None
            for flags, t, seq, pl in self.parser.feed(self.ser.read(max(1, self.ser.in_waiting))):
                if flags & F_EVENT:
                    self.events.append((t, pl))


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
    if len(pl) >= 33:       # the FPV send queue in KB, 0 when FPV is not running; a C5 older than that sends 31 bytes
        d["fpv_queue_kb"] = struct.unpack_from("<H", pl, 31)[0]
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
            end = time.monotonic() + (a.seconds if a.seconds is not None else 10)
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
# --- Wi-Fi mode (sapp_radio/shared/srp_wifi.h; the wire layout is in srp_msg.h) ---
T_WIFI_SCAN, T_WIFI_SCAN_GET, T_WIFI_CONNECT, T_WIFI_DISCONNECT, T_WIFI_STATE = 0x20, 0x21, 0x22, 0x23, 0x24
T_WIFI_DATA, T_WIFI_FTM, T_WIFI_CSI, T_WIFI_PING, T_WIFI_CONFIG = 0x25, 0x26, 0x27, 0x28, 0x29
MODE_WIFI = 3
WIFI_AP_LEN, WIFI_STATUS_LEN, WIFI_CONNECT_LEN = 52, 74, 106
# ESP-IDF v6.1 wifi_auth_mode_t, in its order (11 and 12 are placeholders there)
WIFI_AUTH = ["open", "WEP", "WPA-PSK", "WPA2-PSK", "WPA/WPA2-PSK", "WPA2-Enterprise", "WPA3-SAE", "WPA2/WPA3",
             "WAPI", "OWE", "WPA3-Ent-192", "?", "?", "DPP", "WPA3-Enterprise", "WPA2/WPA3-Enterprise",
             "WPA-Enterprise", "unknown"]
WIFI_BW = {1: "20", 2: "40", 3: "80", 4: "160", 5: "80+80"}
WIFI_STATES = ["idle", "connecting", "connected", "got IP", "disconnected"]
WIFI_FTM_STATUS = ["ok", "unsupported", "rejected", "no response", "failed"]
WIFI_PING_STATUS = ["reply", "timeout", "send failed"]
# wifi_err_reason_t: the ones a join meets most
WIFI_REASONS = {2: "auth expired", 8: "left", 15: "4-way handshake timeout", 23: "802.1X failed", 200: "beacon timeout",
                201: "no AP found", 202: "auth failed", 203: "assoc failed", 204: "handshake timeout",
                205: "connection failed", 207: "roaming", 210: "no AP with compatible security",
                211: "no AP in auth threshold"}


def wifi_auth_str(a):
    return WIFI_AUTH[a] if a < len(WIFI_AUTH) else "?"


def wifi_phy_str(p):
    for bit, name in ((0x20, "802.11ax"), (0x10, "802.11ac"), (0x04, "802.11n"), (0x02, "802.11g"),
                      (0x08, "802.11a"), (0x01, "802.11b"), (0x40, "LR")):
        if p & bit:
            return name
    return "?"


def wifi_band_str(ch):
    return "5 GHz" if ch > 14 else "2.4 GHz"


def mac_str(b):
    return ":".join("%02x" % x for x in b)


def ip_str(b):
    return ".".join(str(x) for x in b)


def parse_mac(text):
    parts = text.split(":")
    if len(parts) != 6:
        raise ValueError("BSSID must look like aa:bb:cc:dd:ee:ff")
    return bytes(int(p, 16) for p in parts)


def parse_ip(text):
    parts = text.split(".")
    if len(parts) != 4:
        raise ValueError("IP address must look like 192.168.1.1")
    return bytes(int(p) for p in parts)


def text_str(b):
    return "".join(c if c.isprintable() else "?" for c in bytes(b).decode("utf-8", errors="replace"))


def build_wifi_scan(bands=0, flags=0, dwell=0, channel=0):
    return struct.pack("<BBHB", bands, flags, dwell, channel)


def build_wifi_scan_get(offset=0, maxn=0):
    return struct.pack("<HB", offset, maxn)


def build_wifi_connect(ssid, passwd, flags=0, channel=0, bssid=bytes(6)):
    if not 1 <= len(ssid) <= 32:
        raise ValueError("SSID must be 1-32 bytes")
    if len(passwd) and not 8 <= len(passwd) <= 64:
        raise ValueError("passphrase must be 8-64 characters, or empty for an open network")
    return (struct.pack("<BB6sB", flags, channel, bssid, len(ssid)) + ssid.ljust(32, b"\0") +
            bytes([len(passwd)]) + passwd.ljust(64, b"\0"))


def build_wifi_ftm(bssid, channel, frames=0, burst=0):
    return struct.pack("<6sBBB", bssid, channel, frames, burst)


def build_wifi_csi(on, ltf=0, rate=0):
    return struct.pack("<BBH", on, ltf, rate)


def build_wifi_ping(target=bytes(4), interval=1000, size=56, count=10, timeout=0):
    return struct.pack("<4sHHHH", target, interval, size, count, timeout)


def build_wifi_config(dbm=0, flags=0):
    return struct.pack("<bB2s", dbm, flags, b"\0\0")


def parse_wifi_scan_done(pl):
    count, status = struct.unpack_from("<HB", pl, 0)
    return dict(count=count, status=status)


def parse_wifi_ap(pl, off=0):
    bssid = pl[off:off + 6]
    n = min(pl[off + 6], 32)
    ch, second, rssi, auth, pair, group, phy, bw, caps = struct.unpack_from("<BBbBBBBBB", pl, off + 39)
    country = bytes(pl[off + 48:off + 50]).replace(b"\0", b"").decode(errors="replace")
    color, center = pl[off + 50], pl[off + 51]
    return dict(bssid=mac_str(bssid), ssid=text_str(pl[off + 7:off + 7 + n]), channel=ch, second=second,
                rssi=rssi, auth=wifi_auth_str(auth), phy=wifi_phy_str(phy), bw=WIFI_BW.get(bw, "?"),
                ftm=bool(caps & 2), wps=bool(caps & 1), country=country, bss_color=color & 0x3F,
                color_off=bool(color & 0x80), center=center)


def parse_wifi_scan_get(pl):
    total, n = struct.unpack_from("<HB", pl, 0)
    if len(pl) < 3 + n * WIFI_AP_LEN:
        raise RadioError("scan page too short")
    return total, [parse_wifi_ap(pl, 3 + i * WIFI_AP_LEN) for i in range(n)]


def parse_wifi_status(pl):
    if len(pl) < WIFI_STATUS_LEN:
        raise RadioError("state reply too short")
    state, reason, flags, ch, second, rssi, phy, bw, auth = struct.unpack_from("<BBBBBbBBB", pl, 0)
    n = min(pl[15], 32)
    since = struct.unpack_from("<I", pl, 64)[0]
    return dict(state=state, state_name=WIFI_STATES[state] if state < len(WIFI_STATES) else "?", reason=reason,
                bridge=bool(flags & 1), k=bool(flags & 2), v=bool(flags & 4), r=bool(flags & 8), pmf=bool(flags & 16),
                channel=ch, second=second, rssi=rssi, phy=wifi_phy_str(phy), bw=WIFI_BW.get(bw, "?"),
                auth=wifi_auth_str(auth), bssid=mac_str(pl[9:15]), ssid=text_str(pl[16:16 + n]), ip=ip_str(pl[48:52]),
                netmask=ip_str(pl[52:56]), gateway=ip_str(pl[56:60]), dns=ip_str(pl[60:64]), since_ms=since,
                mac=mac_str(pl[68:74]))


def parse_wifi_ftm(pl):
    status, entries, raw, est, dist = struct.unpack_from("<BBIII", pl, 6)
    return dict(bssid=mac_str(pl[0:6]), status=status,
                status_name=WIFI_FTM_STATUS[status] if status < len(WIFI_FTM_STATUS) else "?", entries=entries,
                rtt_raw_ns=raw, rtt_est_ns=est, dist_cm=dist)


def parse_wifi_csi(pl):
    ts, rssi, noise, ch, second, rate, flags, n = struct.unpack_from("<IbbBBBBH", pl, 0)
    if len(pl) < 12 + n:
        raise RadioError("CSI record too short")
    return dict(timestamp_us=ts, rssi=rssi, noise=noise, channel=ch, second=second, rate=rate, flags=flags, len=n,
                data=list(struct.unpack_from("<%db" % n, pl, 12)))


def parse_wifi_ping(pl):
    seq, status, ttl, rtt, rssi, ch = struct.unpack_from("<HBBIbB", pl, 0)
    return dict(seq=seq, status=status, status_name=WIFI_PING_STATUS[status] if status < 3 else "?", ttl=ttl,
                rtt_us=rtt, rssi=rssi, channel=ch)


def parse_wifi_config(pl):
    dbm, flags = struct.unpack_from("<bB", pl, 0)
    return dict(max_tx_dbm=dbm, power_save=bool(flags & 1), country=bytes(pl[2:4]).decode(errors="replace"))


def ensure_wifi(link):
    """The C5 keeps its mode between runs; switching restarts the mode, so only switch when needed."""
    if parse_status(link.call(T_STATUS))["mode"] != "wifi":
        link.call(T_SET_MODE, bytes([MODE_WIFI]), timeout=5.0)


def wifi_state(link):
    return parse_wifi_status(link.call(T_WIFI_STATE))


def print_wifi_state(st):
    reason = " (reason %d%s)" % (st["reason"], ": " + WIFI_REASONS[st["reason"]] if st["reason"] in WIFI_REASONS else "") \
        if st["reason"] else ""
    print("state     %s%s" % (st["state_name"], reason))
    print("mode      %s" % ("bridge" if st["bridge"] else "local"))
    print("MAC       %s" % st["mac"])
    if st["state"] in (2, 3):
        print("network   %s  %s" % (st["ssid"], st["bssid"]))
        print("radio     channel %d (%s), %d dBm, %s, %s MHz, %s" %
              (st["channel"], wifi_band_str(st["channel"]), st["rssi"], st["phy"], st["bw"], st["auth"]))
        print("features  802.11k %s, 802.11v %s, 802.11r asked for %s, PMF %s" %
              tuple("yes" if st[k] else "no" for k in ("k", "v", "r", "pmf")))
    if st["state"] == 3:
        print("IP        %s / %s, gateway %s, DNS %s" % (st["ip"], st["netmask"], st["gateway"], st["dns"]))
    print("since     C5 clock %d ms" % st["since_ms"])


def wifi_secret():
    """The passphrase: SRP_WIFI_PASS, else a prompt. Never an argument, never printed."""
    import getpass
    import os
    p = os.environ.get("SRP_WIFI_PASS")
    if p is None:
        p = getpass.getpass("Wi-Fi passphrase (empty for an open network): ")
    return p.encode()


def wifi_join(link, a, ssid):
    """CONNECT, then follow the state events until the network is usable. Returns the final state."""
    flags = (0x02 if a.bridge else 0) | (0x04 if a.only5g else 0) | (0x08 if a.only2g else 0) | \
        (0x01 if a.bssid else 0) | (0x10 if a.kv else 0) | (0x20 if a.ft else 0)
    req = build_wifi_connect(ssid.encode(), wifi_secret(), flags, 0, parse_mac(a.bssid) if a.bssid else bytes(6))
    link.events = [e for e in link.events if e[0] != T_WIFI_STATE]
    link.call(T_WIFI_CONNECT, req)
    del req
    want = 2 if a.bridge else 3
    end = time.monotonic() + 30
    last = None
    while time.monotonic() < end:
        ev = link.wait_event((T_WIFI_STATE,), 0.5)
        if not ev:
            continue
        last = parse_wifi_status(ev[1])
        print("  %s%s" % (last["state_name"], " (reason %d)" % last["reason"] if last["reason"] else ""))
        if last["state"] == want:
            return last
    raise RadioError("not connected after 30 s (last state: %s%s)" %
                     (last["state_name"] if last else "none",
                      ", reason %d" % last["reason"] if last and last["reason"] else ""))


def wifi_need_link(link, a, need_ip=False):
    if a.ssid:
        return wifi_join(link, a, a.ssid)
    st = wifi_state(link)
    if st["state"] < 2 or st["state"] == 4 or (need_ip and st["state"] != 3):
        raise RadioError("not connected%s; join first with wifi-connect, or give --ssid" %
                         (" with an IP address" if need_ip else ""))
    return st


def wifi_scan_cmd(link, a):
    bands = {"2": 1, "5": 2, "both": 0}[a.band]
    link.events = [e for e in link.events if e[0] != T_WIFI_SCAN]
    link.call(T_WIFI_SCAN, build_wifi_scan(bands, (1 if a.passive else 0) | (2 if a.hidden else 0), 0, 0))
    ev = link.wait_event((T_WIFI_SCAN,), 40)
    if not ev:
        raise RadioError("the scan did not finish in 40 s")
    done = parse_wifi_scan_done(ev[1])
    if done["status"]:
        raise RadioError("the scan failed")
    aps, total = [], done["count"]
    while len(aps) < total:
        t, page = parse_wifi_scan_get(link.call(T_WIFI_SCAN_GET, build_wifi_scan_get(len(aps), 0)))
        if not page:
            break
        total = t
        aps += page
    print("%-32s %-17s %3s %-7s %4s %-15s %-9s %-5s %s" %
          ("SSID", "BSSID", "ch", "band", "dBm", "auth", "PHY", "MHz", "FTM"))
    for p in aps:
        print("%-32s %-17s %3d %-7s %4d %-15s %-9s %-5s %s" %
              (p["ssid"] or "<hidden>", p["bssid"], p["channel"], wifi_band_str(p["channel"]).replace(" GHz", "G"),
               p["rssi"], p["auth"], p["phy"], p["bw"], "yes" if p["ftm"] else ""))
    print("%d networks" % len(aps))


def wifi_ping_cmd(link, a):
    wifi_need_link(link, a, need_ip=True)
    count = a.count
    interval = a.interval
    link.events = [e for e in link.events if e[0] != T_WIFI_PING]
    target = parse_ip(a.args[0]) if a.args else bytes(4)
    link.call(T_WIFI_PING, build_wifi_ping(target, interval, 56, count, 1000))
    rtts, got, lost = [], 0, 0
    end = time.monotonic() + count * interval / 1000.0 + 5
    try:
        while got + lost < count and time.monotonic() < end:
            ev = link.wait_event((T_WIFI_PING,), 0.5)
            if not ev:
                continue
            p = parse_wifi_ping(ev[1])
            if p["status"] == 0:
                got += 1
                rtts.append(p["rtt_us"] / 1000.0)
                print("seq=%d ttl=%d time=%d ms rssi=%d dBm ch=%d" % (p["seq"], p["ttl"], p["rtt_us"] / 1000, p["rssi"], p["channel"]))
            else:
                lost += 1
                print("seq=%d %s" % (p["seq"], p["status_name"]))
    finally:
        try:
            link.call(T_WIFI_PING, build_wifi_ping(bytes(4), 0, 0, 0, 0))
        except RadioError:
            pass
    sent = got + lost
    if not sent:
        raise RadioError("no probe results")
    print("%d sent, %d received, %.0f%% loss" % (sent, got, 100.0 * lost / sent))
    if rtts:
        # jitter: the mean difference between consecutive round trips; the C5 times to the millisecond
        jit = sum(abs(x - y) for x, y in zip(rtts, rtts[1:])) / (len(rtts) - 1) if len(rtts) > 1 else 0.0
        print("rtt min/avg/max/jitter = %.1f/%.1f/%.1f/%.1f ms" % (min(rtts), sum(rtts) / len(rtts), max(rtts), jit))


def wifi_ftm_cmd(link, a):
    if not a.args or a.channel is None:
        raise RadioError("wifi-ftm BSSID --channel N")
    link.events = [e for e in link.events if e[0] != T_WIFI_FTM]
    link.call(T_WIFI_FTM, build_wifi_ftm(parse_mac(a.args[0]), a.channel))
    ev = link.wait_event((T_WIFI_FTM,), 40)
    if not ev:
        raise RadioError("no FTM report in 40 s")
    f = parse_wifi_ftm(ev[1])
    print("FTM with %s: %s, %d entries" % (f["bssid"], f["status_name"], f["entries"]))
    if f["status"] == 0:
        print("RTT raw %d ns, estimated %d ns, distance %.2f m" % (f["rtt_raw_ns"], f["rtt_est_ns"], f["dist_cm"] / 100.0))


def wifi_csi_cmd(link, a):
    import csv
    if a.seconds is None:
        raise RadioError("wifi-csi --seconds S")
    wifi_need_link(link, a)
    link.events = [e for e in link.events if e[0] != T_WIFI_CSI]
    link.call(T_WIFI_CSI, build_wifi_csi(1, 0, a.rate))
    recs = []
    try:
        end = time.monotonic() + a.seconds
        while time.monotonic() < end:
            ev = link.wait_event((T_WIFI_CSI,), 0.2)
            if ev:
                recs.append(parse_wifi_csi(ev[1]))
    finally:
        try:
            link.call(T_WIFI_CSI, build_wifi_csi(0))
        except RadioError:
            pass
    if a.csv:
        with open(a.csv, "w", newline="") as fh:
            w = csv.writer(fh)
            w.writerow(["timestamp_us", "rssi", "noise", "channel", "second", "rate", "flags", "len", "csi"])
            for r in recs:
                w.writerow([r["timestamp_us"], r["rssi"], r["noise"], r["channel"], r["second"], r["rate"], r["flags"],
                            r["len"], " ".join(str(x) for x in r["data"])])
    print("%d CSI records in %.1f s (%.1f per second)" % (len(recs), a.seconds, len(recs) / a.seconds if a.seconds else 0))
    if recs:
        print("RSSI avg %.1f dBm, %d CSI bytes per record" % (sum(r["rssi"] for r in recs) / len(recs), recs[0]["len"]))
    if a.csv:
        print("written to", a.csv)


def wifi_cmd(link, a):
    ensure_wifi(link)
    if a.cmd == "wifi-scan":
        wifi_scan_cmd(link, a)
    elif a.cmd == "wifi-connect":
        if not a.args:
            raise RadioError("wifi-connect SSID")
        print_wifi_state(wifi_join(link, a, a.args[0]))
    elif a.cmd == "wifi-state":
        print_wifi_state(wifi_state(link))
    elif a.cmd == "wifi-ping":
        wifi_ping_cmd(link, a)
    elif a.cmd == "wifi-ftm":
        wifi_ftm_cmd(link, a)
    elif a.cmd == "wifi-csi":
        wifi_csi_cmd(link, a)
    elif a.cmd == "wifi-config":
        c = parse_wifi_config(link.call(T_WIFI_CONFIG, build_wifi_config(a.power)))
        print("max tx %d dBm, power save %s, country %s" % (c["max_tx_dbm"], "on" if c["power_save"] else "off", c["country"]))
    elif a.cmd == "wifi-disconnect":
        link.call(T_WIFI_DISCONNECT)
        print("disconnected")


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
    for t, pl in link.pump(secs):
        show_nrf_event(t, pl)
    link.call(T_NRF_STOP)


# --- ESP-NOW mode (sapp_radio/shared/srp_espnow.h; the wire layout is in srp_msg.h) ---

NOW_DATA_MAX = 250


def build_espnow_config(channel, flags=0, filt=b""):
    """ESPNOW_CONFIG request: u8 channel, u8 flags, u8 filter length (0-8), filter."""
    if len(filt) > 8 or flags & ~1:
        raise ValueError("filter is 0-8 bytes and flags are 0 or 1")
    return bytes([channel, flags, len(filt)]) + filt


def build_espnow_send(mac, data):
    """ESPNOW_SEND request: the destination MAC, then 1-250 bytes."""
    if not 1 <= len(data) <= NOW_DATA_MAX:
        raise ValueError("data is 1-250 bytes")
    return mac + data


def parse_espnow_rx(pl):
    """An ESPNOW_RX event: source, RSSI, channel, the C5's uptime in ms, payload."""
    if not 13 <= len(pl) <= 12 + NOW_DATA_MAX:
        raise RadioError("espnow rx event of %d bytes" % len(pl))
    t_ms = struct.unpack_from("<I", pl, 8)[0]
    return dict(src=mac_str(pl[0:6]), rssi=struct.unpack_from("<b", pl, 6)[0], channel=pl[7], t_ms=t_ms, data=pl[12:])


def parse_espnow_sent(pl):
    """An ESPNOW_SEND event: the send ID and what happened to the frame."""
    if len(pl) < 3 or pl[2] > 1:
        raise RadioError("espnow send event of %d bytes" % len(pl))
    return dict(send_id=struct.unpack_from("<H", pl)[0], status="delivered" if pl[2] == 0 else "failed")


def parse_espnow_stat(pl):
    if len(pl) < 27:
        raise RadioError("espnow stat reply of %d bytes" % len(pl))
    rx, dropped, filtered, tx, tx_fail = struct.unpack_from("<IIIII", pl)
    return dict(rx=rx, rx_dropped=dropped, rx_filtered=filtered, tx=tx, tx_fail=tx_fail, channel=pl[20],
                own_mac=mac_str(pl[21:27]))


def show_espnow_event(t, pl):
    if t == T_NOW_RX:
        r = parse_espnow_rx(pl)
        print("rx at %u ms from %s, ch %d, %d dBm, %d bytes: %s" % (
            r["t_ms"], r["src"], r["channel"], r["rssi"], len(r["data"]), r["data"].hex()))
    elif t == T_NOW_SEND:
        r = parse_espnow_sent(pl)
        print("send %d %s" % (r["send_id"], r["status"]))
    else:
        print("event 0x%02x, %d bytes" % (t, len(pl)))


def espnow_command(link, args):
    in_mode(link, 5)
    sub = args[0] if args else "stat"
    if sub == "config" and len(args) >= 2:
        filt = bytes.fromhex(args[2]) if len(args) > 2 else b""
        link.call(T_NOW_CONFIG, build_espnow_config(int(args[1]), 1 if filt else 0, filt))
        print("channel %d%s" % (int(args[1]), ", filter " + filt.hex() if filt else ""))
    elif sub == "send" and len(args) >= 3:
        try:
            data = bytes.fromhex(args[2])
        except ValueError:
            data = args[2].encode()
        link.events = []
        sid = struct.unpack_from("<H", link.call(T_NOW_SEND, build_espnow_send(parse_mac(args[1]), data)))[0]
        print("queued as send %d" % sid)
        for t, pl in link.pump(float(args[3]) if len(args) > 3 else 1.0):
            show_espnow_event(t, pl)
    elif sub == "rx":
        link.events = []
        for t, pl in link.pump(float(args[1]) if len(args) > 1 else 10.0):
            show_espnow_event(t, pl)
    elif sub == "stat":
        for k, v in parse_espnow_stat(link.call(T_NOW_STAT)).items():
            print("%-12s %s" % (k, v))
    else:
        raise RadioError("espnow: config CHANNEL [FILTERHEX], send MAC HEX|text [seconds], rx [seconds] or stat")


# --- Zigbee mode (sapp_radio/shared/srp_zigbee.h; the wire layout is in srp_msg.h) ---

T_ZB_NET, T_ZB_STATE, T_ZB_PERMIT, T_ZB_LEAVE = 0x90, 0x91, 0x92, 0x93
T_ZB_MGMT_LQI, T_ZB_DEVICES, T_ZB_DISCOVER, T_ZB_ZCL_READ = 0x96, 0x98, 0x99, 0x9A
T_ZB_NBR, T_ZB_ROUTE, T_ZB_LINK, T_ZB_SCAN, T_ZB_STATS, T_ZB_RESULT = 0x94, 0x95, 0x97, 0x9C, 0x9E, 0x9F
ZB_STATES = ["idle", "searching", "joined", "forming", "formed", "detached", "error"]
ZB_REL = ["parent", "child", "sibling", "other"]
ZB_NODE = ["coordinator", "router", "end device", "unknown"]
ZB_RES_CLASS = ["ok", "zdo", "aps", "zcl", "stack", "bdb"]
ZB_STK = {1: "no answer", 2: "left", 3: "undone", 4: "rejoin"}
ZB_TOKEN = 1            # requests carry a non-zero token; 0 marks results nobody asked for
ZB_SELF = 0xFFFE        # this C5 as a PERMIT or LEAVE target (0 is the coordinator)


def build_zb_net(op, mask, flags=0, dbm=0, ext_pan=0):
    """ZB_NET, 15 bytes: ext_pan is the extended PAN ID as an int (0 = any), sent as the u64 little-endian."""
    return struct.pack("<BIBbQ", op, mask, flags, dbm, ext_pan)


def build_zb_permit(seconds, target=ZB_SELF, token=ZB_TOKEN):
    return struct.pack("<BHH", seconds, target, token)


def build_zb_leave(token=ZB_TOKEN, target=ZB_SELF):
    """ZB_LEAVE: this C5 only (target 0xFFFE, flags 0); any other target answers DENIED."""
    return struct.pack("<HBH", target, 0, token)


def build_zb_lqi(target, start=0, token=ZB_TOKEN):
    return struct.pack("<HBH", target, start, token)


def build_zb_discover(short, what, ep=0, cluster=0, token=ZB_TOKEN):
    return struct.pack("<HBBHH", short, what, ep, cluster, token)


def build_zb_read(short, ep, cluster, attrs, manuf=0, token=ZB_TOKEN):
    return struct.pack("<HBHB", short, ep, cluster, len(attrs)) + b"".join(struct.pack("<H", a) for a in attrs) + struct.pack("<HH", manuf, token)


def parse_zb_dev(r):
    short, node, flags, lqi, parent, seen = struct.unpack_from("<H8xBBBHH", r, 0)
    return dict(short="0x%04x" % short, ieee=r[2:10][::-1].hex(), node=ZB_NODE[node] if node < 4 else node,
                neighbour=not flags & 1, lqi=lqi if not flags & 1 else "n/a",
                parent="n/a" if parent == 0xFFFF else "0x%04x" % parent, last_seen_s="n/a" if seen == 0xFFFF else seen)


def parse_zb_devices(pl):
    """ZB_DEVICES reply: u16 total, u8 n, u8 record length, then the records (17 bytes or longer)."""
    if len(pl) < 4:
        raise RadioError("zigbee devices reply of %d bytes" % len(pl))
    total, n, rl = struct.unpack_from("<HBB", pl, 0)
    if rl < 17 or len(pl) < 4 + n * rl:
        raise RadioError("zigbee devices reply cut short or record length %d" % rl)
    return total, [parse_zb_dev(pl[4 + i * rl:4 + (i + 1) * rl]) for i in range(n)]


ZB_REL_RAW = ["parent", "child", "sibling", "none", "previous child"]
ZB_TRI = ["no", "yes", "unknown"]


def parse_zb_lqi_ev(pl):
    if len(pl) < 9:
        raise RadioError("zigbee mgmt_lqi event of %d bytes" % len(pl))
    token, status, target, total, start, n, rl = struct.unpack_from("<HBHBBBB", pl, 0)
    if rl < 16 or len(pl) < 9 + rl * n:
        raise RadioError("zigbee mgmt_lqi event cut short or record length %d" % rl)
    recs = []
    for i in range(n):
        o = 9 + rl * i
        short, dtype, rx, rel, permit, depth, lqi = struct.unpack_from("<H8xBBBBBB", pl, o)
        recs.append(dict(short="0x%04x" % short, ieee=pl[o + 2:o + 10][::-1].hex(), node=ZB_NODE[dtype] if dtype < 4 else dtype,
                         rx_on=ZB_TRI[rx] if rx < 3 else rx, rel=ZB_REL_RAW[rel] if rel < 5 else rel,
                         permit=ZB_TRI[permit] if permit < 3 else permit, depth=depth, lqi=lqi))
    return dict(token=token, status=status, target="0x%04x" % target, total=total, start=start), recs


def parse_zb_disc_ev(pl):
    if len(pl) < 6:
        raise RadioError("zigbee discover event of %d bytes" % len(pl))
    token, what, status, short = struct.unpack_from("<HBBH", pl, 0)
    out = dict(token=token, what=what, status=status, short="0x%04x" % short)
    b = pl[6:]
    if status == 0 and what == 1 and b:
        out["endpoints"] = list(b[1:1 + b[0]])
    elif status == 0 and what == 2 and len(b) >= 9:
        ep, prof, dev, ver, n_in, n_out, cut = struct.unpack_from("<BHHBBBB", b, 0)
        cl = [struct.unpack_from("<H", b, 9 + 2 * i)[0] for i in range(n_in + n_out)]
        out.update(endpoint=ep, profile="0x%04x" % prof, device_id="0x%04x" % dev, version=ver, in_cut=bool(cut & 1), out_cut=bool(cut & 2),
                   in_clusters=["0x%04x" % c for c in cl[:n_in]], out_clusters=["0x%04x" % c for c in cl[n_in:]])
    return out


def parse_zb_read_ev(pl):
    if len(pl) < 8:
        raise RadioError("zigbee read event of %d bytes" % len(pl))
    token, short, ep, cluster, n = struct.unpack_from("<HHBHB", pl, 0)
    pos, attrs = 8, []
    for _ in range(n):
        if len(pl) < pos + 6 or len(pl) < pos + 6 + pl[pos + 5]:
            raise RadioError("zigbee read event cut short")
        aid, st, typ, fl, ln = struct.unpack_from("<HBBBB", pl, pos)
        attrs.append(dict(id="0x%04x" % aid, status=st, type="0x%02x" % typ, cut=bool(fl & 1), left_out=bool(fl & 2),
                          value=pl[pos + 6:pos + 6 + ln].hex()))
        pos += 6 + ln
    return dict(token=token, short="0x%04x" % short, endpoint=ep, cluster="0x%04x" % cluster), attrs


def parse_zb_result(pl):
    if len(pl) < 4:
        raise RadioError("zigbee result event of %d bytes" % len(pl))
    token, cls, status = struct.unpack_from("<HBB", pl, 0)
    return dict(token=token, cls=ZB_RES_CLASS[cls] if cls < 6 else cls,
                status=ZB_STK.get(status, status) if cls == 4 else status, text=pl[4:].decode(errors="replace"))


def build_zb_scan(kind, mask, dwell=0, token=0):
    """ZB_SCAN request: u8 kind (1 energy, 2 beacon), u32 channel mask, u16 dwell ms, then u16 token when not 0."""
    return struct.pack("<BIH", kind, mask, dwell) + (struct.pack("<H", token) if token else b"")


def build_zb_page(first=0, maxn=0):
    return struct.pack("<HB", first, maxn)


def parse_zb_state(pl):
    if len(pl) < 26:
        raise RadioError("zigbee state reply of %d bytes" % len(pl))
    st, role, ch, pan, short = struct.unpack_from("<BBBHH", pl, 0)
    upd, kids, fresh = struct.unpack_from("<BBB", pl, 23)
    return dict(state=ZB_STATES[st] if st < len(ZB_STATES) else st, role=role, channel=ch, pan="0x%04x" % pan,
                short="0x%04x" % short, ext_pan=pl[7:15][::-1].hex(), ieee=pl[15:23][::-1].hex(), update_id=upd,
                children=kids, fresh_routers=fresh)


def parse_zb_stats(pl):
    if len(pl) < 28:
        raise RadioError("zigbee stats reply of %d bytes" % len(pl))
    names = ["tx", "rx", "retries", "no_ack", "route_discoveries", "heap_free", "heap_min"]
    return {n: ("n/a" if v == 0xFFFFFFFF else v) for n, v in zip(names, struct.unpack_from("<7I", pl, 0))}


def parse_zb_list(pl, rec_len, fmt):
    if len(pl) < 3:
        raise RadioError("zigbee list reply of %d bytes" % len(pl))
    total, n = struct.unpack_from("<HB", pl, 0)
    if len(pl) < 3 + n * rec_len:
        raise RadioError("zigbee list reply cut short")
    return total, [fmt(pl[3 + i * rec_len:3 + (i + 1) * rec_len]) for i in range(n)]


def parse_zb_nbr(r):
    short, rel, flags, lqi, rssi, cost, age, tmo = struct.unpack_from("<H8xBBBbBBH", r, 0)
    return dict(short="0x%04x" % short, ieee=r[2:10][::-1].hex(), rel=ZB_REL[rel] if rel < 4 else rel,
                rx_on=bool(flags & 1), fresh=bool(flags & 2), lqi=lqi, rssi=rssi, cost=cost, age=age, timeout_s=tmo)


def parse_zb_route(r):
    dest, nxt, status, flags = struct.unpack("<HHBB", r)
    return dict(dest="0x%04x" % dest, next_hop="0x%04x" % nxt, status=["active", "discovering", "failed", "inactive"][status & 3],
                flags=flags)


def parse_zb_scan_ev(pl):
    if len(pl) < 3:
        raise RadioError("zigbee scan event of %d bytes" % len(pl))
    kind, status, n = pl[0], pl[1], pl[2]
    recs = []
    for i in range(n):
        if kind == 1:
            ch, dbm = struct.unpack_from("<Bb", pl, 3 + 2 * i)
            recs.append(dict(channel=ch, dbm=dbm))
        else:
            ch, pan = struct.unpack_from("<BH", pl, 3 + 16 * i)
            short, lqi, rssi, flags = struct.unpack_from("<HBbB", pl, 3 + 16 * i + 11)
            recs.append(dict(channel=ch, pan="0x%04x" % pan, ext_pan=pl[3 + 16 * i + 3:3 + 16 * i + 11][::-1].hex(),
                             short="0x%04x" % short, lqi=lqi, rssi=rssi, permit=bool(flags & 1),
                             router_room=bool(flags & 2), enddev_room=bool(flags & 4)))
    return kind, status, recs


def parse_zb_scan_tail(pl):
    """The scan end event's tail (token, channel mask, generation) as a dict, or None for the old layout (no tail)."""
    if len(pl) < 3:
        raise RadioError("zigbee scan event of %d bytes" % len(pl))
    end = 3 + pl[2] * (2 if pl[0] == 1 else 16)
    if len(pl) < end + 8:
        return None
    token, mask, gen = struct.unpack_from("<HIH", pl, end)
    return dict(token=token, mask=mask, gen=gen)


def zb_command(link, args):
    in_mode(link, 7)
    sub = args[0] if args else "state"
    if sub == "state":
        for k, v in parse_zb_state(link.call(T_ZB_STATE)).items():
            print("%-14s %s" % (k, v))
    elif sub == "stats":
        for k, v in parse_zb_stats(link.call(T_ZB_STATS)).items():
            print("%-18s %s" % (k, v))
    elif sub in ("nbr", "route"):
        t, rl, fmt = (T_ZB_NBR, 18, parse_zb_nbr) if sub == "nbr" else (T_ZB_ROUTE, 6, parse_zb_route)
        total, recs = parse_zb_list(link.call(t, build_zb_page()), rl, fmt)
        print("%d entries" % total)
        for r in recs:
            print(r)
    elif sub == "scan":
        kind = 1 if len(args) > 1 and args[1] == "energy" else 2
        mask = parse_channels(args[2] if len(args) > 2 else "11-26")
        dwell = int(args[3]) if len(args) > 3 else 0
        wait = float(args[4]) if len(args) > 4 else 30.0
        token = (int(time.time() * 1000) & 0xFFFF) or 1     # differs from run to run, so a late end is seen
        link.events = []
        link.call(T_ZB_SCAN, build_zb_scan(kind, mask, dwell, token))
        end = time.monotonic() + wait
        while True:
            ev = link.wait_event({T_ZB_SCAN}, max(0.0, end - time.monotonic()))
            if not ev:
                raise RadioError("no end of scan token %d in %g s" % (token, wait))
            tail = parse_zb_scan_tail(ev[1])
            if tail is None or (tail["token"] == token and tail["mask"] == mask):
                break
            print("skipped the end of another scan: token %d, mask 0x%08x, generation %d" % (tail["token"], tail["mask"], tail["gen"]))
        k, status, recs = parse_zb_scan_ev(ev[1])
        print("%s scan, status %s, %d records" % ("energy" if k == 1 else "beacon", ["done", "failed", "cut"][status], len(recs)))
        print("token %d, generation %d" % (token, tail["gen"]) if tail else "old event layout (no token echo): the C5 image predates it")
        for r in recs:
            print(r)
    elif sub == "link":
        secs = float(args[1]) if len(args) > 1 else 30.0
        link.call(T_ZB_LINK, struct.pack("<BH", 1, int(args[2]) if len(args) > 2 else 5))
        for t, pl in link.pump(secs):
            if t == T_ZB_LINK and len(pl) >= 9:
                short, lqi, rssi, fresh, up = struct.unpack_from("<HBbBI", pl, 0)
                print("0x%04x lqi %d rssi %d fresh %d at %d ms" % (short, lqi, rssi, fresh, up))
        link.call(T_ZB_LINK, struct.pack("<BH", 0, 0))
    elif sub in ("form", "join"):
        # Takes the C5 into a network. Always name the channels: a mask of 0 would let the C5 pick (form: 15, 20, 25).
        if len(args) < 2:
            raise RadioError("zb %s CHANNELS [seconds [EXTPAN]]: name the channel(s), for example 25" % sub)
        mask = parse_channels(args[1])
        secs = float(args[2]) if len(args) > 2 else 40.0
        ext_pan = int(args[3], 16) if len(args) > 3 else 0
        link.events = []
        link.call(T_ZB_NET, build_zb_net(2 if sub == "form" else 1, mask, ext_pan=ext_pan))
        end = time.monotonic() + secs
        while time.monotonic() < end:
            ev = link.wait_event({T_ZB_STATE, T_ZB_RESULT, T_ZB_PERMIT}, 1.0)
            if not ev:
                continue
            if ev[0] == T_ZB_STATE:
                st = parse_zb_state(ev[1])
                print("state", st)
                if st["state"] in ("formed", "joined", "error"):
                    break
            elif ev[0] == T_ZB_RESULT:
                print("result", parse_zb_result(ev[1]))
            else:
                print("permit window", ev[1][0])
    elif sub == "stop":
        # "stop factory": also forget a network the stack holds (from the error state too; it may restart the C5)
        link.events = []
        link.call(T_ZB_NET, build_zb_net(0, 0, flags=1 if len(args) > 1 and args[1] == "factory" else 0))
        for t, pl in link.pump(3.0):
            print("state" if t == T_ZB_STATE else "event 0x%02x" % t, parse_zb_state(pl) if t == T_ZB_STATE else
                  parse_zb_result(pl) if t == T_ZB_RESULT else pl.hex())
    elif sub == "permit":
        secs = 0xFF if args[1] == "open" else int(args[1])
        target = int(args[2], 0) if len(args) > 2 else ZB_SELF
        link.events = []
        link.call(T_ZB_PERMIT, build_zb_permit(secs, target))
        for t, pl in link.pump(1.5):
            print("permit window (s)" if t == T_ZB_PERMIT else "result", pl[0] if t == T_ZB_PERMIT else parse_zb_result(pl))
    elif sub == "leave":
        link.events = []
        link.call(T_ZB_LEAVE, build_zb_leave())
        end = time.monotonic() + 20.0
        while time.monotonic() < end:
            ev = link.wait_event({T_ZB_STATE, T_ZB_RESULT}, 1.0)
            if ev:
                print("state" if ev[0] == T_ZB_STATE else "result", parse_zb_state(ev[1]) if ev[0] == T_ZB_STATE else parse_zb_result(ev[1]))
                if ev[0] == T_ZB_RESULT:
                    break
    elif sub == "devices":
        total, recs = parse_zb_devices(link.call(T_ZB_DEVICES, build_zb_page()))
        print("%d devices" % total)
        for r in recs:
            print(r)
    elif sub in ("lqi", "discover", "read"):
        link.events = []
        if sub == "lqi":
            link.call(T_ZB_MGMT_LQI, build_zb_lqi(int(args[1], 0), int(args[2]) if len(args) > 2 else 0))
            want = {T_ZB_MGMT_LQI, T_ZB_RESULT}
        elif sub == "discover":
            what = {"ep": 1, "simple": 2}[args[2]]
            link.call(T_ZB_DISCOVER, build_zb_discover(int(args[1], 0), what, int(args[3]) if len(args) > 3 else 0))
            want = {T_ZB_DISCOVER, T_ZB_RESULT}
        else:
            link.call(T_ZB_ZCL_READ, build_zb_read(int(args[1], 0), int(args[2], 0), int(args[3], 0), [int(a, 0) for a in args[4:]]))
            want = {T_ZB_ZCL_READ, T_ZB_RESULT}
        ev = link.wait_event(want, 25.0)
        if not ev:
            raise RadioError("no answer in 25 s")
        if ev[0] == T_ZB_RESULT:
            print("result", parse_zb_result(ev[1]))
        elif sub == "lqi":
            hdr, recs = parse_zb_lqi_ev(ev[1])
            print(hdr)
            for r in recs:
                print(r)
        elif sub == "discover":
            print(parse_zb_disc_ev(ev[1]))
        else:
            hdr, attrs = parse_zb_read_ev(ev[1])
            print(hdr)
            for a in attrs:
                print(a)
    else:
        raise RadioError("zb: state, stats, nbr, route, devices, scan [beacon|energy] [CHANNELS] [dwell-ms] [wait-s], link [seconds [interval]], "
                         "form|join CHANNELS [seconds [EXTPAN]], stop [factory], permit SECONDS|open [TARGET], leave, lqi SHORT [start], "
                         "discover SHORT ep|simple [EP] or read SHORT EP CLUSTER ATTR...")


# ---- BLE mode (srp_ble.h): GATT central and Bluetooth Mesh provisioner ----
T_BLE_SCAN, T_BLE_CONNECT, T_BLE_DISCONNECT, T_BLE_DISCOVER = 0x30, 0x31, 0x32, 0x33
T_BLE_READ, T_BLE_WRITE, T_BLE_NOTIFY, T_BLE_INFO = 0x34, 0x35, 0x36, 0x37
T_MESH_START, T_MESH_STOP, T_MESH_UNPROV, T_MESH_PROV = 0x38, 0x39, 0x3A, 0x3B
T_MESH_NODES, T_MESH_CFG, T_MESH_MSG, T_MESH_ADMIN = 0x3C, 0x3D, 0x3E, 0x3F
BLE_MODE = 4
BLE_PDUS = ["ADV_IND", "ADV_DIRECT_IND", "ADV_SCAN_IND", "ADV_NONCONN_IND", "SCAN_RSP"]
BLE_SCAN_ENDS = ["duration over", "stopped", "failed"]
BLE_CONN_STATES = ["disconnected", "connected", "connect failed"]
BLE_ATTR_KINDS = ["done", "service", "characteristic", "descriptor"]
BLE_CHR_PROPS = ["broadcast", "read", "write-no-rsp", "write", "notify", "indicate", "signed-write", "ext"]
MESH_PROV_RESULTS = ["provisioned", "failed", "link closed early", "timeout"]
# MESH_CFG ops: name -> (op, parameter layout); the layouts that end in a company ID take it as
# optional (default 0xFFFF, a Bluetooth SIG model).
MESH_CFG_OPS = {"comp": (1, ""), "appkey-add": (2, "<HH"), "bind": (3, "<HHHH"), "pub-set": (4, "<HHHBBBHH"),
                "sub-add": (5, "<HHHH"), "sub-del": (6, "<HHHH"), "reset": (7, ""), "ttl": (8, "<B"),
                "pub-get": (9, "<HHH"), "sub-get": (10, "<HHH")}
MESH_CFG_CID_LAST = {3, 4, 5, 6, 9, 10}
# fault-test, fault-clear and sub-get need an image whose hello has capability bit 13 (mesh models);
# "current" (8) is an event only: a node's published Health Current Status.
MESH_MSG_OPS = {"onoff-get": (1, ""), "onoff-set": (2, "<B"), "onoff-set-unack": (3, "<B"), "fault-get": (4, "<H"),
                "attention": (5, "<B"), "fault-test": (6, "<BH"), "fault-clear": (7, "<H")}
MESH_MSG_EVENT_NAMES = {8: "current"}


def ble_addr_str(b):
    """An address in NimBLE order (least significant byte first), printed most significant first."""
    return ":".join("%02x" % x for x in reversed(b))


def ble_addr_parse(text):
    """'aa:bb:cc:dd:ee:ff' or 'aa:bb:cc:dd:ee:ff/random' -> (addr type, addr in NimBLE order)."""
    addr, _, kind = text.partition("/")
    digits = addr.replace(":", "")
    if len(digits) != 12 or kind not in ("", "public", "random", "p", "r"):
        raise ValueError("a BLE address looks like aa:bb:cc:dd:ee:ff, or aa:bb:cc:dd:ee:ff/random")
    return (1 if kind in ("random", "r") else 0), bytes.fromhex(digits)[::-1]


def ble_addr_full(atype, addr):
    return ble_addr_str(addr) + ("/random" if atype == 1 else "")


def ble_uuid_str(u):
    """A UUID as it travels (little-endian, 2 or 16 bytes), printed."""
    if len(u) == 2:
        return "0x%04x" % struct.unpack("<H", u)[0]
    h = u[::-1].hex()
    return "%s-%s-%s-%s-%s" % (h[:8], h[8:12], h[12:16], h[16:20], h[20:])


def ble_ad_fields(data):
    """The AD structures of advertising data as (type, value); stops at a malformed one."""
    out, i = [], 0
    while i < len(data):
        n = data[i]
        if n == 0 or i + 1 + n > len(data):
            break
        out.append((data[i + 1], data[i + 2:i + 1 + n]))
        i += 1 + n
    return out


def ble_ad_name(data):
    fields = dict(reversed(ble_ad_fields(data)))     # the first of each type wins
    name = fields.get(0x09, fields.get(0x08, b""))
    return name.decode(errors="replace")


def build_ble_scan(on, flags=0, duration_s=0, min_rssi=-127):
    return struct.pack("<BBHb", on, flags, duration_s, min_rssi)


def parse_ble_scan_ev(pl):
    if len(pl) >= 11 and pl[0] == 0:
        n = pl[10]
        if n > 31 or 11 + n > len(pl):
            raise RadioError("BLE scan report: bad data length")
        return dict(kind="report", addr_type=pl[1], addr=pl[2:8], rssi=struct.unpack_from("<b", pl, 8)[0],
                    pdu=pl[9], data=bytes(pl[11:11 + n]))
    if len(pl) >= 10 and pl[0] == 1:
        reason, sent, dropped = struct.unpack_from("<BII", pl, 1)
        return dict(kind="done", reason=reason, sent=sent, dropped=dropped)
    raise RadioError("BLE scan event of %d bytes" % len(pl))


def build_ble_connect(atype, addr, timeout_ms=0, mtu=0):
    return struct.pack("<B6sHH", atype, addr, timeout_ms, mtu)


def parse_ble_conn(pl):
    if len(pl) < 13:
        raise RadioError("BLE connection event of %d bytes" % len(pl))
    state, reason, handle, mtu, atype, addr = struct.unpack_from("<BBHHB6s", pl)
    return dict(state=state, reason=reason, handle=handle, mtu=mtu, addr_type=atype, addr=addr)


def parse_ble_attr(pl):
    if len(pl) < 24:
        raise RadioError("BLE discovery event of %d bytes" % len(pl))
    kind, status, h1, h2, props, ulen, uuid = struct.unpack_from("<BBHHBB16s", pl)
    if ulen not in (0, 2, 16):
        raise RadioError("BLE discovery event: UUID length %d" % ulen)
    return dict(kind=kind, status=status, handle=h1, handle2=h2, props=props, uuid=uuid[:ulen])


def parse_ble_value(pl, with_len=True):
    """BLE_READ and BLE_NOTIFY events (handle, status or kind, length, data); BLE_WRITE events
    (handle, status) with with_len False."""
    if len(pl) < (5 if with_len else 3):
        raise RadioError("BLE value event of %d bytes" % len(pl))
    handle, status = struct.unpack_from("<HB", pl)
    if not with_len:
        return dict(handle=handle, status=status, data=b"")
    n = struct.unpack_from("<H", pl, 3)[0]
    if n > 512 or 5 + n > len(pl):
        raise RadioError("BLE value event: bad length")
    return dict(handle=handle, status=status, data=bytes(pl[5:5 + n]))


def parse_ble_info(pl):
    if len(pl) < 27:
        raise RadioError("BLE_INFO reply of %d bytes" % len(pl))
    addr, flags, tx, conn, mtu, ptype, peer, sent, dropped = struct.unpack_from("<6sBbHHB6sII", pl)
    names = [n for bit, n in ((1, "scanning"), (2, "connected"), (4, "connecting"), (8, "mesh")) if flags & bit]
    return dict(addr=ble_addr_str(addr), state=", ".join(names) or "idle", tx_dbm=tx,
                conn_handle="none" if conn == 0xFFFF else conn, mtu=mtu,
                peer=ble_addr_full(ptype, peer) if conn != 0xFFFF else "-", reports_sent=sent,
                reports_dropped=dropped)


def parse_mesh_started(pl):
    if len(pl) < 8:
        raise RadioError("MESH_START reply of %d bytes" % len(pl))
    own, nodes, iv = struct.unpack_from("<HHI", pl)
    return dict(own_addr="0x%04x" % own, nodes=nodes, iv_index=iv)


def parse_mesh_unprov(pl):
    if len(pl) < 27:
        raise RadioError("MESH_UNPROV event of %d bytes" % len(pl))
    uuid, addr, atype, oob, bearer, rssi = struct.unpack_from("<16s6sBHBb", pl)
    return dict(uuid=uuid, addr=addr, addr_type=atype, oob=oob, bearer=bearer, rssi=rssi)


def build_mesh_prov(uuid, addr, atype, bearer, unicast=0, oob=0):
    return struct.pack("<16s6sBBHH", uuid, addr, atype, bearer, unicast, oob)


def parse_mesh_prov_ev(pl):
    if len(pl) < 20:
        raise RadioError("MESH_PROV event of %d bytes" % len(pl))
    uuid, status, unicast, elements = struct.unpack_from("<16sBHB", pl)
    return dict(uuid=uuid, status=status, unicast=unicast, elements=elements)


def parse_mesh_nodes(pl):
    if len(pl) < 3:
        raise RadioError("MESH_NODES reply of %d bytes" % len(pl))
    total, count = struct.unpack_from("<HB", pl)
    if 3 + 24 * count > len(pl):
        raise RadioError("MESH_NODES reply: %d records do not fit" % count)
    nodes = []
    for i in range(count):
        unicast, elements, flags, uuid, net_idx, hint = struct.unpack_from("<HBB16sH2s", pl, 3 + 24 * i)
        nodes.append(dict(unicast=unicast, elements=elements, comp=bool(flags & 1), uuid=uuid, net_idx=net_idx,
                          dev_key_hint=hint))
    return total, nodes


def build_mesh_req(op, dst, params=b"", app_idx=None):
    """MESH_CFG (app_idx None) and MESH_MSG requests."""
    if app_idx is None:
        return struct.pack("<BH", op, dst) + params
    return struct.pack("<BHH", op, dst, app_idx) + params


def parse_mesh_ev(pl, with_flags):
    hdr = 7 if with_flags else 6
    if len(pl) < hdr:
        raise RadioError("mesh event of %d bytes" % len(pl))
    if with_flags:
        op, src, status, flags, n = struct.unpack_from("<BHBBH", pl)
    else:
        (op, src, status, n), flags = struct.unpack_from("<BHBH", pl), 0
    if hdr + n > len(pl):
        raise RadioError("mesh event: bad length")
    return dict(op=op, src=src, status=status, flags=flags, data=bytes(pl[hdr:hdr + n]))


def parse_mesh_keys(pl):
    if len(pl) < 38:
        raise RadioError("MESH_ADMIN KEYS reply of %d bytes" % len(pl))
    net, app, iv, own = struct.unpack_from("<16s16sIH", pl)
    return dict(net_key=net, app_key=app, iv_index=iv, own_addr=own)


def mesh_comp_str(data):
    """Composition data page 0 (CID, PID, VID, CRPL, features, elements), as lines."""
    if len(data) < 10:
        return ["composition data of %d bytes: %s" % (len(data), data.hex())]
    cid, pid, vid, crpl, feat = struct.unpack_from("<HHHHH", data)
    feats = [n for bit, n in ((1, "relay"), (2, "proxy"), (4, "friend"), (8, "low power")) if feat & bit]
    lines = ["company 0x%04x, product 0x%04x, version 0x%04x, replay list %d, features: %s" %
             (cid, pid, vid, crpl, ", ".join(feats) or "none")]
    i, el = 10, 0
    while i + 4 <= len(data):
        loc, ns, nv = struct.unpack_from("<HBB", data, i)
        i += 4
        if i + 2 * ns + 4 * nv > len(data):
            lines.append("element %d: truncated" % el)
            break
        sig = ["0x%04x" % m for m in struct.unpack_from("<%dH" % ns, data, i)]
        i += 2 * ns
        vnd = ["0x%04x:0x%04x" % (c, m) for c, m in
               (struct.unpack_from("<HH", data, i + 4 * k) for k in range(nv))]
        i += 4 * nv
        lines.append("element %d (location 0x%04x): SIG models %s%s" %
                     (el, loc, " ".join(sig) or "-", "; vendor models " + " ".join(vnd) if vnd else ""))
        el += 1
    return lines


def show_ble_event(t, pl):
    """Print one BLE-mode event. Returns the parsed event (or None)."""
    if t == T_BLE_SCAN:
        e = parse_ble_scan_ev(pl)
        if e["kind"] == "report":
            name = ble_ad_name(e["data"])
            pdu = BLE_PDUS[e["pdu"]] if e["pdu"] < len(BLE_PDUS) else "pdu %d" % e["pdu"]
            print("%-24s %4d dBm  %-15s %s%s" % (ble_addr_full(e["addr_type"], e["addr"]), e["rssi"], pdu,
                                                 repr(name) + " " if name else "", e["data"].hex()))
        else:
            print("scan ended: %s, %d reports, %d dropped" % (
                BLE_SCAN_ENDS[e["reason"]] if e["reason"] < 3 else e["reason"], e["sent"], e["dropped"]))
        return e
    if t == T_BLE_CONNECT:
        e = parse_ble_conn(pl)
        state = BLE_CONN_STATES[e["state"]] if e["state"] < 3 else "state %d" % e["state"]
        extra = ", handle %d, MTU %d" % (e["handle"], e["mtu"]) if e["state"] == 1 else \
            (", reason 0x%02x" % e["reason"] if e["reason"] else "")
        print("%s %s%s" % (state, ble_addr_full(e["addr_type"], e["addr"]), extra))
        return e
    if t == T_BLE_DISCOVER:
        e = parse_ble_attr(pl)
        if e["kind"] == 0:
            print("discovery done" + ("" if e["status"] == 0 else ", status 0x%02x" % e["status"]))
        elif e["kind"] == 1:
            print("service %s  handles %d-%d" % (ble_uuid_str(e["uuid"]), e["handle"], e["handle2"]))
        elif e["kind"] == 2:
            props = [n for i, n in enumerate(BLE_CHR_PROPS) if e["props"] & (1 << i)]
            print("  characteristic %s  value handle %d  %s" % (ble_uuid_str(e["uuid"]), e["handle2"],
                                                                "/".join(props)))
        else:
            print("    descriptor %s  handle %d" % (ble_uuid_str(e["uuid"]), e["handle"]))
        return e
    if t in (T_BLE_READ, T_BLE_WRITE, T_BLE_NOTIFY):
        e = parse_ble_value(pl, t != T_BLE_WRITE)
        what = {T_BLE_READ: "read", T_BLE_WRITE: "write"}.get(t)
        if what is None:
            what = "indication" if e["status"] == 1 else "notification"
            print("%s handle %d: %s" % (what, e["handle"], e["data"].hex()))
        elif e["status"] == 0:
            print("%s handle %d: ok%s" % (what, e["handle"], " " + e["data"].hex() if what == "read" else ""))
        else:
            print("%s handle %d: %s" % (what, e["handle"], "timeout or connection lost" if e["status"] == 0xFF
                                        else "ATT error 0x%02x" % e["status"]))
        return e
    if t == T_MESH_UNPROV:
        e = parse_mesh_unprov(pl)
        print("unprovisioned %s  %s  %s  OOB 0x%04x  %d dBm" % (
            e["uuid"].hex(), ble_addr_full(e["addr_type"], e["addr"]), "PB-GATT" if e["bearer"] == 2 else "PB-ADV",
            e["oob"], e["rssi"]))
        return e
    if t == T_MESH_PROV:
        e = parse_mesh_prov_ev(pl)
        res = MESH_PROV_RESULTS[e["status"]] if e["status"] < 4 else "status %d" % e["status"]
        print("%s: %s%s" % (e["uuid"].hex(), res, ", unicast 0x%04x, %d elements" % (e["unicast"], e["elements"])
                            if e["status"] == 0 else ""))
        return e
    if t in (T_MESH_CFG, T_MESH_MSG):
        e = parse_mesh_ev(pl, t == T_MESH_MSG)
        ops = MESH_CFG_OPS if t == T_MESH_CFG else MESH_MSG_OPS
        name = next((k for k, (op, _) in ops.items() if op == e["op"]), None) or \
            (MESH_MSG_EVENT_NAMES.get(e["op"]) if t == T_MESH_MSG else None) or "op %d" % e["op"]
        status = "ok" if e["status"] == 0 else ("timeout" if e["status"] == 0xFF else "status 0x%02x" % e["status"])
        head = "%s from 0x%04x: %s%s" % (name, e["src"], status, " (unsolicited)" if e["flags"] & 1 else "")
        if t == T_MESH_CFG and e["op"] == 1 and e["data"]:
            print(head)
            for line in mesh_comp_str(e["data"]):
                print("  " + line)
        elif t == T_MESH_MSG and e["op"] in (1, 2) and len(e["data"]) >= 1:
            d = e["data"]
            print(head + (", on" if d[0] else ", off") +
                  (", target %s, remaining 0x%02x" % ("on" if d[1] else "off", d[2]) if len(d) >= 3 else ""))
        elif t == T_MESH_CFG and e["op"] == 10 and e["status"] == 0:
            d = e["data"]
            subs = ["0x%04x" % struct.unpack_from("<H", d, i)[0] for i in range(0, len(d) - 1, 2)]
            print(head + ", subscribed to " + (" ".join(subs) if subs else "nothing"))
        elif t == T_MESH_MSG and e["op"] in (4, 6, 7, 8) and len(e["data"]) >= 3:
            d = e["data"]
            print(head + ", test 0x%02x, company 0x%04x, faults %s" %
                  (d[0], struct.unpack_from("<H", d, 1)[0], " ".join("0x%02x" % f for f in d[3:]) or "none"))
        else:
            print(head + (" " + e["data"].hex() if e["data"] else ""))
        return e
    print("event 0x%02x, %d bytes" % (t, len(pl)))
    return None


def ble_listen(link, seconds, until=None):
    """Print BLE events for `seconds`; stop early once until(type, event) is true. Returns that event."""
    end = time.monotonic() + seconds
    while True:
        left = end - time.monotonic()
        if left <= 0:
            return None
        got = link.wait_event(range(0x30, 0x40), min(left, 0.2))
        if got:
            e = show_ble_event(*got)
            if until and until(got[0], e):
                return e


def ble_command(link, args):
    in_mode(link, BLE_MODE)
    sub = args[0] if args else "info"
    rest = args[1:]
    link.events = []
    if sub == "info":
        pl = struct.pack("<b", int(rest[0])) if rest else b""
        for k, v in parse_ble_info(link.call(T_BLE_INFO, pl)).items():
            print("%-16s %s" % (k, v))
    elif sub == "scan":
        seconds = float(rest[0]) if rest and rest[0][0].isdigit() else 10.0
        flags = (1 if "active" in rest else 0) | (2 if "all" in rest else 0)
        rssi = next((int(x) for x in rest if x.startswith("-")), -127)
        link.call(T_BLE_SCAN, build_ble_scan(1, flags, max(1, int(seconds + 0.999)), rssi))
        ble_listen(link, seconds + 2, lambda t, e: t == T_BLE_SCAN and e["kind"] == "done")
    elif sub == "stop":
        link.call(T_BLE_SCAN, build_ble_scan(0))
        ble_listen(link, 1.0, lambda t, e: t == T_BLE_SCAN and e["kind"] == "done")
    elif sub == "connect" and rest:
        atype, addr = ble_addr_parse(rest[0])
        mtu = int(rest[1]) if len(rest) > 1 else 0
        link.call(T_BLE_CONNECT, build_ble_connect(atype, addr, 0, mtu))
        if not ble_listen(link, 8.0, lambda t, e: t == T_BLE_CONNECT):
            print("no connection event within 8 s")
    elif sub == "disconnect":
        link.call(T_BLE_DISCONNECT)
        ble_listen(link, 3.0, lambda t, e: t == T_BLE_CONNECT)
    elif sub == "discover":
        link.call(T_BLE_DISCOVER)
        if not ble_listen(link, 30.0, lambda t, e: t == T_BLE_DISCOVER and e["kind"] == 0):
            print("discovery did not finish within 30 s")
    elif sub == "read" and rest:
        link.call(T_BLE_READ, struct.pack("<H", int(rest[0], 0)))
        ble_listen(link, 10.0, lambda t, e: t == T_BLE_READ)
    elif sub in ("write", "subscribe") and rest:
        handle = int(rest[0], 0)
        if sub == "subscribe":      # rest[0] is the CCCD (descriptor 0x2902) handle
            data, flags = (b"\x02\x00" if "indicate" in rest else b"\x00\x00" if "off" in rest else b"\x01\x00"), 0
        else:
            if len(rest) < 2:
                raise RadioError("ble write HANDLE HEX [norsp]")
            data, flags = bytes.fromhex(rest[1]), 1 if "norsp" in rest[2:] else 0
        link.call(T_BLE_WRITE, struct.pack("<HB", handle, flags) + data)
        ble_listen(link, 10.0, lambda t, e: t == T_BLE_WRITE)
    elif sub == "listen":
        ble_listen(link, float(rest[0]) if rest else 30.0)
    else:
        raise RadioError("ble: info [dBm], scan [seconds] [active] [all] [-RSSI], stop, connect ADDR[/random] [MTU], "
                         "disconnect, discover, read HANDLE, write HANDLE HEX [norsp], "
                         "subscribe CCCD_HANDLE [indicate|off], listen [seconds]")


def mesh_ints(words):
    return [int(w, 0) for w in words]


def mesh_command(link, args):
    in_mode(link, BLE_MODE)
    sub = args[0] if args else "nodes"
    rest = args[1:]
    link.events = []
    if sub == "start":
        own = int(rest[0], 0) if rest and rest[0][0].isdigit() else 0
        r = parse_mesh_started(link.call(T_MESH_START, struct.pack("<HB", own, 1 if "fresh" in rest else 0),
                                         timeout=5.0))
        for k, v in r.items():
            print("%-10s %s" % (k, v))
    elif sub == "stop":
        link.call(T_MESH_STOP, bytes([1 if "erase" in rest else 0]), timeout=5.0)
        print("mesh stopped" + (", network erased" if "erase" in rest else ""))
    elif sub == "unprov":
        ble_listen(link, float(rest[0]) if rest else 10.0)
    elif sub == "prov" and rest:
        uuid = bytes.fromhex(rest[0])
        if len(uuid) != 16:
            raise ValueError("the device UUID is 16 bytes (32 hex digits)")
        unicast = int(rest[1], 0) if len(rest) > 1 and rest[1][0].isdigit() else 0
        gatt = "gatt" in rest
        print("waiting up to 15 s for its beacon")
        beacon = ble_listen(link, 15.0, lambda t, e: t == T_MESH_UNPROV and e["uuid"] == uuid and
                            (e["bearer"] == 2) == gatt)
        if not beacon:
            raise RadioError("no beacon from that device (bearer %s)" % ("PB-GATT" if gatt else "PB-ADV"))
        link.call(T_MESH_PROV, build_mesh_prov(uuid, beacon["addr"], beacon["addr_type"], beacon["bearer"], unicast,
                                               beacon["oob"]))
        if not ble_listen(link, 60.0, lambda t, e: t == T_MESH_PROV and e["uuid"] == uuid):
            print("no result within 60 s")
    elif sub == "nodes":
        first = 0
        while True:
            total, nodes = parse_mesh_nodes(link.call(T_MESH_NODES, struct.pack("<H", first)))
            for n in nodes:
                print("0x%04x  %d elements  %s  net key %d  dev key %s..  %s" % (
                    n["unicast"], n["elements"], n["uuid"].hex(), n["net_idx"], n["dev_key_hint"].hex(),
                    "composition stored" if n["comp"] else "no composition"))
            first += len(nodes)
            if not nodes or first >= total:
                break
        print("%d nodes" % total)
    elif sub == "cfg" and len(rest) >= 2 and rest[0] in MESH_CFG_OPS:
        op, fmt = MESH_CFG_OPS[rest[0]]
        vals = mesh_ints(rest[2:])
        want = len(fmt) - 1 if fmt else 0
        if op in MESH_CFG_CID_LAST and len(vals) == want - 1:
            vals.append(0xFFFF)
        if len(vals) != want:
            raise RadioError("mesh cfg %s takes %d numbers after the destination" % (rest[0], want))
        link.call(T_MESH_CFG, build_mesh_req(op, int(rest[1], 0), struct.pack(fmt, *vals) if fmt else b""))
        if not ble_listen(link, 12.0, lambda t, e: t == T_MESH_CFG and e["op"] == op):
            print("no answer within 12 s")
    elif sub == "msg" and len(rest) >= 2 and rest[0] in MESH_MSG_OPS:
        op, fmt = MESH_MSG_OPS[rest[0]]
        vals = mesh_ints(rest[2:])
        if len(vals) != (len(fmt) - 1 if fmt else 0):
            raise RadioError("mesh msg %s takes %d numbers after the destination" % (rest[0], len(fmt) - 1 if fmt else 0))
        link.call(T_MESH_MSG, build_mesh_req(op, int(rest[1], 0), struct.pack(fmt, *vals) if fmt else b"", 0))
        if op != 3 and not ble_listen(link, 12.0, lambda t, e: t == T_MESH_MSG and e["op"] == op):
            print("no answer within 12 s")
    elif sub == "keys":
        # The keys themselves are not printed: a fingerprint is enough to compare two copies.
        k = parse_mesh_keys(link.call(T_MESH_ADMIN, b"\x01"))
        fp = lambda key: zlib.crc32(key).to_bytes(4, "big").hex()
        print("own address  0x%04x\niv index     %d\nnet key      crc32 %s\napp key      crc32 %s" % (
            k["own_addr"], k["iv_index"], fp(k["net_key"]), fp(k["app_key"])))
    elif sub == "node-del" and rest:
        link.call(T_MESH_ADMIN, struct.pack("<BH", 2, int(rest[0], 0)))
        print("node 0x%04x forgotten" % int(rest[0], 0))
    elif sub == "listen":
        ble_listen(link, float(rest[0]) if rest else 30.0)
    else:
        raise RadioError("mesh: start [OWN_ADDR] [fresh], stop [erase], unprov [seconds], "
                         "prov UUIDHEX [UNICAST] [gatt], nodes, cfg OP DST [numbers], msg OP DST [numbers], keys, "
                         "node-del UNICAST, listen [seconds]; cfg ops: %s; msg ops: %s" %
                         (" ".join(MESH_CFG_OPS), " ".join(MESH_MSG_OPS)))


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
    # Wi-Fi payloads: bytes from the C codecs (sapp_radio/shared/srp_wifi.c), same as tests/host/test_srp_wifi.c
    ap_hex = ("0211223344550753656e746e6c35000000000000000000000000000000000000000000000000009501bd0604043803035553"
              "859b")
    ap = parse_wifi_ap(bytes.fromhex(ap_hex))
    check(ap["ssid"] == "Sentnl5" and ap["bssid"] == "02:11:22:33:44:55" and ap["channel"] == 149 and
          ap["rssi"] == -67 and ap["auth"] == "WPA3-SAE" and ap["phy"] == "802.11ax" and ap["bw"] == "80" and
          ap["ftm"] and ap["wps"] and ap["country"] == "US" and ap["bss_color"] == 5 and ap["color_off"] and
          ap["center"] == 155 and ap["second"] == 1, "wifi ap record")
    total, page = parse_wifi_scan_get(struct.pack("<HB", 90, 2) + bytes.fromhex(ap_hex) * 2)
    check(total == 90 and len(page) == 2 and page[1]["channel"] == 149, "wifi scan page")
    st_hex = ("030f152c02cc3804071020304050600953656e74696e656c350000000000000000000000000000000000000000000000c0a8012a"
              "ffffff00c0a8010101010101d4c3b2a1aabbccddeeff")
    st = parse_wifi_status(bytes.fromhex(st_hex))
    check(st["state"] == 3 and st["state_name"] == "got IP" and st["reason"] == 15 and st["bridge"] and st["v"] and
          st["pmf"] and not st["k"] and st["channel"] == 44 and st["rssi"] == -52 and st["phy"] == "802.11ax" and
          st["bw"] == "160" and st["auth"] == "WPA2/WPA3" and st["ssid"] == "Sentinel5" and
          st["bssid"] == "10:20:30:40:50:60" and st["ip"] == "192.168.1.42" and st["netmask"] == "255.255.255.0" and
          st["gateway"] == "192.168.1.1" and st["dns"] == "1.1.1.1" and st["since_ms"] == 0xA1B2C3D4 and
          st["mac"] == "aa:bb:cc:dd:ee:ff", "wifi state")
    check(parse_wifi_scan_done(bytes.fromhex("030201")) == dict(count=0x203, status=1), "wifi scan done")
    ftm = parse_wifi_ftm(bytes.fromhex("01020304050602070403020114131211feffffff"))
    check(ftm["bssid"] == "01:02:03:04:05:06" and ftm["status_name"] == "rejected" and ftm["entries"] == 7 and
          ftm["rtt_raw_ns"] == 0x01020304 and ftm["rtt_est_ns"] == 0x11121314 and ftm["dist_cm"] == 0xFFFFFFFE, "wifi ftm")
    csi = parse_wifi_csi(bytes.fromhex("bebafecab9a106010b01080001fe03fc05fa07f8"))
    check(csi["timestamp_us"] == 0xCAFEBABE and csi["rssi"] == -71 and csi["noise"] == -95 and csi["channel"] == 6 and
          csi["flags"] == 1 and csi["len"] == 8 and csi["data"] == [1, -2, 3, -4, 5, -6, 7, -8], "wifi csi")
    try:
        parse_wifi_csi(bytes.fromhex("bebafecab9a106010b010800") + b"\x01")
        check(False, "wifi csi short")
    except RadioError:
        pass
    pg = parse_wifi_ping(bytes.fromhex("0b0a014040e20100d0a1"))
    check(pg["seq"] == 0x0A0B and pg["status_name"] == "timeout" and pg["ttl"] == 64 and pg["rtt_us"] == 123456 and
          pg["rssi"] == -48 and pg["channel"] == 161, "wifi ping")
    cf = parse_wifi_config(bytes.fromhex("fd015553"))
    check(cf == dict(max_tx_dbm=-3, power_save=True, country="US"), "wifi config")
    check(build_wifi_scan(2, 3, 0x132, 36).hex() == "0203320124", "wifi scan request")
    check(build_wifi_connect(b"lab1", b"hunter2hunt", 0x23, 6, parse_mac("a0:b1:c2:d3:e4:f5")).hex() ==
          "2306a0b1c2d3e4f5046c616231" + "00" * 28 + "0b68756e7465723268756e74" + "00" * 53, "wifi connect request")
    check(len(build_wifi_connect(b"x", b"")) == WIFI_CONNECT_LEN, "wifi connect length")
    for bad_args in ((b"", b""), (b"x" * 33, b""), (b"x", b"short"), (b"x", b"y" * 65)):
        try:
            build_wifi_connect(*bad_args)
            check(False, "wifi connect refuses %r" % (bad_args,))
        except ValueError:
            pass
    check(build_wifi_ftm(bytes([1, 2, 3, 4, 5, 6]), 11, 24, 3).hex() == "0102030405060b1803", "wifi ftm request")
    check(build_wifi_csi(1, 5, 0x102).hex() == "01050201", "wifi csi request")
    check(build_wifi_ping(bytes([8, 8, 4, 4]), 0x102, 56, 10, 0x304).hex() == "08080404020138000a000403", "wifi ping request")
    check(build_wifi_config(-3, 1).hex() == "fd010000", "wifi config request")
    check(wifi_auth_str(6) == "WPA3-SAE" and wifi_auth_str(11) == "?" and wifi_auth_str(200) == "?", "wifi auth names")
    check(wifi_phy_str(0x3F) == "802.11ax" and wifi_phy_str(0x0B) == "802.11g" and wifi_phy_str(0) == "?", "wifi phy names")
    check(wifi_band_str(14) == "2.4 GHz" and wifi_band_str(36) == "5 GHz", "wifi band names")
    check(parse_mac("A0:b1:c2:d3:e4:f5") == bytes.fromhex("a0b1c2d3e4f5") and parse_ip("8.8.4.4") == bytes([8, 8, 4, 4]),
          "wifi address parsers")
    # nRF24 payloads: the layouts that tests/host/test_nrf24.c checks in C
    check(nrf_scan_req(0, 125, 300, 20, 5).hex() == "007d2c01140500", "nrf scan request")
    check(nrf_carrier_req(40, 20, 100, 50).hex() == "281400640032", "nrf carrier request")
    check(struct.calcsize("<BBBBBBIII") == 18, "nrf info size")
    check(struct.calcsize("<HHHH") == 8, "nrf txdone size")
    # Zigbee payloads: the layouts that tests/host/test_srp_zigbee.c checks in C
    check(build_zb_scan(2, 0x07FFF800, 250).hex() == "02" "00f8ff07" "fa00", "zigbee scan request")
    check(build_zb_scan(1, 1 << 11, 0, 0xBEEF).hex() == "01" "00080000" "0000" "efbe", "zigbee scan request with a token")
    check(parse_zb_scan_tail(bytes.fromhex("010100")) is None, "zigbee scan event, old layout")
    check(parse_zb_scan_tail(bytes.fromhex("010100" "0000" "00080000" "0700")) == dict(token=0, mask=1 << 11, gen=7),
          "zigbee scan event tail")
    check(parse_zb_scan_tail(bytes.fromhex("020001" + "00" * 16 + "3412" "00f8ff07" "0201")) ==
          dict(token=0x1234, mask=0x07FFF800, gen=0x0102), "zigbee scan event tail after a beacon")
    check(build_zb_page(2, 8).hex() == "0200" "08", "zigbee page request")
    check(parse_zb_scan_ev(bytes.fromhex("02" "00" "01" "0f" "3412" "0102030405060708" "7856" "5a" "ce" "05"))[2][0]["pan"] == "0x1234",
          "zigbee beacon event")
    check(build_zb_net(2, 1 << 25).hex() == "02" "00000002" "00" "00" "0000000000000000", "zigbee net request")
    check(build_zb_net(1, 1 << 25, ext_pan=0x1122334455667788).hex().endswith("8877665544332211"), "zigbee net request, ext PAN")
    check(build_zb_permit(60, token=0x1234).hex() == "3c" "feff" "3412" and build_zb_permit(0xFF, 0xFFFC, 1).hex() == "ff" "fcff" "0100", "zigbee permit request")
    check(build_zb_leave(0xBEEF).hex() == "feff" "00" "efbe", "zigbee leave request")
    check(build_zb_lqi(0x1234, 3, 7).hex() == "3412" "03" "0700", "zigbee mgmt_lqi request")
    check(build_zb_discover(0x1234, 2, 1, 0, 9).hex() == "3412" "02" "01" "0000" "0900", "zigbee discover request")
    check(build_zb_read(0x1234, 1, 0, [4, 5], 0, 0x0102).hex() == "3412" "01" "0000" "02" "0400" "0500" "0000" "0201", "zigbee read request")
    total, devs = parse_zb_devices(bytes.fromhex("0100" "01" "11" "0100" "0102030405060708" "02" "01" "00" "ffff" "ffff"))
    check(total == 1 and devs[0]["last_seen_s"] == "n/a" and devs[0]["parent"] == "n/a" and not devs[0]["neighbour"], "zigbee devices reply")
    total, devs = parse_zb_devices(bytes.fromhex("0100" "01" "13" "0100" "0102030405060708" "02" "00" "50" "0000" "5a00" "eeee"))
    check(devs[0]["lqi"] == 0x50 and devs[0]["parent"] == "0x0000" and devs[0]["last_seen_s"] == 90, "zigbee devices reply, longer records")
    hdr, recs = parse_zb_lqi_ev(bytes.fromhex("0700" "00" "3412" "05" "03" "01" "10" "7856" "0102030405060708" "01" "01" "04" "01" "02" "c8"))
    check(hdr["total"] == 5 and recs[0]["lqi"] == 200 and recs[0]["permit"] == "yes" and recs[0]["rel"] == "previous child" and
          recs[0]["ieee"] == "0807060504030201", "zigbee mgmt_lqi event")
    d = parse_zb_disc_ev(bytes.fromhex("0900" "02" "00" "3412" "01" "0401" "0800" "01" "02" "01" "02" "0000" "0600" "1900"))
    check(d["out_clusters"] == ["0x0019"] and d["out_cut"] and not d["in_cut"], "zigbee simple descriptor event")
    check(parse_zb_result(bytes.fromhex("0000" "04" "02"))["status"] == "left" and parse_zb_result(bytes.fromhex("0000" "05" "02"))["cls"] == "bdb",
          "zigbee result event")
    check(parse_zb_disc_ev(bytes.fromhex("0900" "01" "00" "3412" "02" "01f2"))["endpoints"] == [1, 242], "zigbee endpoints event")
    attrs = parse_zb_read_ev(bytes.fromhex("0201" "3412" "01" "0000" "02" "0400" "00" "42" "00" "04" "0353656e" "0500" "86" "00" "00" "00"))[1]
    check(attrs[0]["value"] == "0353656e" and not attrs[0]["cut"] and attrs[1]["status"] == 0x86, "zigbee read event")
    check(parse_zb_stats(bytes.fromhex("01000000" "ffffffff" "ffffffff" "ffffffff" "ffffffff" "00100000" "00080000"))["heap_free"] == 4096,
          "zigbee stats")
    # ESP-NOW payloads: the layouts that tests/host/test_srp_espnow.c checks in C
    check(build_espnow_config(149, 1, bytes([0xA5, 0, 0x7F])).hex() == "9501" "03" "a5007f", "espnow config request")
    check(build_espnow_config(1).hex() == "010000", "espnow config request, no filter")
    for bad_args in ((1, 0, bytes(9)), (1, 2, b"")):
        try:
            build_espnow_config(*bad_args)
            check(False, "espnow config refuses %r" % (bad_args,))
        except ValueError:
            pass
    check(build_espnow_send(bytes.fromhex("021122334455"), b"\x01\x02\x03").hex() == "021122334455010203",
          "espnow send request")
    for bad_data in (b"", bytes(251)):
        try:
            build_espnow_send(bytes(6), bad_data)
            check(False, "espnow send refuses %d bytes" % len(bad_data))
        except ValueError:
            pass
    check(len(build_espnow_send(bytes(6), bytes(250))) == 256, "espnow send, 250 bytes")
    rxe = parse_espnow_rx(bytes.fromhex("a0b1c2d3e4f5bd0b04030201ffa0fe"))
    check(rxe == dict(src="a0:b1:c2:d3:e4:f5", rssi=-67, channel=11, t_ms=0x01020304, data=bytes.fromhex("ffa0fe")),
          "espnow rx event")
    for bad in ("a0b1c2d3e4f5bd0b04030201", "00" * 263):
        try:
            parse_espnow_rx(bytes.fromhex(bad))
            check(False, "espnow rx event of %d hex chars" % len(bad))
        except RadioError:
            pass
    check(parse_espnow_sent(bytes.fromhex("020101")) == dict(send_id=0x0102, status="failed"), "espnow send event")
    check(parse_espnow_sent(bytes.fromhex("ffff00"))["status"] == "delivered", "espnow send event, delivered")
    for bad in ("0201", "020102"):
        try:
            parse_espnow_sent(bytes.fromhex(bad))
            check(False, "espnow send event " + bad)
        except RadioError:
            pass
    stt = parse_espnow_stat(bytes.fromhex("04030201050000000600000007000000ffffffffa5102030405060"))
    check(stt == dict(rx=0x01020304, rx_dropped=5, rx_filtered=6, tx=7, tx_fail=0xFFFFFFFF, channel=0xa5,
                      own_mac="10:20:30:40:50:60"), "espnow stat")
    try:
        parse_espnow_stat(bytes(26))
        check(False, "espnow stat short")
    except RadioError:
        pass
    # the BLE mode payloads: bytes from the C codecs (sapp_radio/shared/srp_ble.c)
    check(build_ble_scan(1, 3, 300, -80).hex() == "01032c01b0", "ble scan")
    r = parse_ble_scan_ev(bytes.fromhex("00010102030405c6c404050409616263"))
    check(r == dict(kind="report", addr_type=1, addr=bytes.fromhex("0102030405c6"), rssi=-60, pdu=4,
                    data=b"\x04\x09abc"), "ble scan report")
    check(ble_addr_full(r["addr_type"], r["addr"]) == "c6:05:04:03:02:01/random", "ble address order")
    check(ble_addr_parse("c6:05:04:03:02:01/random") == (1, bytes.fromhex("0102030405c6")), "ble address parse")
    check(ble_ad_name(r["data"]) == "abc", "ble name")
    check(parse_ble_scan_ev(bytes.fromhex("01010403020107000000")) ==
          dict(kind="done", reason=1, sent=0x01020304, dropped=7), "ble scan done")
    for bad in ("00010102030405c6c404200409616263", "000101020304", "0101040302"):
        try:
            parse_ble_scan_ev(bytes.fromhex(bad))
            check(False, "ble scan event " + bad)
        except RadioError:
            pass
    check(build_ble_connect(1, bytes([1, 2, 3, 4, 5, 6]), 3000, 185).hex() == "01010203040506b80bb900", "ble connect")
    check(parse_ble_conn(bytes.fromhex("01134000b90000010203040506")) ==
          dict(state=1, reason=0x13, handle=0x40, mtu=185, addr_type=0, addr=bytes([1, 2, 3, 4, 5, 6])), "ble conn")
    check(parse_ble_attr(bytes.fromhex("0200100011001202192a" + "00" * 14)) ==
          dict(kind=2, status=0, handle=0x10, handle2=0x11, props=0x12, uuid=b"\x19\x2a"), "ble attr")
    check(ble_uuid_str(b"\x19\x2a") == "0x2a19", "ble uuid 16")
    check(ble_uuid_str(bytes.fromhex("9ecadc240ee5a9e093f3a3b50100406e")) == "6e400001-b5a3-f393-e0a9-e50e24dcca9e",
          "ble uuid 128")
    check(parse_ble_value(bytes.fromhex("1100000300640001")) == dict(handle=0x11, status=0, data=b"\x64\x00\x01"),
          "ble read event")
    check((struct.pack("<HB", 0x12, 1) + b"\x01\x00").hex() == "1200010100", "ble write")
    check(parse_ble_value(bytes.fromhex("120003"), False) == dict(handle=0x12, status=3, data=b""), "ble write event")
    check(parse_ble_value(bytes.fromhex("110001010055")) == dict(handle=0x11, status=1, data=b"\x55"), "ble notify")
    i = parse_ble_info(bytes.fromhex("0102030405060a094000b900010605040302010a00000002000000"))
    check(i == dict(addr="06:05:04:03:02:01", state="connected, mesh", tx_dbm=9, conn_handle=0x40, mtu=185,
                    peer="01:02:03:04:05:06/random", reports_sent=10, reports_dropped=2), "ble info")
    check(struct.pack("<HB", 1, 1).hex() == "010001", "mesh start")
    check(parse_mesh_started(bytes.fromhex("0100030044332211")) == dict(own_addr="0x0001", nodes=3,
                                                                        iv_index=0x11223344), "mesh started")
    uuid = bytes.fromhex("dddd0102030405060708090a0b0c0d0e")
    check(parse_mesh_unprov(bytes.fromhex("dddd0102030405060708090a0b0c0d0e01020304050600000001c9")) ==
          dict(uuid=uuid, addr=bytes([1, 2, 3, 4, 5, 6]), addr_type=0, oob=0, bearer=1, rssi=-55), "mesh unprov")
    check(build_mesh_prov(uuid, bytes([1, 2, 3, 4, 5, 6]), 0, 1, 5, 0x20).hex() ==
          "dddd0102030405060708090a0b0c0d0e010203040506000105002000", "mesh prov")
    check(parse_mesh_prov_ev(bytes.fromhex("dddd0102030405060708090a0b0c0d0e00050002")) ==
          dict(uuid=uuid, status=0, unicast=5, elements=2), "mesh prov event")
    total, nodes = parse_mesh_nodes(bytes.fromhex("010001" + "05000201dddd0102030405060708090a0b0c0d0e0000abcd"))
    check(total == 1 and nodes == [dict(unicast=5, elements=2, comp=True, uuid=uuid, net_idx=0,
                                        dev_key_hint=b"\xab\xcd")], "mesh nodes")
    check(build_mesh_req(3, 5, struct.pack("<HHHH", 5, 0, 0x1000, 0xFFFF)).hex() == "030500050000000010ffff",
          "mesh cfg request")
    check(build_mesh_req(2, 0xC000, b"\x01", 0).hex() == "0200c0000001", "mesh msg request")
    check(parse_mesh_ev(bytes.fromhex("020500000000"), False) == dict(op=2, src=5, status=0, flags=0, data=b""),
          "mesh cfg event")
    check(parse_mesh_ev(bytes.fromhex("01060000010300010000"), True) ==
          dict(op=1, src=6, status=0, flags=1, data=b"\x01\x00\x00"), "mesh msg event")
    k = parse_mesh_keys(bytes.fromhex("11" * 16 + "22" * 16 + "050000000100"))
    check(k == dict(net_key=b"\x11" * 16, app_key=b"\x22" * 16, iv_index=5, own_addr=1), "mesh keys")
    check(all(len(f) - 1 == n for f, n in ((MESH_CFG_OPS["bind"][1], 4), (MESH_CFG_OPS["pub-set"][1], 8))) and
          struct.calcsize(MESH_CFG_OPS["pub-set"][1]) == 13 and struct.calcsize(MESH_CFG_OPS["pub-get"][1]) == 6 and
          struct.calcsize(MESH_CFG_OPS["sub-get"][1]) == 6 and struct.calcsize(MESH_MSG_OPS["fault-test"][1]) == 3 and
          struct.calcsize(MESH_MSG_OPS["fault-clear"][1]) == 2,
          "mesh cfg layouts")
    comp = mesh_comp_str(bytes.fromhex("e502000001000a000300" + "0000" + "0201" + "00000210" + "e5020100"))
    check(comp[0].startswith("company 0x02e5") and "relay, proxy" in comp[0] and
          comp[1] == "element 0 (location 0x0000): SIG models 0x0000 0x1002; vendor models 0x02e5:0x0001",
          "mesh composition")
    print("selftest: %s" % ("ok" if fails == 0 else "%d failed" % fails))
    return 1 if fails else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port of the C5 (bench build: its USB port)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("cmd", choices=["hello", "ping", "stat", "region", "mode", "reboot", "cc", "nrf", "espnow", "zb", "ble", "mesh", "selftest",
                                    "154-config", "154-scan", "154-rx", "154-tx", "154-stats",
                                    "wifi-scan", "wifi-connect", "wifi-state", "wifi-ping", "wifi-ftm", "wifi-csi",
                                    "wifi-config", "wifi-disconnect"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--sold", action="store_true", help="region: mark the unit as sold")
    ap.add_argument("--channel", type=int, help="154-*: channel 11-26; wifi-ftm: the access point's channel")
    ap.add_argument("--power", type=int, default=0,
                    help="154-*: transmit power in dBm (the C5 caps it), default 0; "
                         "wifi-config: transmit power limit in dBm (0: the C5's cap)")
    ap.add_argument("--channels", default="11-26", help="154-scan: e.g. 11-26 or 11,15,20-22")
    ap.add_argument("--dwell", type=int, default=100, help="154-scan: ms per channel, 1-1000")
    ap.add_argument("--seconds", type=float, help="154-rx: how long to capture (default 10); wifi-csi: how long to record")
    ap.add_argument("--pcap", help="154-rx: also write the frames to this PCAP file")
    ap.add_argument("--cca", action="store_true", help="154-tx: listen first, give up if the channel is busy")
    ap.add_argument("--band", choices=["2", "5", "both"], default="both", help="wifi-scan: band to scan")
    ap.add_argument("--passive", action="store_true", help="wifi-scan: listen only, no probe requests")
    ap.add_argument("--hidden", action="store_true", help="wifi-scan: also list hidden networks")
    ap.add_argument("--ssid", help="wifi-ping, wifi-csi: join this network first (passphrase as for wifi-connect)")
    ap.add_argument("--bridge", action="store_true", help="wifi-connect: pass Ethernet frames, no IP on the C5")
    ap.add_argument("--5g", dest="only5g", action="store_true", help="wifi-connect: 5 GHz only")
    ap.add_argument("--2g", dest="only2g", action="store_true", help="wifi-connect: 2.4 GHz only")
    ap.add_argument("--bssid", help="wifi-connect: join only this access point (aa:bb:cc:dd:ee:ff)")
    ap.add_argument("--kv", action="store_true", help="wifi-connect: 802.11k/v roaming")
    ap.add_argument("--ft", action="store_true", help="wifi-connect: 802.11r fast transition")
    ap.add_argument("--count", type=int, default=10, help="wifi-ping: probes (default 10)")
    ap.add_argument("--interval", type=int, default=1000, help="wifi-ping: ms between probes (default 1000)")
    ap.add_argument("--rate", type=int, default=0, help="wifi-csi: gateway pings per second (local mode)")
    ap.add_argument("--csv", help="wifi-csi: write the records to this file")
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
        elif a.cmd.startswith("wifi-"):
            wifi_cmd(link, a)
            return 0
        elif a.cmd == "nrf":
            nrf_command(link, a.args)
        elif a.cmd == "espnow":
            espnow_command(link, a.args)
        elif a.cmd == "zb":
            zb_command(link, a.args)
        elif a.cmd == "ble":
            ble_command(link, a.args)
        elif a.cmd == "mesh":
            mesh_command(link, a.args)
    except (RadioError, ValueError) as e:
        print("error:", e)
        return 1
    for t, pl in link.events:
        print("event 0x%02x, %d bytes" % (t, len(pl)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
