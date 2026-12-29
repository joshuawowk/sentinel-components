/* Ethernet framing, VLAN tags, LLC/SNAP, IP headers and the protocol buckets. */
#include "ethd_priv.h"

#define ET_VLAN   0x8100u
#define ET_QINQ   0x88a8u
#define ET_QINQ2  0x9100u

static bool is_vlan_tpid(uint16_t et)
{
    return et == ET_VLAN || et == ET_QINQ || et == ET_QINQ2;
}

bool ethd_parse_frame(const uint8_t *f, size_t len, ethd_frame_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    out->frame_len = len;
    if (!f || len < 14) {
        return false;
    }
    out->dst = f;
    out->src = f + 6;
    size_t off = 14;
    uint16_t et = ethd_rd16(f + 12);
    while (is_vlan_tpid(et) && out->n_vlans < ETHD_MAX_VLANS) {
        if (off + 4 > len) {
            return false;
        }
        uint16_t tci = ethd_rd16(f + off);
        out->vlan_id[out->n_vlans] = tci & 0x0fffu;
        out->vlan_pcp[out->n_vlans] = (uint8_t)(tci >> 13);
        out->n_vlans++;
        et = ethd_rd16(f + off + 2);
        off += 4;
    }
    if (et >= 0x0600u) {
        out->ethertype = et;
        out->payload = f + off;
        out->payload_len = len - off;
        return true;
    }

    /* 802.3 length field: LLC follows, the length trims the padding. */
    size_t avail = len - off;
    size_t dl = et < avail ? et : avail;
    if (dl < 3) {
        return false;
    }
    const uint8_t *d = f + off;
    out->llc = true;
    out->dsap = d[0];
    out->ssap = d[1];
    out->llc_ctrl = d[2];
    size_t hdr = 3;
    if ((d[2] & 3u) != 3u) {    /* I and S formats have a two-byte control field */
        if (dl < 4) {
            return false;
        }
        hdr = 4;
    }
    if (d[0] == 0xaa && d[1] == 0xaa && d[2] == 0x03) {
        if (dl < hdr + 5) {
            return false;
        }
        out->snap = true;
        out->snap_oui = ((uint32_t)d[3] << 16) | ((uint32_t)d[4] << 8) | d[5];
        out->snap_pid = ethd_rd16(d + 6);
        hdr += 5;
    }
    out->payload = d + hdr;
    out->payload_len = dl - hdr;
    return true;
}

uint16_t ethd_eff_ethertype(const ethd_frame_t *fr)
{
    if (fr->ethertype) {
        return fr->ethertype;
    }
    if (fr->snap && fr->snap_oui == 0) {
        return fr->snap_pid;
    }
    return 0;
}

bool ethd_is_broadcast(const uint8_t mac[6])
{
    for (int i = 0; i < 6; i++) {
        if (mac[i] != 0xff) {
            return false;
        }
    }
    return true;
}

bool ethd_is_multicast(const uint8_t mac[6])
{
    return (mac[0] & 1u) != 0;
}

/* ------------------------------------------------------------------ IP */

static bool l4_parse(ethd_ip_t *o, const uint8_t *b, size_t n)
{
    o->l4 = b;
    o->l4_len = n;
    switch (o->proto) {
    case 6: {
        if (n < 20) {
            return false;
        }
        size_t doff = (size_t)(b[12] >> 4) * 4;
        if (doff < 20 || doff > n) {
            return false;
        }
        o->sport = ethd_rd16(b);
        o->dport = ethd_rd16(b + 2);
        o->tcp_flags = b[13];
        o->l7 = b + doff;
        o->l7_len = n - doff;
        return true;
    }
    case 17: {
        if (n < 8) {
            return false;
        }
        o->sport = ethd_rd16(b);
        o->dport = ethd_rd16(b + 2);
        size_t ulen = ethd_rd16(b + 4);
        o->l7 = b + 8;
        o->l7_len = (ulen >= 8 && ulen - 8 < n - 8) ? ulen - 8 : n - 8;
        return true;
    }
    case 1:
    case 58:
        if ((o->proto == 1) != (o->ver == 4)) {
            return true;    /* ICMP in IPv6 or ICMPv6 in IPv4: not an ICMP header we know */
        }
        if (n < 4) {
            return false;
        }
        o->icmp_type = b[0];
        o->icmp_code = b[1];
        return true;
    default:
        return true;
    }
}

