# sapp_ethdec

Decoders for Ethernet frames, link statistics and PCAP files, for the Ethernet tap app (the Tab5 sits
passively on a 10/100 link and shows what crosses it) and the Ethernet diagnostic tool. Plain C11, no
ESP-IDF includes, one `malloc` (the statistics object). `tests/host/test_ethdec.c` builds and runs it
on a PC. Header: `include/ethdec.h`. Where the details came from: `CLEAN-ROOM.md`.

## What it decodes

| Area | What comes out |
|---|---|
| Ethernet | Addresses, up to two VLAN tags (802.1Q 0x8100, 802.1ad 0x88a8, 0x9100) with VID and PCP, 802.3 length frames with LLC and SNAP, broadcast and multicast tests |
| IPv4, IPv6 | Addresses, TTL/hop limit, protocol after IPv6 extension headers (hop-by-hop, routing, destination options, fragment, AH), non-first fragments, TCP/UDP ports and TCP flags, ICMP/ICMPv6 type and code, the L4 payload |
| Protocol mix | `ethd_classify()` puts each frame in one bucket (ARP, ICMP, NDP, DHCP, DNS, mDNS, HTTPS, LLDP, CDP, STP, LACP, EAPOL, ...; see `ethd_proto_t`) |
| LLDP | Chassis and port ID, TTL, port description, system name and description, capabilities, first management address, 802.1 PVID and VLAN names, 802.3 MAC/PHY, power via MDI and max frame size, LLDP-MED network policy and extended power |
| CDP | Version, TTL, device ID, port ID, platform, software version (first line), VTP domain, system name, capabilities, native VLAN, voice VLAN, duplex, power, first IPv4 address and first management IPv4 address |
| STP | Config, RST and TCN BPDUs: root and bridge ID, cost, port, timers, TC flag; Cisco PVST+ with the originating VLAN |
| ARP | Request, reply, gratuitous, probe (RFC 5227) |
| DHCPv4 | Message type, xid, client MAC, the four addresses, options 1, 3, 6, 12, 15, 50, 51, 53, 54, 60 and the presence of 82 |
| IPv6 router advertisements | Flags, lifetime, source link-layer address, first prefix, MTU, first RDNSS address |
| Text | MAC, IPv4 and IPv6 (RFC 5952) strings, LLDP and CDP capability lists, bridge IDs, a one-line frame summary |
| Statistics | `ethd_stats_t`, one per tapped link (see below) |
| PCAP | A writer for classic pcap; a reader for classic pcap (both byte orders, microsecond or nanosecond) and pcapng |

## The API in brief

Every parser takes a buffer and its length, never reads past it, and returns `false` for a truncated
or malformed input (the output struct may then be partly filled). Integers in output structs are host
order. Strings copied from frames are cut to the field size, NUL-terminated, with non-printable bytes
shown as `.` and trailing NUL, CR, LF and space dropped.

```c
ethd_frame_t fr;
if (ethd_parse_frame(buf, len, &fr)) {
    ethd_ip_t ip;
    ethd_proto_t p = ethd_classify(&fr, &ip);       /* ip is filled for IP frames */
    if (p == ETHD_P_LLDP) {
        ethd_lldp_t l;
        if (ethd_parse_lldp(fr.payload, fr.payload_len, &l)) { /* l.sys_name, l.port_id, ... */ }
    }
}
char line[120];
ethd_summary(buf, len, line, sizeof line);          /* "TCP 10.0.0.5:51544 > 10.0.0.1:443 [S]" */

ethd_stats_t *st = ethd_stats_create();
ethd_stats_feed(st, 0 /* direction 0 or 1 */, buf, len, t_us);
ethd_stats_dir(st, 0, &d);                          /* frames, rates, protocol counts */
ethd_stats_talkers(st, talkers, 16);                /* most bytes first */
ethd_stats_events(st, last_seen, ev, 8, &last_seen);/* what happened since last time */
```

Each parser is handed the right bytes: the frame's `payload` for LLDP (0x88cc), ARP (0x0806) and
CDP (after SNAP 00-00-0C/0x2000) and for STP (after LLC 42 42 03, or after the PVST+ SNAP header; pass
`fr.snap` as `pvst`), the UDP payload for DHCP (`ip.l7`), and the ICMPv6 message for a router
advertisement (`ip.l4`).

