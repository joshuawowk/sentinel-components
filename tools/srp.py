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
            for flags, t, seq, pl in self.parser.feed(self.ser.read(4096)):
                if flags & F_EVENT:
                    self.events.append((t, pl))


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
    print("selftest: %s" % ("ok" if fails == 0 else "%d failed" % fails))
    return 1 if fails else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port of the C5 (bench build: its USB port)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("cmd", choices=["hello", "ping", "stat", "region", "mode", "reboot", "selftest", "wifi-scan",
                                    "wifi-connect", "wifi-state", "wifi-ping", "wifi-ftm", "wifi-csi", "wifi-config",
                                    "wifi-disconnect"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--sold", action="store_true", help="region: mark the unit as sold")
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
    ap.add_argument("--channel", type=int, help="wifi-ftm: the access point's channel")
    ap.add_argument("--seconds", type=float, help="wifi-csi: how long to record")
    ap.add_argument("--rate", type=int, default=0, help="wifi-csi: gateway pings per second (local mode)")
    ap.add_argument("--csv", help="wifi-csi: write the records to this file")
    ap.add_argument("--power", type=int, default=0, help="wifi-config: transmit power limit in dBm (0: the C5's cap)")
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
        elif a.cmd.startswith("wifi-"):
            wifi_cmd(link, a)
            return 0
    except (RadioError, ValueError) as e:
        print("error:", e)
        return 1
    for t, pl in link.events:
        print("event 0x%02x, %d bytes" % (t, len(pl)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
