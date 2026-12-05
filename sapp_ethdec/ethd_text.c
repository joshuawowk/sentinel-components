/* Text: string helpers, address formatting and the one-line frame summary. */
#include <stdio.h>

#include "ethd_priv.h"

/* ------------------------------------------------------------------ helpers */

void ethd_copy_str(char *dst, size_t n, const uint8_t *src, size_t len)
{
    if (!dst || n == 0) {
        return;
    }
    if (!src) {
        len = 0;
    }
    if (len > n - 1) {
        len = n - 1;
    }
    while (len > 0 && (src[len - 1] == 0 || src[len - 1] == '\r' || src[len - 1] == '\n' ||
                       src[len - 1] == ' ')) {
        len--;
    }
    for (size_t i = 0; i < len; i++) {
        dst[i] = (src[i] >= 0x20 && src[i] < 0x7f) ? (char)src[i] : '.';
    }
    dst[len] = '\0';
}

void ethd_sb_init(ethd_sb_t *sb, char *buf, size_t n)
{
    sb->buf = buf;
    sb->n = n;
    sb->len = 0;
    if (buf && n > 0) {
        buf[0] = '\0';
    }
}

void ethd_sb_str(ethd_sb_t *sb, const char *s)
{
    if (!sb->buf || sb->n == 0) {
        return;
    }
    while (*s && sb->len + 1 < sb->n) {
        sb->buf[sb->len++] = *s++;
    }
    sb->buf[sb->len] = '\0';
}

