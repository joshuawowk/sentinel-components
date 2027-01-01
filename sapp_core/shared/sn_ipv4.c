/* A fixed IPv4 address: text, checks and the watch over a wrong one (sn_ipv4.h). */
#include <stdio.h>
#include <string.h>
#include "sn_ipv4.h"

/* One address at *p, which then stands behind it. */
static bool take(const char **p, uint32_t *out)
{
    uint32_t a = 0;
    const char *s = *p;
    for (int i = 0; i < 4; i++) {
        unsigned v = 0, n = 0;
        while (*s >= '0' && *s <= '9' && n < 4) {
            v = v * 10 + (unsigned)(*s++ - '0');
            n++;
        }
        if (!n || n > 3 || v > 255 || (i < 3 && *s++ != '.')) {
            return false;
        }
        a = a << 8 | v;
    }
    *p = s;
    *out = a;
    return true;
}

bool sn_ip4_addr(const char *text, uint32_t *out)
{
    return text && take(&text, out) && !*text;
}

uint8_t sn_ip4_mask(const char *t)
{
    uint32_t m;
    if (!t) {
        return 0;
    }
    if (sn_ip4_addr(t, &m)) {
        uint8_t bits = 0;
        while (bits < 32 && m & 0x80000000u >> bits) {
            bits++;
        }
        return bits && (bits == 32 || !(m << bits)) ? bits : 0;
    }
    t += *t == '/';
    unsigned v = 0, n = 0;
    while (*t >= '0' && *t <= '9' && n < 3) {
        v = v * 10 + (unsigned)(*t++ - '0');
        n++;
    }
    return !*t && n && n < 3 && v <= 32 ? (uint8_t)v : 0;
}

/* An address one device can have: no 0/8, 127/8, multicast or reserved one. */
static bool device(uint32_t a)
{
    uint32_t top = a >> 24;
    return top && top != 127 && top < 224;
}

/* In the network of `ip`, and neither its first nor its last address. */
static bool inside(const sn_ip4_t *ip, uint32_t a)
{
    uint32_t host = 0xFFFFFFFFu >> ip->bits;
    return (a & ~host) == (ip->addr & ~host) && (a & host) && (a & host) != host;
}

sn_ip4_err_t sn_ip4_check(const sn_ip4_t *ip)
{
    if (ip->bits < 8 || ip->bits > 30) {
        return SN_IP4_MASK;
    }
    if (!device(ip->addr) || !inside(ip, ip->addr)) {
        return SN_IP4_ADDR;
    }
    if (!inside(ip, ip->gw) || ip->gw == ip->addr) {
        return SN_IP4_GATEWAY;
    }
    for (int i = 0; i < 2; i++) {
        if ((ip->dns[i] && !device(ip->dns[i])) || (i && ip->dns[1] && !ip->dns[0])) {
            return SN_IP4_DNS;
        }
    }
    return SN_IP4_OK;
}

sn_ip4_err_t sn_ip4_parse(const char *text, sn_ip4_t *out)
{
    memset(out, 0, sizeof(*out));
    sn_ip4_t ip = {0};
    char mask[17];
    size_t n = 0;
    const char *p = text ? text : "";
    if (strlen(p) >= SN_IP4_IN_LEN) {
        return SN_IP4_TEXT;
    }
    while (*p == ' ') {
        p++;
    }
    if (!take(&p, &ip.addr) || *p++ != '/') {
        return SN_IP4_TEXT;
    }
    while (*p && *p != ' ' && n < sizeof(mask) - 1) {
        mask[n++] = *p++;
    }
    mask[n] = 0;
    ip.bits = sn_ip4_mask(mask);
    uint32_t *const to[] = {&ip.gw, &ip.dns[0], &ip.dns[1]};
    int got = 0;
    while (*p == ' ') {
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (got == 3 || !take(&p, to[got++])) {
            return SN_IP4_TEXT;
        }
    }
    if (*p || !got) {
        return SN_IP4_TEXT;
    }
    sn_ip4_err_t e = sn_ip4_check(&ip);
    if (e == SN_IP4_OK) {
        *out = ip;
    }
    return e;
}