static bool parse_ip4(const uint8_t *p, size_t n, ethd_ip_t *o)
{
    if (n < 20 || (p[0] >> 4) != 4) {
        return false;
    }
    size_t ihl = (size_t)(p[0] & 15u) * 4;
    size_t tot = ethd_rd16(p + 2);
    if (ihl < 20 || ihl > n || tot < ihl) {
        return false;
    }
    if (tot < n) {
        n = tot;    /* Ethernet padding after the datagram */
    }
    o->ver = 4;
    o->ttl = p[8];
    o->proto = p[9];
    memcpy(o->src, p + 12, 4);
    memcpy(o->dst, p + 16, 4);
    if ((ethd_rd16(p + 6) & 0x1fffu) != 0) {
        o->fragment = true;
        return true;
    }
    return l4_parse(o, p + ihl, n - ihl);
}

static bool parse_ip6(const uint8_t *p, size_t n, ethd_ip_t *o)
{
    if (n < 40 || (p[0] >> 4) != 6) {
        return false;
    }
    size_t plen = ethd_rd16(p + 4);
    size_t end = 40 + plen;
    if (plen == 0 || end > n) {
        end = n;    /* jumbo payload or a truncated capture */
    }
    o->ver = 6;
    o->ttl = p[7];
    memcpy(o->src, p + 8, 16);
    memcpy(o->dst, p + 24, 16);
    uint8_t nh = p[6];
    size_t off = 40;
    for (int i = 0; i < 8; i++) {
        size_t el;
        if (nh == 0 || nh == 43 || nh == 60) {
            if (off + 2 > end) {
                return false;
            }
            el = ((size_t)p[off + 1] + 1) * 8;
        } else if (nh == 51) {
            if (off + 2 > end) {
                return false;
            }
            el = ((size_t)p[off + 1] + 2) * 4;
        } else if (nh == 44) {
            if (off + 8 > end) {
                return false;
            }
            el = 8;
            if ((ethd_rd16(p + off + 2) & 0xfff8u) != 0) {
                o->proto = p[off];
                o->fragment = true;
                return true;
            }
        } else {
            break;
        }
        if (off + el > end) {
            return false;
        }
        nh = p[off];
        off += el;
    }
    o->proto = nh;
    return l4_parse(o, p + off, end - off);
}

bool ethd_parse_ip(const ethd_frame_t *fr, ethd_ip_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!fr || !fr->payload) {
        return false;
    }
    uint16_t et = ethd_eff_ethertype(fr);
    if (et == 0x0800) {
        return parse_ip4(fr->payload, fr->payload_len, out);
    }
    if (et == 0x86dd) {
        return parse_ip6(fr->payload, fr->payload_len, out);
    }
    return false;
}

/* ------------------------------------------------------------------ classify */

static const char *const proto_names[ETHD_P_COUNT] = {
    [ETHD_P_OTHER] = "Other",       [ETHD_P_ARP] = "ARP",         [ETHD_P_IPV4_OTHER] = "IPv4",
    [ETHD_P_IPV6_OTHER] = "IPv6",   [ETHD_P_ICMP] = "ICMP",       [ETHD_P_ICMPV6] = "ICMPv6",
    [ETHD_P_NDP] = "NDP",           [ETHD_P_IGMP] = "IGMP",       [ETHD_P_TCP] = "TCP",
    [ETHD_P_UDP] = "UDP",           [ETHD_P_DHCP] = "DHCP",       [ETHD_P_DHCPV6] = "DHCPv6",
    [ETHD_P_DNS] = "DNS",           [ETHD_P_MDNS] = "mDNS",       [ETHD_P_LLMNR] = "LLMNR",
    [ETHD_P_NBNS] = "NBNS",         [ETHD_P_SSDP] = "SSDP",       [ETHD_P_NTP] = "NTP",
    [ETHD_P_SNMP] = "SNMP",         [ETHD_P_SYSLOG] = "Syslog",   [ETHD_P_HTTP] = "HTTP",
    [ETHD_P_HTTPS] = "HTTPS",       [ETHD_P_SSH] = "SSH",         [ETHD_P_TELNET] = "Telnet",
    [ETHD_P_SMB] = "SMB",           [ETHD_P_RDP] = "RDP",         [ETHD_P_LLDP] = "LLDP",
    [ETHD_P_CDP] = "CDP",           [ETHD_P_STP] = "STP",         [ETHD_P_LACP] = "LACP",
    [ETHD_P_EAPOL] = "EAPOL",       [ETHD_P_VLAN_ONLY] = "VLAN",
};

