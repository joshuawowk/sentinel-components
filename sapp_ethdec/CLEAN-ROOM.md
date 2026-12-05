# Clean-room record for sapp_ethdec

The decoders in `ethd_*.c` were written from the public standards and format documents named in the
header comment of `include/ethdec.h`, from the author's own knowledge of them, and from the task
brief. No document was fetched or read while writing; the facts below are from memory. The test
frames in `tests/host/test_ethdec.c` were assembled byte by byte from the same knowledge, not by
calling the library. Written 2026-12-04.

**No forbidden source was consulted.** No code, repository, code page, issue, wiki or man page of
Wireshark (dissectors or its protocol wiki), tcpdump or libpcap, scapy, lldpd, ladvd, open-lldp,
cdpr, or any other GPL or LGPL implementation was opened, read or searched for, and none was used to
check a detail. No web search was made at all.

## Sources used

Each entry says what was taken from the standard (as remembered, not copied from a page).

- **IEEE 802.3** (Ethernet frame). 6-byte destination and source, a 2-byte type or length (values
  below 1536 are a length), frames padded to 60 bytes before the FCS; the group (multicast) bit is the
  low bit of the first byte; broadcast is all ones. The 802.3 MAC/PHY configuration TLV (autonegotiation
  support and status bits, advertised capabilities, MAU type), the Power via MDI TLV (MDI power support
  bits, PSE pair, class; and from 802.3at the type/source/priority byte and the PD requested and PSE
  allocated powers in 0.1 W) and the maximum frame size TLV, all under OUI 00-12-0F.
- **IEEE 802.2** (LLC). DSAP, SSAP, a control field of one byte for unnumbered frames and two for
  information and supervisory frames; AA AA 03 followed by a 3-byte OUI and 2-byte PID is SNAP; the
  SNAP OUI 00-00-00 carries an ethertype in the PID.
- **IEEE 802.1Q / 802.1ad** (VLAN tags). TPID 0x8100 (also 0x88a8 and the older 0x9100 for service
  tags), then a 16-bit TCI: 3 bits priority (PCP), 1 bit DEI, 12 bits VID; VID 0 is a priority tag.
- **IEEE 802.1AB** (LLDP) and its 802.1 organizationally specific TLVs (OUI 00-80-C2: subtype 1 port
  VLAN ID, subtype 3 VLAN name with a 1-byte name length). TLV header: 7-bit type and 9-bit length;
  types 0 end, 1 chassis ID, 2 port ID, 3 TTL, 4 port description, 5 system name, 6 system
  description, 7 system capabilities (capabilities and enabled capabilities, 2 bytes each; bit 0
  other, 1 repeater, 2 bridge, 3 WLAN AP, 4 router, 5 telephone, 6 DOCSIS, 7 station only, 8 C-VLAN,
  9 S-VLAN, 10 TPMR), 8 management address (address string length, IANA family, address, interface
  numbering, OID), 127 organizationally specific (OUI, subtype). Chassis ID subtypes (4 MAC, 5 network
  address, 7 locally assigned) and port ID subtypes (3 MAC, 4 network address, 5 interface name, 7
  locally assigned) as given in the task brief and as remembered.
- **ANSI/TIA-1057** (LLDP-MED), OUI 00-12-BB. Subtype 2 network policy: application type (1 byte),
  then 24 bits: U, T, a reserved bit, 12-bit VLAN ID, 3-bit L2 priority, 6-bit DSCP. Subtype 4
  extended power via MDI: power type (2 bits), source (2 bits), priority (4 bits), then a 16-bit
  power value in 0.1 W.
- **IEEE 802.1D / 802.1w** (spanning tree). Protocol ID 0, version, BPDU type (0x00 configuration,
  0x80 topology change notification, 0x02 rapid), flags (bit 0 topology change), root ID, root path
  cost, bridge ID, port ID, message age, max age, hello time, forward delay (1/256 s). A
  configuration BPDU is 35 bytes, an RSTP BPDU 36 (a trailing version 1 length byte), a TCN 4. The
  bridge ID is a 2-byte priority and a MAC. Destination 01-80-C2-00-00-00, LLC 42 42 03.
- **Cisco CDP** (the published TLV list, as remembered). Header: version (1 or 2), TTL, 16-bit
  checksum (not checked). TLV: 16-bit type, 16-bit length including the 4-byte header. Types used:
  0x0001 device ID, 0x0002 addresses, 0x0003 port ID, 0x0004 capabilities (32 bits: 0x01 router,
  0x02 transparent bridge, 0x04 source-route bridge, 0x08 switch, 0x10 host, 0x20 IGMP, 0x40 repeater,
  0x80 phone), 0x0005 software version, 0x0006 platform, 0x0009 VTP management domain, 0x000a native
  VLAN, 0x000b duplex (1 is full), 0x000e appliance VLAN-ID (an appliance ID byte, then the VLAN),
  0x0010 power consumption (mW), 0x0014 system name, 0x0016 management addresses. An address entry:
  protocol type (1 is NLPID), protocol length, protocol (0xCC is IP), 2-byte address length, address.
  SNAP OUI 00-00-0C, PID 0x2000; destination 01-00-0C-CC-CC-CC.
- **Cisco PVST+** (as remembered). SNAP OUI 00-00-0C, PID 0x010b, destination 01-00-0C-CC-CC-CD; the
  BPDU is followed by a TLV with type 0, length 2 and the originating VLAN.
- **RFC 826** (ARP). Hardware type, protocol type, lengths, operation, sender and target addresses.
- **RFC 5227** (address conflict detection). A probe is an ARP request with sender address 0.0.0.0;
  an announcement has sender and target equal.