const char *sn_ip4_dotted(uint32_t a, char out[16])
{
    snprintf(out, 16, "%u.%u.%u.%u", (unsigned)(a >> 24), (unsigned)(a >> 16 & 255), (unsigned)(a >> 8 & 255), (unsigned)(a & 255));
    return out;
}

const char *sn_ip4_format(const sn_ip4_t *ip, char out[SN_IP4_TEXT_LEN])
{
    char a[16], g[16], d[2][16];
    out[0] = 0;
    if (ip->bits) {
        bool one = ip->dns[0], two = one && ip->dns[1];
        snprintf(out, SN_IP4_TEXT_LEN, "%s/%u %s%s%s%s%s", sn_ip4_dotted(ip->addr, a), (unsigned)ip->bits % 33, sn_ip4_dotted(ip->gw, g),
                 one ? " " : "", one ? sn_ip4_dotted(ip->dns[0], d[0]) : "", two ? " " : "", two ? sn_ip4_dotted(ip->dns[1], d[1]) : "");
    }
    return out;
}

const char *sn_ip4_why(sn_ip4_err_t e)
{
    switch (e) {
    case SN_IP4_OK: return "";
    case SN_IP4_ADDR: return "The address is not one a device can have in this network.";
    case SN_IP4_MASK: return "The mask must be 8 to 30 bits long, such as 255.255.255.0 or 24.";
    case SN_IP4_GATEWAY: return "The gateway must be another address in the same network.";
    case SN_IP4_DNS: return "A DNS server is not a valid address.";
    default: return "Write it as 192.168.1.50/24 192.168.1.1, then up to two DNS servers.";
    }
}

static sn_addr_act_t go(sn_addr_watch_t *w, int64_t now_ms, sn_addr_phase_t to, sn_addr_act_t act)
{
    w->phase = to;
    w->since = now_ms;
    return act;
}

void sn_addr_start(sn_addr_watch_t *w, int64_t now_ms, bool keep)
{
    w->keep = keep;
    go(w, now_ms, SN_ADDR_CHECKING, SN_ADDR_NONE);
}

sn_addr_act_t sn_addr_step(sn_addr_watch_t *w, int64_t now_ms, bool gateway_answers, bool have_lease)
{
    int64_t t = now_ms - w->since;
    switch (w->phase) {
    case SN_ADDR_CHECKING:
        if (gateway_answers) {
            return go(w, now_ms, SN_ADDR_GOOD, SN_ADDR_NONE);
        }
        if (t >= SN_ADDR_NOTICE_MS && w->keep) {
            return go(w, now_ms, SN_ADDR_ALONE, SN_ADDR_NONE);
        }
        if (t >= SN_ADDR_NOTICE_MS) {
            w->phase = SN_ADDR_NO_GATEWAY;      /* since: still from the start */
            return SN_ADDR_NOTICE;
        }
        return SN_ADDR_NONE;
    case SN_ADDR_NO_GATEWAY:
        return gateway_answers ? go(w, now_ms, SN_ADDR_GOOD, SN_ADDR_NONE) :
               w->keep ? go(w, now_ms, SN_ADDR_ALONE, SN_ADDR_NONE) :
               t >= SN_ADDR_AUTO_MS ? go(w, now_ms, SN_ADDR_TRYING_AUTO, SN_ADDR_GO_AUTO) : SN_ADDR_NONE;
    case SN_ADDR_TRYING_AUTO:
        return have_lease ? go(w, now_ms, SN_ADDR_AUTO, SN_ADDR_NONE) :
               t >= SN_ADDR_LEASE_MS ? go(w, now_ms, SN_ADDR_ALONE, SN_ADDR_GO_FIXED) : SN_ADDR_NONE;
    case SN_ADDR_ALONE:                         /* the router is back after a power cut */
        return gateway_answers ? go(w, now_ms, SN_ADDR_GOOD, SN_ADDR_NONE) : SN_ADDR_NONE;
    default:
        return SN_ADDR_NONE;
    }
}