const char *ethd_proto_name(ethd_proto_t p)
{
    if ((unsigned)p >= (unsigned)ETHD_P_COUNT || !proto_names[p]) {
        return "Other";
    }
    return proto_names[p];
}

static ethd_proto_t udp_service(uint16_t p)
{
    switch (p) {
    case 67: case 68:   return ETHD_P_DHCP;
    case 546: case 547: return ETHD_P_DHCPV6;
    case 53:            return ETHD_P_DNS;
    case 5353:          return ETHD_P_MDNS;
    case 5355:          return ETHD_P_LLMNR;
    case 137: case 138: return ETHD_P_NBNS;
    case 1900:          return ETHD_P_SSDP;
    case 123:           return ETHD_P_NTP;
    case 161: case 162: return ETHD_P_SNMP;
    case 514:           return ETHD_P_SYSLOG;
    case 443:           return ETHD_P_HTTPS;
    default:            return ETHD_P_OTHER;
    }
}

static ethd_proto_t tcp_service(uint16_t p)
{
    switch (p) {
    case 53:            return ETHD_P_DNS;
    case 80: case 8080: return ETHD_P_HTTP;
    case 443:           return ETHD_P_HTTPS;
    case 22:            return ETHD_P_SSH;
    case 23:            return ETHD_P_TELNET;
    case 445: case 139: return ETHD_P_SMB;
    case 3389:          return ETHD_P_RDP;
    default:            return ETHD_P_OTHER;
    }
}

ethd_proto_t ethd_classify(const ethd_frame_t *fr, ethd_ip_t *ip)
{
    ethd_ip_t local;
    ethd_ip_t *o = ip ? ip : &local;
    memset(o, 0, sizeof *o);
    if (!fr) {
        return ETHD_P_OTHER;
    }
    uint16_t et = fr->ethertype;
    if (fr->llc) {
        if (fr->snap) {
            if (fr->snap_oui == 0x00000c && fr->snap_pid == 0x2000) {
                return ETHD_P_CDP;
            }
            if (fr->snap_oui == 0x00000c && fr->snap_pid == 0x010b) {
                return ETHD_P_STP;
            }
            if (fr->snap_oui != 0) {
                return ETHD_P_OTHER;
            }
            et = fr->snap_pid;
        } else {
            return (fr->dsap == 0x42 && fr->ssap == 0x42) ? ETHD_P_STP : ETHD_P_OTHER;
        }
    }
    switch (et) {
    case 0x0806: return ETHD_P_ARP;
    case 0x88cc: return ETHD_P_LLDP;
    case 0x888e: return ETHD_P_EAPOL;
    case 0x8809:
        return (fr->payload_len >= 1 && fr->payload[0] == 1) ? ETHD_P_LACP : ETHD_P_OTHER;
    case 0x0800:
    case 0x86dd:
        break;
    default:
        return ETHD_P_OTHER;
    }
    bool v4 = et == 0x0800;
    if (!ethd_parse_ip(fr, o)) {
        memset(o, 0, sizeof *o);
        return v4 ? ETHD_P_IPV4_OTHER : ETHD_P_IPV6_OTHER;
    }
    switch (o->proto) {
    case 1:
        return v4 ? ETHD_P_ICMP : ETHD_P_IPV6_OTHER;
    case 58:
        if (v4) {
            return ETHD_P_IPV4_OTHER;
        }
        return (o->icmp_type >= 133 && o->icmp_type <= 137) ? ETHD_P_NDP : ETHD_P_ICMPV6;
    case 2:
        return v4 ? ETHD_P_IGMP : ETHD_P_IPV6_OTHER;
    case 6: {
        ethd_proto_t p = tcp_service(o->dport);
        if (p == ETHD_P_OTHER) {
            p = tcp_service(o->sport);
        }
        return p == ETHD_P_OTHER ? ETHD_P_TCP : p;
    }
    case 17: {
        ethd_proto_t p = udp_service(o->dport);
        if (p == ETHD_P_OTHER) {
            p = udp_service(o->sport);
        }
        return p == ETHD_P_OTHER ? ETHD_P_UDP : p;
    }
    default:
        return v4 ? ETHD_P_IPV4_OTHER : ETHD_P_IPV6_OTHER;
    }
}