void ethd_sb_printf(ethd_sb_t *sb, const char *fmt, ...)
{
    if (!sb->buf || sb->n == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(sb->buf + sb->len, sb->n - sb->len, fmt, ap);
    va_end(ap);
    if (r < 0) {
        sb->buf[sb->len] = '\0';
        return;
    }
    size_t room = sb->n - sb->len - 1;
    sb->len += (size_t)r < room ? (size_t)r : room;
}

void ethd_sb_item(ethd_sb_t *sb, const char *s)
{
    if (sb->len > 0) {
        ethd_sb_str(sb, ", ");
    }
    ethd_sb_str(sb, s);
}

/* ------------------------------------------------------------------ addresses */

static const char HEX[] = "0123456789abcdef";

void ethd_mac_str(const uint8_t mac[6], char out[18])
{
    char *p = out;
    for (int i = 0; i < 6; i++) {
        if (i) {
            *p++ = ':';
        }
        *p++ = HEX[mac[i] >> 4];
        *p++ = HEX[mac[i] & 15];
    }
    *p = '\0';
}

void ethd_ip4_str(const uint8_t ip[4], char out[16])
{
    char *p = out;
    for (int i = 0; i < 4; i++) {
        if (i) {
            *p++ = '.';
        }
        unsigned v = ip[i];
        if (v >= 100) {
            *p++ = (char)('0' + v / 100);
        }
        if (v >= 10) {
            *p++ = (char)('0' + (v / 10) % 10);
        }
        *p++ = (char)('0' + v % 10);
    }
    *p = '\0';
}

void ethd_ip6_str(const uint8_t ip[16], char out[40])
{
    uint16_t g[8];
    for (int i = 0; i < 8; i++) {
        g[i] = ethd_rd16(ip + 2 * i);
    }
    /* The longest run of zero groups; a tie goes to the first; a single group is not compressed. */
    int best = -1, best_len = 0, cur = 0, cur_len = 0;
    for (int i = 0; i < 8; i++) {
        if (g[i] == 0) {
            if (cur_len == 0) {
                cur = i;
            }
            cur_len++;
            if (cur_len > best_len) {
                best_len = cur_len;
                best = cur;
            }
        } else {
            cur_len = 0;
        }
    }
    if (best_len < 2) {
        best = -1;
    }
    char *p = out;
    bool sep = false;
    for (int i = 0; i < 8;) {
        if (i == best) {
            *p++ = ':';
            *p++ = ':';
            i += best_len;
            sep = false;
            continue;
        }
        if (sep) {
            *p++ = ':';
        }
        bool started = false;
        for (int sh = 12; sh >= 0; sh -= 4) {
            unsigned d = (g[i] >> sh) & 15u;
            if (d || started || sh == 0) {
                *p++ = HEX[d];
                started = true;
            }
        }
        sep = true;
        i++;
    }
    *p = '\0';
}

/* ------------------------------------------------------------------ summary */

static void sb_ip(ethd_sb_t *sb, const uint8_t *ip, int ver)
{
    char t[40];
    if (ver == 6) {
        ethd_ip6_str(ip, t);
    } else {
        ethd_ip4_str(ip, t);
    }
    ethd_sb_str(sb, t);
}

static void sb_endpoint(ethd_sb_t *sb, const uint8_t *ip, int ver, uint16_t port)
{
    if (ver == 6) {
        ethd_sb_str(sb, "[");
        sb_ip(sb, ip, ver);
        ethd_sb_printf(sb, "]:%u", (unsigned)port);
    } else {
        sb_ip(sb, ip, ver);
        ethd_sb_printf(sb, ":%u", (unsigned)port);
    }
}

static void sb_pair(ethd_sb_t *sb, const ethd_ip_t *ip)
{
    sb_ip(sb, ip->src, ip->ver);
    ethd_sb_str(sb, " > ");
    sb_ip(sb, ip->dst, ip->ver);
}

static void sb_mac(ethd_sb_t *sb, const uint8_t *mac)
{
    char t[18];
    ethd_mac_str(mac, t);
    ethd_sb_str(sb, t);
}

static void sum_tcp_flags(ethd_sb_t *sb, uint8_t f)
{
    static const char letters[] = {'F', 'S', 'R', 'P', 'A', 'U', 'E', 'C'};
    ethd_sb_str(sb, " [");
    if (f == 0) {
        ethd_sb_str(sb, "none");
    }
    for (int i = 0; i < 8; i++) {
        if (f & (1u << i)) {
            char c[2] = {letters[i], '\0'};
            ethd_sb_str(sb, c);
        }
    }
    ethd_sb_str(sb, "]");
}

static void sum_arp(ethd_sb_t *sb, const ethd_frame_t *fr)
{
    ethd_arp_t a;
    if (!ethd_parse_arp(fr->payload, fr->payload_len, &a)) {
        ethd_sb_str(sb, "ARP (malformed)");
        return;
    }
    char s[16], t[16];
    ethd_ip4_str(a.spa, s);
    ethd_ip4_str(a.tpa, t);
    if (a.probe) {
        ethd_sb_printf(sb, "ARP probe for %s", t);
    } else if (a.gratuitous) {
        ethd_sb_printf(sb, "ARP gratuitous %s is at ", s);
        sb_mac(sb, a.sha);
    } else if (a.op == 1) {
        ethd_sb_printf(sb, "ARP who has %s? tell %s", t, s);
    } else {
        ethd_sb_printf(sb, "ARP %s is at ", s);
        sb_mac(sb, a.sha);
    }
}

static void sum_dhcp(ethd_sb_t *sb, const ethd_ip_t *ip)
{
    ethd_dhcp_t d;
    if (!ip->l7 || !ethd_parse_dhcp(ip->l7, ip->l7_len, &d)) {
        ethd_sb_str(sb, "DHCP (malformed)");
        return;
    }
    char a[16];
    const char *tn = ethd_dhcp_type_name(d.msg_type);
    ethd_sb_printf(sb, "DHCP %s", tn);
    if (d.op == 2) {
        if (d.msg_type == ETHD_DHCP_OFFER || d.msg_type == ETHD_DHCP_ACK) {
            ethd_ip4_str(d.yiaddr, a);
            ethd_sb_printf(sb, " %s", a);
        }
        ethd_sb_str(sb, " from ");
        if (d.has_server_id) {
            ethd_ip4_str(d.server_id, a);
        } else {
            ethd_ip4_str(ip->src, a);
        }
        ethd_sb_str(sb, a);
    } else {
        if (d.msg_type == ETHD_DHCP_REQUEST && d.has_requested) {
            ethd_ip4_str(d.requested_ip, a);
            ethd_sb_printf(sb, " %s", a);
        }
        ethd_sb_str(sb, " from ");
        sb_mac(sb, d.chaddr);
        if (d.hostname[0]) {
            ethd_sb_printf(sb, " (%s)", d.hostname);
        }
    }
}

static const char *icmp4_name(uint8_t t)
{
    switch (t) {
    case 0:  return "echo reply";
    case 3:  return "destination unreachable";
    case 5:  return "redirect";
    case 8:  return "echo request";
    case 11: return "time exceeded";
    default: return NULL;
    }
}

static const char *icmp6_name(uint8_t t)
{
    switch (t) {
    case 1:   return "destination unreachable";
    case 2:   return "packet too big";
    case 3:   return "time exceeded";
    case 128: return "echo request";
    case 129: return "echo reply";
    case 130: return "MLD query";
    case 131: return "MLD report";
    case 132: return "MLD done";
    case 143: return "MLDv2 report";
    default:  return NULL;
    }
}

static void sum_ndp(ethd_sb_t *sb, const ethd_ip_t *ip)
{
    char t[40];
    switch (ip->icmp_type) {
    case 133:
        ethd_sb_str(sb, "NDP router solicitation ");
        sb_pair(sb, ip);
        break;
    case 134: {
        ethd_ra_t ra;
        ethd_sb_str(sb, "NDP router advertisement ");
        sb_ip(sb, ip->src, 6);
        if (ethd_parse_ra(ip->l4, ip->l4_len, &ra)) {
            if (ra.has_prefix) {
                ethd_ip6_str(ra.prefix, t);
                ethd_sb_printf(sb, " prefix %s/%u", t, (unsigned)ra.prefix_len);
            }
            ethd_sb_printf(sb, " lifetime %us", (unsigned)ra.router_lifetime_s);
        }
        break;
    }
    case 135:
        if (ip->l4_len >= 24) {
            ethd_ip6_str(ip->l4 + 8, t);
            ethd_sb_printf(sb, "NDP who has %s? tell ", t);
            sb_ip(sb, ip->src, 6);
        } else {
            ethd_sb_str(sb, "NDP neighbor solicitation ");
            sb_pair(sb, ip);
        }
        break;
    case 136:
        ethd_sb_str(sb, "NDP neighbor advertisement ");
        if (ip->l4_len >= 24) {
            ethd_ip6_str(ip->l4 + 8, t);
            ethd_sb_printf(sb, "%s from ", t);
            sb_ip(sb, ip->src, 6);
        } else {
            sb_pair(sb, ip);
        }
        break;
    default:
        ethd_sb_str(sb, "NDP redirect ");
        sb_pair(sb, ip);
        break;
    }
}

static const char *igmp_name(uint8_t t)
{
    switch (t) {
    case 0x11: return "membership query";
    case 0x12: return "v1 membership report";
    case 0x16: return "v2 membership report";
    case 0x17: return "leave group";
    case 0x22: return "v3 membership report";
    default:   return NULL;
    }
}

static const char *eapol_name(uint8_t t)
{
    switch (t) {
    case 0:  return "EAP packet";
    case 1:  return "start";
    case 2:  return "logoff";
    case 3:  return "key";
    default: return NULL;
    }
}

static void sum_ip(ethd_sb_t *sb, ethd_proto_t proto, const ethd_ip_t *ip)
{
    bool v6 = ip->ver == 6;
    if (ip->fragment) {
        ethd_sb_printf(sb, "%s fragment proto %u ", v6 ? "IPv6" : "IPv4", (unsigned)ip->proto);
        sb_pair(sb, ip);
        return;
    }
    switch (proto) {
    case ETHD_P_DHCP:
        sum_dhcp(sb, ip);
        return;
    case ETHD_P_ICMP:
    case ETHD_P_ICMPV6: {
        const char *nm = proto == ETHD_P_ICMP ? icmp4_name(ip->icmp_type) : icmp6_name(ip->icmp_type);
        ethd_sb_str(sb, proto == ETHD_P_ICMP ? "ICMP " : "ICMPv6 ");
        if (nm) {
            ethd_sb_printf(sb, "%s ", nm);
        } else {
            ethd_sb_printf(sb, "type %u code %u ", (unsigned)ip->icmp_type, (unsigned)ip->icmp_code);
        }
        sb_pair(sb, ip);
        return;
    }
    case ETHD_P_NDP:
        sum_ndp(sb, ip);
        return;
    case ETHD_P_IGMP: {
        const char *nm = ip->l4_len >= 1 ? igmp_name(ip->l4[0]) : NULL;
        ethd_sb_printf(sb, "IGMP %s%s", nm ? nm : "", nm ? " " : "");
        sb_pair(sb, ip);
        return;
    }
    default:
        break;
    }
    if (ip->proto == 6) {
        ethd_sb_str(sb, "TCP ");
        sb_endpoint(sb, ip->src, ip->ver, ip->sport);
        ethd_sb_str(sb, " > ");
        sb_endpoint(sb, ip->dst, ip->ver, ip->dport);
        sum_tcp_flags(sb, ip->tcp_flags);
    } else if (ip->proto == 17) {
        ethd_sb_printf(sb, "%s ", proto == ETHD_P_UDP ? "UDP" : ethd_proto_name(proto));
        sb_endpoint(sb, ip->src, ip->ver, ip->sport);
        ethd_sb_str(sb, " > ");
        sb_endpoint(sb, ip->dst, ip->ver, ip->dport);
    } else {
        ethd_sb_printf(sb, "%s proto %u ", v6 ? "IPv6" : "IPv4", (unsigned)ip->proto);
        sb_pair(sb, ip);
    }
}

void ethd_summary(const uint8_t *frame, size_t len, char *out, size_t n)
{
    if (!out || n == 0) {
        return;
    }
    ethd_sb_t sb;
    ethd_sb_init(&sb, out, n);
    ethd_frame_t fr;
    if (!frame || len < 14) {
        ethd_sb_printf(&sb, "Runt frame, %lu bytes", (unsigned long)len);
        return;
    }
    if (!ethd_parse_frame(frame, len, &fr)) {
        ethd_sb_printf(&sb, "Malformed frame, %lu bytes", (unsigned long)len);
        return;
    }
    ethd_ip_t ip;
    ethd_proto_t proto = ethd_classify(&fr, &ip);
    switch (proto) {
    case ETHD_P_ARP:
        sum_arp(&sb, &fr);
        break;
    case ETHD_P_LLDP: {
        ethd_lldp_t l;
        if (!ethd_parse_lldp(fr.payload, fr.payload_len, &l)) {
            ethd_sb_str(&sb, "LLDP (malformed)");
            break;
        }
        ethd_sb_printf(&sb, "LLDP %s port %s", l.sys_name[0] ? l.sys_name : l.chassis_id, l.port_id);
        if (l.has_pvid) {
            ethd_sb_printf(&sb, " VLAN %u", (unsigned)l.pvid);
        }
        break;
    }
    case ETHD_P_CDP: {
        ethd_cdp_t c;
        if (!ethd_parse_cdp(fr.payload, fr.payload_len, &c)) {
            ethd_sb_str(&sb, "CDP (malformed)");
            break;
        }
        ethd_sb_printf(&sb, "CDP %s port %s", c.device_id, c.port_id);
        if (c.has_native_vlan) {
            ethd_sb_printf(&sb, " VLAN %u", (unsigned)c.native_vlan);
        }
        break;
    }
    case ETHD_P_STP: {
        ethd_stp_t s;
        if (!ethd_parse_stp(fr.payload, fr.payload_len, fr.snap, &s)) {
            ethd_sb_str(&sb, "STP (malformed)");
            break;
        }
        ethd_sb_str(&sb, s.pvst ? "PVST+" : (s.version >= 2 ? "RSTP" : "STP"));
        if (s.pvst_vlan) {
            ethd_sb_printf(&sb, " VLAN %u", (unsigned)s.pvst_vlan);
        }
        if (s.bpdu_type == 0x80) {
            ethd_sb_str(&sb, " topology change notice");
        } else {
            char b[40];
            ethd_bridge_id_str(s.root_id, b, sizeof b);
            ethd_sb_printf(&sb, " root %s cost %lu", b, (unsigned long)s.root_cost);
            if (s.tc) {
                ethd_sb_str(&sb, " [TC]");
            }
        }
        break;
    }
    case ETHD_P_LACP:
        ethd_sb_str(&sb, "LACP ");
        sb_mac(&sb, fr.src);
        break;
    case ETHD_P_EAPOL: {
        const char *nm = fr.payload_len >= 2 ? eapol_name(fr.payload[1]) : NULL;
        ethd_sb_printf(&sb, "EAPOL%s%s", nm ? " " : "", nm ? nm : "");
        break;
    }
    case ETHD_P_OTHER:
        if (fr.llc && !fr.snap) {
            ethd_sb_printf(&sb, "LLC DSAP 0x%02x SSAP 0x%02x", (unsigned)fr.dsap, (unsigned)fr.ssap);
        } else if (fr.snap) {
            ethd_sb_printf(&sb, "SNAP %06lx/%04x", (unsigned long)fr.snap_oui, (unsigned)fr.snap_pid);
        } else {
            ethd_sb_printf(&sb, "Ethertype 0x%04x", (unsigned)fr.ethertype);
        }
        ethd_sb_str(&sb, " ");
        sb_mac(&sb, fr.src);
        ethd_sb_str(&sb, " > ");
        sb_mac(&sb, fr.dst);
        break;
    case ETHD_P_IPV4_OTHER:
    case ETHD_P_IPV6_OTHER:
        if (ip.ver == 0) {
            ethd_sb_str(&sb, proto == ETHD_P_IPV4_OTHER ? "IPv4 (malformed)" : "IPv6 (malformed)");
        } else {
            sum_ip(&sb, proto, &ip);
        }
        break;
    default:
        if (ip.ver == 0) {
            ethd_sb_printf(&sb, "%s (malformed)", ethd_proto_name(proto));
        } else {
            sum_ip(&sb, proto, &ip);
        }
        break;
    }
}