### Statistics object

- **Rates** use the caller's clock. A second is `t_us / 1000000`; when a frame arrives in a later
  second the finished second becomes `fps`, `mbps` and `bcast_fps`, and the peaks are the largest
  finished seconds. If whole seconds pass with no frame, the rates read 0. The object has no clock of
  its own, so on an idle link the rates stay as they were until the next frame; `ethd_stats_tick(s,
  t_us)` (an addition to the header) closes the second without a frame. `mbps` counts frame bytes
  (no preamble, FCS or gap).
- **Directions** 0 and 1 are counted apart; talkers, VLANs, neighbors and the rest are per object.
- **Protocol counts** add up to `frames`; a runt or a frame whose headers are cut counts as Other.
- **Talkers**: by source MAC, both directions, sorted by bytes (a tie goes to the more recent).
- **VLANs**: the outer tag. VID 0 (a priority tag) counts as tagged but is not listed as a VLAN.
- **Neighbors**: keyed by kind, chassis (LLDP) or device (CDP) ID and port ID. The list is newest
  first by first sighting, so an entry does not move when it announces again. An LLDP TTL of 0 is not
  treated specially.
- **DHCP servers** are the senders of offers, acks and naks, keyed by the server identifier
  (option 54) or, when absent, the IPv4 source address.
- **Routers** are keyed by the IPv6 source address of the advertisement.
- **STP**: one root bridge is remembered per PVST+ VLAN (plain STP counts as one).
- **Events** (`ETHD_EV_*`) go in a ring of the last 64 with sequence numbers from 1. A duplicate IP
  is reported at most once per address per 60 s, a topology change and a broadcast storm at most once
  per 10 s.

## Limits

- Fixed tables: 256 talkers, 64 VLANs, 8 neighbors, 8 DHCP servers, 4 routers, 128 IPv4 addresses
  watched for duplicates, 16 STP roots, 64 events. When a table is full the least recently seen
  entry is replaced (a VLAN that returns after that raises a new-VLAN event again).
- `sizeof` the statistics object is about 38 KB on a 64-bit PC, one `malloc`. Nothing else allocates,
  and there is no global state.
- Two VLAN tags are decoded; a third stays as the ethertype.
- Not decoded: DHCP option overload (52), option 82 contents, DHCPv6, DNS and mDNS names, TCP
  stream state, MSTP's extra fields, LLDP organization subtypes other than those listed above
  (802.1 port and protocol VLAN, protocol identity, 802.3 link aggregation, LLDP-MED inventory and
  location), CDP TLVs other than those listed, neighbor discovery messages other than router
  advertisements (`ethd_summary` shows the target of a solicitation, nothing more).
- A packet that is cut short (a small snap length) is decoded as far as the headers reach; the IP
  parser returns false when the TCP, UDP or ICMP header itself is cut.
- The pcapng reader looks at the first 512 bytes of an interface's options (for `if_tsresol`),
  keeps up to 8 interfaces, and does not read the timestamp offset option. A Simple Packet Block has
  no timestamp: it reads as time 0. A section header in the middle of a file starts a new section.
  A record or block with a nonsense length, or a file that ends inside one, is `ETHD_PCAP_E_FORMAT`
  and the reader then keeps returning it. For `ETHD_PCAP_E_SIZE` the lengths and time of the skipped
  record are still returned in `*caplen`, `*origlen` and `*t_us`.
- Not thread safe; the caller locks.

## Testing

```sh
cmake -S tests/host -B /tmp/ethdec-host && cmake --build /tmp/ethdec-host -j
UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir /tmp/ethdec-host --output-on-failure
```

`tests/host/test_ethdec.c` assembles every test frame byte by byte from the standards (it does not
call the library to make them) and checks the decoders, the text, the statistics and the PCAP
reader and writer, with ASan and UBSan. Every parser is run on every prefix of a valid input on
exactly sized heap blocks, and on random bytes behind each ethertype.

Not yet checked against captures from real switches, phones or routers; the frames in the tests
follow the standards as the author reads them (see `CLEAN-ROOM.md`, "Choices and weak spots").