- **RFC 791** (IPv4). Version and IHL, total length, flags and fragment offset (13 bits, units of 8
  bytes), TTL, protocol, addresses; options up to the IHL.
- **RFC 8200** (IPv6). The 40-byte header, next-header chains with hop-by-hop (0), routing (43),
  fragment (44), authentication (51) and destination options (60) headers, their length rules, the
  fragment offset field.
- **RFC 768, RFC 9293** (UDP, TCP headers); the TCP flag bits; IANA port numbers for the service
  buckets in `ethd_classify` (53, 67/68, 80, 123, 137/138, 139, 161/162, 22, 23, 443, 445, 514, 546/547,
  1900, 3389, 5353, 5355, 8080).
- **RFC 2131, RFC 2132** (DHCP). The BOOTP header (236 bytes), magic cookie 99.130.83.99, options
  as code and length, pad (0) and end (255); message types 1 to 8; options 1, 3, 6, 12, 15, 50, 51,
  53, 54, 60, 82.
- **RFC 4861** (neighbor discovery), **RFC 8106** (RDNSS). Router advertisement layout, options with
  lengths in 8-byte units; source link-layer address (1), prefix information (3), MTU (5), RDNSS
  (25); ICMPv6 types 133 to 137.
- **RFC 5952** (IPv6 text). Lower case, no leading zeros, the longest run of two or more zero groups
  becomes `::`, a tie goes to the first run, one zero group is not compressed.
- **RFC 2236 / 3376** (IGMP), only the type bytes used in `ethd_summary` names.
- **IEEE 802.3ad / 802.1AX** (LACP): slow protocols ethertype 0x8809, subtype 1 is LACP.
  **IEEE 802.1X** (EAPOL): ethertype 0x888e, packet types 0 to 3.
- **The libpcap file format** (classic): magic 0xa1b2c3d4 (microseconds) or 0xa1b23c4d
  (nanoseconds) in the writer's byte order, version 2.4, thiszone, sigfigs, snaplen, link type (1 is
  Ethernet), then records of seconds, fraction, captured length, original length.
- **The pcapng file format**: blocks of type, total length, body padded to 4 bytes, total length again.
  Section header (0x0a0d0d0a) with the byte-order magic 0x1a2b3c4d; interface description (1) with
  link type, snaplen and options (`if_tsresol`, option 9: bit 7 clear is a power of ten, bit 7 set a
  power of two, default 10^-6); enhanced packet block (6) with interface ID, a 64-bit timestamp in
  two halves, captured and original length; simple packet block (3); other types skipped.

## Choices and weak spots

These are the places a check against real devices should look at first.

- **CDP type numbers and layouts** are from memory (the author is least sure of 0x000e appliance
  VLAN-ID, 0x0010 power consumption and 0x0016 management addresses, and that the capability bits
  are as listed). The decoder accepts CDP version 1 and 2 and requires a Device ID.
- **802.3 Power via MDI** is read as: byte 0 bit 0 is the port class (1 PSE), byte 2 the class as
  sent, bytes 4-5 PD requested power and bytes 6-7 PSE allocated power (0.1 W). The 802.3bt part
  (type 3 and 4 fields that follow) is skipped, not decoded, and the requested and allocated values
  stay those of the first part. Whether real type 3/4 devices put their totals there is unchecked.
- **LLDP-MED extended power**: priority is the low 4 bits of the first byte; the type and source bits
  are not reported.
- **LLDP chassis and port network addresses** use the IANA family byte (1 IPv4, 2 IPv6); a MAC-family
  (6) address is also shown as text in management addresses. Other families fall back to the raw
  string, which shows as dots.
- **The End of LLDPDU TLV is optional.** A frame cut at a TLV boundary after the three mandatory TLVs
  still decodes. Bytes after End (Ethernet padding) are ignored. A TLV header cut in half is an error.
- **ARP** is accepted only for Ethernet/IPv4 with operation 1 or 2.
- **LLC control**: when the low two bits of the first control byte are not `11` (not an unnumbered
  frame) the control field is taken as two bytes.
- **SNAP with OUI 00-00-00** is treated as the PID being an ethertype (so ARP or IP inside SNAP
  classifies like the plain frame).
- **STP**: BPDU types other than 0x00, 0x02 and 0x80 are rejected. An MSTP BPDU (version 3) is read
  as an RSTP one and its extra fields are not decoded. `ethd_bridge_id_str` prints the 16-bit
  priority as sent, so a PVST+ bridge with a VLAN in the system ID extension shows 32769 for VLAN 1
  at the default priority.
- **IPv6 next headers**: ESP, mobility and unknown headers end the walk and are reported as the
  protocol. At most 8 extension headers are followed.
- **IPv4 total length** shorter than the header is rejected; longer than the data (a cut capture) is
  taken as what is there.
- **Classification priority**: the destination port is checked before the source port; ICMPv6
  types 133 to 137 are NDP, the rest ICMPv6 (MLD included); LACP needs subtype 1.
- **The `mbps`** figure counts the bytes of the frames as given to `ethd_stats_feed`.
- **After a gap** of seconds without frames the rates read 0 (the last full second was empty); this
  is a reading of "over the last full second", not something the header spells out.
- **Duplicate IP**: the ARP sender protocol address is checked against the sender MAC; probes (sender
  0.0.0.0) are not. Two MACs within 60 s (inclusive) report it; the next report for that address is
  at least 60 s later.
- **`ethd_stats_tick`** is not in the original header; it was added so rates fall to 0 on an idle link.
- **The statistics object** stores the text of its events as printed; the wording is this
  component's own.
