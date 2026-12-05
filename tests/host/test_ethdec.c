/* sapp_ethdec: frames are assembled byte by byte from the standards (802.3, 802.1Q, 802.1AB,
   802.1D, RFC 826, 791, 8200, 2131, 4861, the Cisco CDP TLV list, the pcap and pcapng formats),
   not by calling the library, and decoded back. */
#include <stdlib.h>
#include <string.h>
#include "ethdec.h"
#include "t.h"

#define CHECK_STR(a, b) do { const char *a_ = (a), *b_ = (b); t_run++; if (strcmp(a_, b_) != 0) { \
    t_fail++; printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, a_, b_); } } while (0)

/* ------------------------------------------------------------------ byte builders */

typedef struct {
    uint8_t d[8192];
    size_t n;
} B;

static void b8(B *b, unsigned v)
{
    if (b->n >= sizeof b->d) {
        abort();
    }
    b->d[b->n++] = (uint8_t)v;
}
static void b16(B *b, unsigned v) { b8(b, v >> 8); b8(b, v & 0xff); }
static void b32(B *b, uint32_t v) { b16(b, v >> 16); b16(b, v & 0xffff); }
static void bn(B *b, const void *p, size_t n)
{
    const uint8_t *s = p;
    for (size_t i = 0; i < n; i++) {
        b8(b, s[i]);
    }
}
static void bs(B *b, const char *s) { bn(b, s, strlen(s)); }
static void bz(B *b, size_t n) { while (n--) b8(b, 0); }
static void bb(B *b, const B *o) { bn(b, o->d, o->n); }

static const uint8_t MAC_A[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
static const uint8_t MAC_B[6] = {0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e};
static const uint8_t MAC_C[6] = {0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};
static const uint8_t MAC_BC[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static const uint8_t MAC_LLDP[6] = {0x01, 0x80, 0xc2, 0x00, 0x00, 0x0e};
static const uint8_t MAC_STP[6] = {0x01, 0x80, 0xc2, 0x00, 0x00, 0x00};
static const uint8_t MAC_LACP[6] = {0x01, 0x80, 0xc2, 0x00, 0x00, 0x02};
static const uint8_t MAC_CDP[6] = {0x01, 0x00, 0x0c, 0xcc, 0xcc, 0xcc};
static const uint8_t MAC_PVST[6] = {0x01, 0x00, 0x0c, 0xcc, 0xcc, 0xcd};
static const uint8_t MAC_V6ALL[6] = {0x33, 0x33, 0x00, 0x00, 0x00, 0x01};
static const uint8_t MAC_MDNS[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb};

static const uint8_t IP_A[4] = {10, 0, 0, 5};
static const uint8_t IP_B[4] = {10, 0, 0, 1};
static const uint8_t IP_BC[4] = {255, 255, 255, 255};
static const uint8_t IP_ZERO[4] = {0, 0, 0, 0};
static const uint8_t IP_MDNS[4] = {224, 0, 0, 251};

/* fe80::1, fe80::2, 2001:db8::1, ff02::1 */
static const uint8_t V6_LL1[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
static const uint8_t V6_LL2[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
static const uint8_t V6_G1[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
static const uint8_t V6_ALL[16] = {0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

/* ------------------------------------------------------------------ frame builders */

static void eth_hdr(B *f, const uint8_t *dst, const uint8_t *src)
{
    bn(f, dst, 6);
    bn(f, src, 6);
}

static void eth_frame(B *f, const uint8_t *dst, const uint8_t *src, unsigned et, const B *pl)
{
    f->n = 0;
    eth_hdr(f, dst, src);
    b16(f, et);
    bb(f, pl);
}

static void eth_frame_vlan(B *f, const uint8_t *dst, const uint8_t *src, unsigned vid, unsigned et,
                           const B *pl)
{
    f->n = 0;
    eth_hdr(f, dst, src);
    b16(f, 0x8100);
    b16(f, vid);
    b16(f, et);
    bb(f, pl);
}

/* 802.3 length frame with LLC (and SNAP when snap is set). */
static void eth_llc(B *f, const uint8_t *dst, const uint8_t *src, unsigned dsap, unsigned ssap,
                    bool snap, uint32_t oui, unsigned pid, const B *pl)
{
    f->n = 0;
    eth_hdr(f, dst, src);
    size_t len = 3 + (snap ? 5 : 0) + pl->n;
    b16(f, (unsigned)len);
    b8(f, dsap);
    b8(f, ssap);
    b8(f, 3);
    if (snap) {
        b8(f, oui >> 16);
        b8(f, oui >> 8);
        b8(f, oui);
        b16(f, pid);
    }
    bb(f, pl);
}

static void udp_seg(B *u, unsigned sp, unsigned dp, const B *pl)
{
    u->n = 0;
    b16(u, sp);
    b16(u, dp);
    b16(u, (unsigned)(8 + pl->n));
    b16(u, 0);
    bb(u, pl);
}

static void tcp_seg(B *t, unsigned sp, unsigned dp, unsigned flags, const B *pl)
{
    t->n = 0;
    b16(t, sp);
    b16(t, dp);
    b32(t, 1000);
    b32(t, 0);
    b8(t, 0x50);    /* data offset 5 words */
    b8(t, flags);
    b16(t, 0xffff);
    b16(t, 0);
    b16(t, 0);
    bb(t, pl);
}

static void ip4_pkt(B *p, unsigned proto, const uint8_t *src, const uint8_t *dst, const B *l4,
                    unsigned fragfield)
{
    p->n = 0;
    b8(p, 0x45);
    b8(p, 0);
    b16(p, (unsigned)(20 + l4->n));
    b16(p, 0x1234);
    b16(p, fragfield);
    b8(p, 64);
    b8(p, proto);
    b16(p, 0);
    bn(p, src, 4);
    bn(p, dst, 4);
    bb(p, l4);
}

static void ip6_pkt(B *p, unsigned nh, const uint8_t *src, const uint8_t *dst, const B *l4)
{
    p->n = 0;
    b32(p, 0x60000000u);
    b16(p, (unsigned)l4->n);
    b8(p, nh);
    b8(p, 255);
    bn(p, src, 16);
    bn(p, dst, 16);
    bb(p, l4);
}

static void f_udp4(B *f, const uint8_t *sm, const uint8_t *dm, const uint8_t *sip, const uint8_t *dip,
                   unsigned sp, unsigned dp, const B *pl)
{
    B u, ip;
    udp_seg(&u, sp, dp, pl);
    ip4_pkt(&ip, 17, sip, dip, &u, 0);
    eth_frame(f, dm, sm, 0x0800, &ip);
}

static void f_tcp4(B *f, const uint8_t *sm, const uint8_t *dm, const uint8_t *sip, const uint8_t *dip,
                   unsigned sp, unsigned dp, unsigned flags)
{
    B t, ip, none = {.n = 0};
    tcp_seg(&t, sp, dp, flags, &none);
    ip4_pkt(&ip, 6, sip, dip, &t, 0x4000);
    eth_frame(f, dm, sm, 0x0800, &ip);
}

static void f_icmp4(B *f, const uint8_t *sm, const uint8_t *dm, const uint8_t *sip, const uint8_t *dip,
                    unsigned type, unsigned code)
{
    B ic = {.n = 0}, ip;
    b8(&ic, type);
    b8(&ic, code);
    b16(&ic, 0);
    b32(&ic, 0x00010001);
    ip4_pkt(&ip, 1, sip, dip, &ic, 0);
    eth_frame(f, dm, sm, 0x0800, &ip);
}

static void f_udp6(B *f, const uint8_t *sm, const uint8_t *dm, const uint8_t *sip, const uint8_t *dip,
                   unsigned sp, unsigned dp, const B *pl)
{
    B u, ip;
    udp_seg(&u, sp, dp, pl);
    ip6_pkt(&ip, 17, sip, dip, &u);
    eth_frame(f, dm, sm, 0x86dd, &ip);
}

static void f_tcp6(B *f, const uint8_t *sm, const uint8_t *dm, const uint8_t *sip, const uint8_t *dip,
                   unsigned sp, unsigned dp, unsigned flags)
{
    B t, ip, none = {.n = 0};
    tcp_seg(&t, sp, dp, flags, &none);
    ip6_pkt(&ip, 6, sip, dip, &t);
    eth_frame(f, dm, sm, 0x86dd, &ip);
}

/* An ICMPv6 message with the type, code and body given. */
static void f_icmp6(B *f, const uint8_t *sm, const uint8_t *dm, const uint8_t *sip, const uint8_t *dip,
                    unsigned type, const B *body)
{
    B ic = {.n = 0}, ip;
    b8(&ic, type);
    b8(&ic, 0);
    b16(&ic, 0);
    bb(&ic, body);
    ip6_pkt(&ip, 58, sip, dip, &ic);
    eth_frame(f, dm, sm, 0x86dd, &ip);
}

/* ------------------------------------------------------------------ protocol builders */

/* TLV start offsets, so truncation tests know where a prefix ends on a TLV boundary. */
static size_t g_bound[96];
static int g_nbound;

static void bound_reset(void) { g_nbound = 0; }
static void bound_add(const B *b)
{
    if (g_nbound < 96) {
        g_bound[g_nbound++] = b->n;
    }
}
static bool at_bound(size_t n)
{
    for (int i = 0; i < g_nbound; i++) {
        if (g_bound[i] == n) {
            return true;
        }
    }
    return false;
}

static void lldp_tlv(B *p, unsigned type, const void *v, size_t l)
{
    b16(p, (type << 9) | (unsigned)l);
    bn(p, v, l);
    bound_add(p);
}

static void lldp_str(B *p, unsigned type, unsigned subtype, const char *s)
{
    B v = {.n = 0};
    b8(&v, subtype);
    bs(&v, s);
    lldp_tlv(p, type, v.d, v.n);
}

static void lldp_org(B *p, uint32_t oui, unsigned sub, const void *d, size_t dl)
{
    B v = {.n = 0};
    b8(&v, oui >> 16);
    b8(&v, oui >> 8);
    b8(&v, oui);
    b8(&v, sub);
    bn(&v, d, dl);
    lldp_tlv(p, 127, v.d, v.n);
}

static void lldp_mandatory(B *p, const uint8_t mac[6], const char *ifname, unsigned ttl)
{
    B v = {.n = 0};
    b8(&v, 4);
    bn(&v, mac, 6);
    lldp_tlv(p, 1, v.d, v.n);
    lldp_str(p, 2, 5, ifname);
    v.n = 0;
    b16(&v, ttl);
    lldp_tlv(p, 3, v.d, v.n);
}

/* A full LLDPDU as a switch sends it. */
static void build_lldp_switch(B *p)
{
    p->n = 0;
    bound_reset();
    B v = {.n = 0};
    lldp_mandatory(p, MAC_A, "Gi1/0/12", 120);
    lldp_tlv(p, 4, "uplink to core", strlen("uplink to core"));
    lldp_tlv(p, 5, "sw-core-1", strlen("sw-core-1"));
    lldp_tlv(p, 6, "Cisco IOS Software, C3750E", strlen("Cisco IOS Software, C3750E"));
    v.n = 0;                                    /* capabilities: Bridge+Router, enabled: Bridge */
    b16(&v, 0x0014);
    b16(&v, 0x0004);
    lldp_tlv(p, 7, v.d, v.n);
    v.n = 0;                                    /* management address 10.0.0.2 */
    b8(&v, 5);
    b8(&v, 1);
    bn(&v, "\x0a\x00\x00\x02", 4);
    b8(&v, 2);                                  /* interface numbering: ifIndex */
    b32(&v, 4);
    b8(&v, 0);                                  /* no OID */
    lldp_tlv(p, 8, v.d, v.n);
    v.n = 0;
    b16(&v, 10);
    lldp_org(p, 0x0080c2, 1, v.d, v.n);         /* 802.1 PVID 10 */
    v.n = 0;
    b16(&v, 10);
    b8(&v, 5);
    bs(&v, "users");
    lldp_org(p, 0x0080c2, 3, v.d, v.n);         /* 802.1 VLAN name 10 "users" */
    v.n = 0;
    b16(&v, 20);
    b8(&v, 5);
    bs(&v, "voice");
    lldp_org(p, 0x0080c2, 3, v.d, v.n);         /* 802.1 VLAN name 20 "voice" */
    v.n = 0;
    b8(&v, 3);                                  /* autoneg supported and enabled */
    b16(&v, 0x6c01);
    b16(&v, 0x0010);                            /* MAU type 16 */
    lldp_org(p, 0x00120f, 1, v.d, v.n);
    v.n = 0;                                    /* power via MDI, 802.3bt style (type 3/4) */
    b8(&v, 0x07);                               /* PSE, supported, enabled */
    b8(&v, 1);                                  /* pair control: signal pairs */
    b8(&v, 4);                                  /* class 3 */
    b8(&v, 0x10);                               /* type 1 PSE, source primary, priority 0 */
    b16(&v, 600);                               /* PD requested 60.0 W */
    b16(&v, 400);                               /* PSE allocated 40.0 W */
    bz(&v, 17);                                 /* the 802.3bt part: modes A/B, status, ... */
    lldp_org(p, 0x00120f, 2, v.d, v.n);
    v.n = 0;
    b16(&v, 1522);
    lldp_org(p, 0x00120f, 4, v.d, v.n);
    lldp_org(p, 0x0012bb, 1, "\x00\x33\x03", 3);    /* MED capabilities, not decoded */
    v.n = 0;                                    /* MED network policy: voice, tagged, VLAN 20, pcp 5, dscp 46 */
    {
        uint32_t x = (1u << 22) | (20u << 9) | (5u << 6) | 46u;
        b8(&v, 1);
        b8(&v, x >> 16);
        b8(&v, x >> 8);
        b8(&v, x);
    }
    lldp_org(p, 0x0012bb, 2, v.d, v.n);
    v.n = 0;                                    /* MED extended power: PSE, primary source, priority 2, 15.0 W */
    b8(&v, 0x12);
    b16(&v, 150);
    lldp_org(p, 0x0012bb, 4, v.d, v.n);
    b16(p, 0);                                  /* End of LLDPDU */
    bound_add(p);
}

static void cdp_tlv(B *p, unsigned type, const void *v, size_t l)
{
    b16(p, type);
    b16(p, (unsigned)(l + 4));
    bn(p, v, l);
    bound_add(p);
}

static void cdp_addr_tlv(B *p, unsigned type, const uint8_t ip[4])
{
    B v = {.n = 0};
    b32(&v, 1);         /* one address */
    b8(&v, 1);          /* protocol type: NLPID */
    b8(&v, 1);
    b8(&v, 0xcc);       /* IP */
    b16(&v, 4);
    bn(&v, ip, 4);
    cdp_tlv(p, type, v.d, v.n);
}

static void build_cdp(B *p)
{
    p->n = 0;
    bound_reset();
    B v = {.n = 0};
    b8(p, 2);           /* version 2 */
    b8(p, 180);         /* TTL */
    b16(p, 0xdead);     /* a wrong checksum is still decoded */
    cdp_tlv(p, 0x0001, "sw-access-3.lab", strlen("sw-access-3.lab"));
    cdp_addr_tlv(p, 0x0002, (const uint8_t[]){10, 0, 0, 9});
    cdp_tlv(p, 0x0003, "GigabitEthernet1/0/7", strlen("GigabitEthernet1/0/7"));
    v.n = 0;
    b32(&v, 0x28);      /* Switch + IGMP */
    cdp_tlv(p, 0x0004, v.d, v.n);
    cdp_tlv(p, 0x0005, "Cisco IOS Software, C2960 Software, Version 15.0(2)SE11\r\nTechnical Support", strlen("Cisco IOS Software, C2960 Software, Version 15.0(2)SE11\r\nTechnical Support"));
    cdp_tlv(p, 0x0006, "cisco WS-C2960-24TT-L", strlen("cisco WS-C2960-24TT-L"));
    cdp_tlv(p, 0x0009, "LAB", strlen("LAB"));
    v.n = 0;
    b16(&v, 10);
    cdp_tlv(p, 0x000a, v.d, v.n);
    cdp_tlv(p, 0x000b, "\x01", strlen("\x01"));
    v.n = 0;
    b8(&v, 1);          /* appliance ID */
    b16(&v, 20);
    cdp_tlv(p, 0x000e, v.d, v.n);
    v.n = 0;
    b16(&v, 6300);
    cdp_tlv(p, 0x0010, v.d, v.n);
    cdp_tlv(p, 0x0014, "sw-access-3", strlen("sw-access-3"));
    cdp_addr_tlv(p, 0x0016, (const uint8_t[]){10, 0, 0, 10});
}

static void opt(B *p, unsigned code, const void *d, size_t l)
{
    b8(p, code);
    b8(p, (unsigned)l);
    bn(p, d, l);
    bound_add(p);
}

static void dhcp_begin(B *p, unsigned op, uint32_t xid, const uint8_t chaddr[6], const uint8_t yiaddr[4])
{
    p->n = 0;
    bound_reset();
    b8(p, op);
    b8(p, 1);           /* Ethernet */
    b8(p, 6);
    b8(p, 0);
    b32(p, xid);
    b16(p, 0);          /* secs */
    b16(p, 0x8000);     /* broadcast flag */
    bz(p, 4);           /* ciaddr */
    bn(p, yiaddr, 4);
    bz(p, 8);           /* siaddr, giaddr */
    bn(p, chaddr, 6);
    bz(p, 10 + 64 + 128);
    b8(p, 99);
    b8(p, 130);
    b8(p, 83);
    b8(p, 99);
    bound_add(p);
}

static void dhcp_end(B *p)
{
    b8(p, 255);
    bound_add(p);
}

static void dhcp_type(B *p, unsigned t) { uint8_t v = (uint8_t)t; opt(p, 53, &v, 1); }

static void build_dhcp_discover(B *p)
{
    dhcp_begin(p, 1, 0xdeadbeef, MAC_A, IP_ZERO);
    dhcp_type(p, ETHD_DHCP_DISCOVER);
    opt(p, 12, "tab5-lab", 8);
    opt(p, 60, "Sentinel", 8);
    opt(p, 55, "\x01\x03\x06\x0f", 4);
    dhcp_end(p);
}

static void build_dhcp_offer(B *p, const uint8_t server[4], const uint8_t yi[4], unsigned type)
{
    dhcp_begin(p, 2, 0xdeadbeef, MAC_A, yi);
    dhcp_type(p, type);
    opt(p, 54, server, 4);
    opt(p, 1, "\xff\xff\xff\x00", 4);
    opt(p, 3, "\xc0\xa8\x01\x01\xc0\xa8\x01\x02", 8);
    opt(p, 6, "\x08\x08\x08\x08\x01\x01\x01\x01\x09\x09\x09\x09", 12);
    opt(p, 51, "\x00\x01\x51\x80", 4);
    opt(p, 15, "lab.example", 11);
    b8(p, 0);   /* a pad byte */
    bound_add(p);
    dhcp_end(p);
}

static void build_dhcp_request(B *p)
{
    dhcp_begin(p, 1, 0xdeadbeef, MAC_A, IP_ZERO);
    dhcp_type(p, ETHD_DHCP_REQUEST);
    opt(p, 50, "\xc0\xa8\x01\x32", 4);
    opt(p, 54, "\xc0\xa8\x01\x01", 4);
    opt(p, 12, "tab5-lab", 8);
    opt(p, 60, "Sentinel", 8);
    opt(p, 82, "\x01\x04\x00\x00\x00\x07", 6);
    dhcp_end(p);
}

static void build_arp(B *p, unsigned op, const uint8_t sha[6], const uint8_t spa[4], const uint8_t tha[6],
                      const uint8_t tpa[4])
{
    p->n = 0;
    b16(p, 1);
    b16(p, 0x0800);
    b8(p, 6);
    b8(p, 4);
    b16(p, op);
    bn(p, sha, 6);
    bn(p, spa, 4);
    bn(p, tha, 6);
    bn(p, tpa, 4);
}

static void arp_frame(B *f, unsigned op, const uint8_t sha[6], const uint8_t spa[4], const uint8_t tha[6],
                      const uint8_t tpa[4])
{
    B p;
    build_arp(&p, op, sha, spa, tha, tpa);
    eth_frame(f, op == 1 ? MAC_BC : tha, sha, 0x0806, &p);
}

static const uint8_t ROOT1[8] = {0x80, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
static const uint8_t ROOT2[8] = {0x10, 0x00, 0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e};
static const uint8_t BR1[8] = {0x80, 0x01, 0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee};

/* version 0 config (35 bytes), version 2 RST (36), flags as given */
static void build_bpdu(B *p, unsigned version, unsigned flags, const uint8_t root[8], uint32_t cost,
                       const uint8_t bridge[8])
{
    p->n = 0;
    b16(p, 0);
    b8(p, version);
    b8(p, version >= 2 ? 2 : 0);
    b8(p, flags);
    bn(p, root, 8);
    b32(p, cost);
    bn(p, bridge, 8);
    b16(p, 0x8001);
    b16(p, 0x0100);     /* message age 1 s */
    b16(p, 0x1400);     /* max age 20 s */
    b16(p, 0x0200);     /* hello 2 s */
    b16(p, 0x0f00);     /* forward delay 15 s */
    if (version >= 2) {
        b8(p, 0);       /* version 1 length */
    }
}

static void stp_frame(B *f, const B *bpdu)
{
    eth_llc(f, MAC_STP, MAC_A, 0x42, 0x42, false, 0, 0, bpdu);
}

static void pvst_frame(B *f, unsigned vlan, const uint8_t root[8])
{
    B p;
    build_bpdu(&p, 0, 0, root, 4, BR1);
    b16(&p, 0);
    b16(&p, 2);
    b16(&p, vlan);
    eth_llc(f, MAC_PVST, MAC_A, 0xaa, 0xaa, true, 0x00000c, 0x010b, &p);
}

static void build_ra(B *p)
{
    p->n = 0;
    b8(p, 134);
    b8(p, 0);
    b16(p, 0);
    b8(p, 64);          /* hop limit */
    b8(p, 0xc0);        /* M and O */
    b16(p, 1800);
    b32(p, 0);
    b32(p, 0);
    b8(p, 1);           /* source link-layer address */
    b8(p, 1);
    bn(p, MAC_B, 6);
    b8(p, 5);           /* MTU */
    b8(p, 1);
    b16(p, 0);
    b32(p, 1480);
    b8(p, 3);           /* prefix information 2001:db8:1::/64 */
    b8(p, 4);
    b8(p, 64);
    b8(p, 0xc0);
    b32(p, 2592000);
    b32(p, 604800);
    b32(p, 0);
    bn(p, "\x20\x01\x0d\xb8\x00\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00", 16);
    b8(p, 25);          /* RDNSS 2001:db8::53 */
    b8(p, 3);
    b16(p, 0);
    b32(p, 600);
    bn(p, "\x20\x01\x0d\xb8\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x53", 16);
}

/* ------------------------------------------------------------------ helpers for the checks */

/* A copy of the first n bytes in a heap block of exactly that size, so ASan sees any over-read. */
static uint8_t *dup_n(const uint8_t *p, size_t n)
{
    uint8_t *q = malloc(n ? n : 1);
    if (!q) {
        abort();
    }
    if (n) {
        memcpy(q, p, n);
    }
    return q;
}

static ethd_proto_t proto_of(const B *f)
{
    ethd_frame_t fr;
    if (!ethd_parse_frame(f->d, f->n, &fr)) {
        return (ethd_proto_t)-1;
    }
    return ethd_classify(&fr, NULL);
}

#define EXPECT_PROTO(f, want) do { ethd_proto_t got_ = proto_of(f); t_run++; if (got_ != (want)) { \
    t_fail++; printf("FAIL %s:%d: proto %s, expected %s\n", __FILE__, __LINE__, \
                     got_ == (ethd_proto_t)-1 ? "(parse failed)" : ethd_proto_name(got_), \
                     ethd_proto_name(want)); } } while (0)

static void sum_str(const B *f, char *out, size_t n)
{
    ethd_summary(f->d, f->n, out, n);
}

/* ------------------------------------------------------------------ frames */

static void test_frames(void)
{
    B pl = {.n = 0}, f;
    bs(&pl, "payload-bytes-0123456789");
    ethd_frame_t fr;

    eth_frame(&f, MAC_B, MAC_A, 0x88b5, &pl);
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(fr.dst == f.d && fr.src == f.d + 6);
    CHECK(fr.ethertype == 0x88b5 && fr.n_vlans == 0 && !fr.llc && !fr.snap);
    CHECK(fr.payload == f.d + 14 && fr.payload_len == pl.n && fr.frame_len == f.n);
    CHECK(!ethd_is_broadcast(fr.dst) && !ethd_is_multicast(fr.dst) && !ethd_is_multicast(fr.src));
    for (size_t n = 0; n < 14; n++) {
        uint8_t *c = dup_n(f.d, n);
        CHECK(!ethd_parse_frame(c, n, &fr));
        free(c);
    }
    CHECK(!ethd_parse_frame(NULL, 20, &fr));

    /* one 802.1Q tag: pcp 5, VID 100 */
    eth_frame_vlan(&f, MAC_BC, MAC_A, (5u << 13) | 100u, 0x0800, &pl);
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(fr.n_vlans == 1 && fr.vlan_id[0] == 100 && fr.vlan_pcp[0] == 5);
    CHECK(fr.ethertype == 0x0800 && fr.payload == f.d + 18 && fr.payload_len == pl.n);
    CHECK(ethd_is_broadcast(fr.dst) && ethd_is_multicast(fr.dst));
    for (size_t n = 0; n < f.n; n++) {
        uint8_t *c = dup_n(f.d, n);
        CHECK(ethd_parse_frame(c, n, &fr) == (n >= 18));
        free(c);
    }

    /* QinQ: 0x88a8 outer (VID 200, pcp 3), 0x8100 inner (VID 30, pcp 1) */
    f.n = 0;
    eth_hdr(&f, MAC_B, MAC_A);
    b16(&f, 0x88a8);
    b16(&f, (3u << 13) | 200u);
    b16(&f, 0x8100);
    b16(&f, (1u << 13) | 30u);
    b16(&f, 0x0806);
    bb(&f, &pl);
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(fr.n_vlans == 2 && fr.vlan_id[0] == 200 && fr.vlan_pcp[0] == 3);
    CHECK(fr.vlan_id[1] == 30 && fr.vlan_pcp[1] == 1);
    CHECK(fr.ethertype == 0x0806 && fr.payload == f.d + 22 && fr.payload_len == pl.n);
    for (size_t n = 0; n < f.n; n++) {
        uint8_t *c = dup_n(f.d, n);
        CHECK(ethd_parse_frame(c, n, &fr) == (n >= 22));
        free(c);
    }

    /* the 0x9100 TPID counts as a tag; a third tag is left as the ethertype */
    f.n = 0;
    eth_hdr(&f, MAC_B, MAC_A);
    b16(&f, 0x9100);
    b16(&f, 7);
    b16(&f, 0x8100);
    b16(&f, 8);
    b16(&f, 0x8100);
    b16(&f, 9);
    b16(&f, 0x0800);
    bb(&f, &pl);
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(fr.n_vlans == 2 && fr.vlan_id[0] == 7 && fr.vlan_id[1] == 8 && fr.ethertype == 0x8100);
    CHECK(fr.payload == f.d + 22);

    /* 802.3 length + LLC without SNAP (STP's 42 42 03), padded to 60 bytes */
    B bp = {.n = 0};
    b32(&bp, 0x01020304);
    eth_llc(&f, MAC_STP, MAC_A, 0x42, 0x42, false, 0, 0, &bp);
    CHECK(f.d[12] == 0 && f.d[13] == 7);    /* length: LLC 3 + data 4 */
    bz(&f, 60 - f.n);
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(fr.ethertype == 0 && fr.llc && !fr.snap && fr.dsap == 0x42 && fr.ssap == 0x42 && fr.llc_ctrl == 3);
    CHECK(fr.payload == f.d + 17 && fr.payload_len == 4);   /* padding trimmed by the length field */

    /* 802.3 + LLC + SNAP: Cisco OUI, PID 0x2000 */
    eth_llc(&f, MAC_CDP, MAC_A, 0xaa, 0xaa, true, 0x00000c, 0x2000, &pl);
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(fr.llc && fr.snap && fr.dsap == 0xaa && fr.ssap == 0xaa && fr.llc_ctrl == 3);
    CHECK(fr.snap_oui == 0x00000c && fr.snap_pid == 0x2000 && fr.ethertype == 0);
    CHECK(fr.payload == f.d + 22 && fr.payload_len == pl.n);
    for (size_t n = 0; n < f.n; n++) {
        uint8_t *c = dup_n(f.d, n);
        CHECK(ethd_parse_frame(c, n, &fr) == (n >= 22));
        free(c);
    }
    /* the same behind a VLAN tag */
    f.n = 0;
    eth_hdr(&f, MAC_CDP, MAC_A);
    b16(&f, 0x8100);
    b16(&f, 77);
    b16(&f, (unsigned)(8 + pl.n));
    bn(&f, "\xaa\xaa\x03\x00\x00\x0c\x20\x00", 8);
    bb(&f, &pl);
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(fr.n_vlans == 1 && fr.vlan_id[0] == 77 && fr.snap && fr.snap_pid == 0x2000);
    CHECK(fr.payload == f.d + 26);

    /* a length field that is longer than the frame is clipped to what is there */
    f.n = 0;
    eth_hdr(&f, MAC_STP, MAC_A);
    b16(&f, 100);
    bn(&f, "\x42\x42\x03\x01\x02", 5);
    CHECK(ethd_parse_frame(f.d, f.n, &fr) && fr.payload_len == 2);

    CHECK(ethd_is_broadcast(MAC_BC));
    CHECK(!ethd_is_broadcast(MAC_MDNS));
    CHECK(ethd_is_multicast(MAC_MDNS) && ethd_is_multicast(MAC_LLDP) && ethd_is_multicast(MAC_V6ALL));
    CHECK(!ethd_is_multicast(MAC_C));
}

/* ------------------------------------------------------------------ IP */

static void test_ip(void)
{
    B pl = {.n = 0}, f;
    bs(&pl, "dnsquery!");
    ethd_frame_t fr;
    ethd_ip_t ip;

    f_udp4(&f, MAC_A, MAC_B, IP_A, IP_B, 40000, 53, &pl);
    CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
    CHECK(ip.ver == 4 && ip.proto == 17 && ip.ttl == 64 && !ip.fragment);
    CHECK(memcmp(ip.src, IP_A, 4) == 0 && memcmp(ip.dst, IP_B, 4) == 0);
    CHECK(ip.sport == 40000 && ip.dport == 53);
    CHECK(ip.l4 == f.d + 34 && ip.l4_len == 8 + pl.n && ip.l7 == f.d + 42 && ip.l7_len == pl.n);
    for (size_t n = 0; n < f.n; n++) {
        uint8_t *c = dup_n(f.d, n);
        bool ok = ethd_parse_frame(c, n, &fr) && ethd_parse_ip(&fr, &ip);
        CHECK(ok == (n >= 42));
        free(c);
    }
    /* Ethernet padding after the datagram is not payload */
    {
        B small = {.n = 0}, g;
        bs(&small, "ab");
        f_udp4(&g, MAC_A, MAC_B, IP_A, IP_B, 1, 2, &small);
        bz(&g, 60 - g.n);
        CHECK(g.n == 60 && ethd_parse_frame(g.d, g.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(ip.l7_len == 2 && ip.l4_len == 10);
    }

    /* TCP: SYN to 443 */
    f_tcp4(&f, MAC_A, MAC_B, IP_A, IP_B, 51544, 443, 0x02);
    CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
    CHECK(ip.proto == 6 && ip.sport == 51544 && ip.dport == 443 && ip.tcp_flags == 0x02);
    CHECK(ip.l4_len == 20 && ip.l7_len == 0 && ip.l7 != NULL);
    for (size_t n = 0; n < f.n; n++) {
        uint8_t *c = dup_n(f.d, n);
        bool ok = ethd_parse_frame(c, n, &fr) && ethd_parse_ip(&fr, &ip);
        CHECK(ok == (n >= 54));
        free(c);
    }

    /* ICMP echo request */
    f_icmp4(&f, MAC_A, MAC_B, IP_A, IP_B, 8, 0);
    CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
    CHECK(ip.proto == 1 && ip.icmp_type == 8 && ip.icmp_code == 0 && ip.sport == 0 && ip.l7 == NULL);

    /* a non-first fragment has no L4 header */
    {
        B ipp = {.n = 0}, raw = {.n = 0};
        bs(&raw, "second-fragment-data-no-udp-header-here");
        ip4_pkt(&ipp, 17, IP_A, IP_B, &raw, 0x00b9);    /* offset 185 * 8, last fragment */
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &ipp);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(ip.fragment && ip.proto == 17 && ip.sport == 0 && ip.dport == 0);
        CHECK(ip.l4 == NULL && ip.l4_len == 0 && ip.l7 == NULL);
        /* a first fragment (MF set, offset 0) still has its header */
        B u;
        udp_seg(&u, 5000, 6000, &raw);
        ip4_pkt(&ipp, 17, IP_A, IP_B, &u, 0x2000);
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &ipp);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(!ip.fragment && ip.sport == 5000 && ip.dport == 6000);
    }

    /* IPv4 with options (IHL 6) */
    {
        B u, ipp = {.n = 0};
        udp_seg(&u, 1111, 2222, &pl);
        b8(&ipp, 0x46);
        b8(&ipp, 0);
        b16(&ipp, (unsigned)(24 + u.n));
        b16(&ipp, 1);
        b16(&ipp, 0);
        b8(&ipp, 9);
        b8(&ipp, 17);
        b16(&ipp, 0);
        bn(&ipp, IP_A, 4);
        bn(&ipp, IP_B, 4);
        b32(&ipp, 0x94040000);      /* router alert */
        bb(&ipp, &u);
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &ipp);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(ip.ttl == 9 && ip.sport == 1111 && ip.dport == 2222 && ip.l4 == f.d + 14 + 24);
    }

    /* IPv4 header that lies: IHL 4, version 5, total length below the header */
    {
        B ipp;
        ip4_pkt(&ipp, 17, IP_A, IP_B, &pl, 0);
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &ipp);
        uint8_t save = f.d[14];
        f.d[14] = 0x44;
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && !ethd_parse_ip(&fr, &ip));
        f.d[14] = 0x55;
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && !ethd_parse_ip(&fr, &ip));
        f.d[14] = save;
        f.d[16] = 0;
        f.d[17] = 10;       /* total length 10 < IHL */
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && !ethd_parse_ip(&fr, &ip));
    }

    /* IPv6 UDP */
    f_udp6(&f, MAC_A, MAC_B, V6_G1, V6_LL1, 546, 547, &pl);
    CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
    CHECK(ip.ver == 6 && ip.proto == 17 && ip.ttl == 255 && ip.sport == 546 && ip.dport == 547);
    CHECK(memcmp(ip.src, V6_G1, 16) == 0 && memcmp(ip.dst, V6_LL1, 16) == 0);
    CHECK(ip.l4 == f.d + 54 && ip.l7 == f.d + 62 && ip.l7_len == pl.n);
    for (size_t n = 0; n < f.n; n++) {
        uint8_t *c = dup_n(f.d, n);
        bool ok = ethd_parse_frame(c, n, &fr) && ethd_parse_ip(&fr, &ip);
        CHECK(ok == (n >= 62));
        free(c);
    }

    /* IPv6 with a hop-by-hop header (8 bytes: next header, length 0, PadN of 4) before UDP */
    {
        B u, ext = {.n = 0}, ipp;
        udp_seg(&u, 3000, 4000, &pl);
        b8(&ext, 17);
        b8(&ext, 0);
        bn(&ext, "\x01\x04\x00\x00\x00\x00", 6);
        bb(&ext, &u);
        ip6_pkt(&ipp, 0, V6_LL1, V6_ALL, &ext);
        eth_frame(&f, MAC_V6ALL, MAC_A, 0x86dd, &ipp);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(ip.proto == 17 && ip.sport == 3000 && ip.dport == 4000 && ip.l4 == f.d + 14 + 40 + 8);
        CHECK(ip.l7_len == pl.n);
        for (size_t n = 0; n < f.n; n++) {
            uint8_t *c = dup_n(f.d, n);
            bool ok = ethd_parse_frame(c, n, &fr) && ethd_parse_ip(&fr, &ip);
            CHECK(ok == (n >= 14 + 40 + 8 + 8));
            free(c);
        }
        /* hop-by-hop, then destination options (16 bytes), then TCP */
        B t, e2 = {.n = 0};
        tcp_seg(&t, 1000, 2000, 0x10, &(B){.n = 0});
        b8(&e2, 60);        /* hop-by-hop: next = destination options */
        b8(&e2, 0);
        bz(&e2, 6);
        b8(&e2, 6);         /* destination options: next = TCP, 16 bytes */
        b8(&e2, 1);
        bz(&e2, 14);
        bb(&e2, &t);
        ip6_pkt(&ipp, 0, V6_LL1, V6_ALL, &e2);
        eth_frame(&f, MAC_V6ALL, MAC_A, 0x86dd, &ipp);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(ip.proto == 6 && ip.sport == 1000 && ip.dport == 2000 && ip.tcp_flags == 0x10);
        /* a fragment header: offset 0 continues to the UDP header, a later offset does not */
        B e3 = {.n = 0};
        b8(&e3, 17);
        b8(&e3, 0);
        b16(&e3, 0x0001);   /* offset 0, M flag */
        b32(&e3, 0x11223344);
        bb(&e3, &u);
        ip6_pkt(&ipp, 44, V6_LL1, V6_ALL, &e3);
        eth_frame(&f, MAC_V6ALL, MAC_A, 0x86dd, &ipp);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(!ip.fragment && ip.sport == 3000);
        e3.d[2] = 0x00;
        e3.d[3] = 0x59;     /* offset 11 */
        ip6_pkt(&ipp, 44, V6_LL1, V6_ALL, &e3);
        eth_frame(&f, MAC_V6ALL, MAC_A, 0x86dd, &ipp);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(ip.fragment && ip.proto == 17 && ip.l4 == NULL);
    }

    /* ICMPv6 echo request */
    {
        B body = {.n = 0};
        b32(&body, 0x00010001);
        f_icmp6(&f, MAC_A, MAC_B, V6_LL1, V6_LL2, 128, &body);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_parse_ip(&fr, &ip));
        CHECK(ip.proto == 58 && ip.icmp_type == 128 && ip.l4_len == 8);
    }

    /* not IP at all */
    {
        B p;
        build_arp(&p, 1, MAC_A, IP_A, MAC_BC, IP_B);
        eth_frame(&f, MAC_BC, MAC_A, 0x0806, &p);
        CHECK(ethd_parse_frame(f.d, f.n, &fr) && !ethd_parse_ip(&fr, &ip));
    }
}

/* ------------------------------------------------------------------ classify */

static void test_classify(void)
{
    B f, e = {.n = 0}, pl = {.n = 0};
    bs(&pl, "x");
    B arp;
    build_arp(&arp, 1, MAC_A, IP_A, MAC_BC, IP_B);
    eth_frame(&f, MAC_BC, MAC_A, 0x0806, &arp);
    EXPECT_PROTO(&f, ETHD_P_ARP);

    f_icmp4(&f, MAC_A, MAC_B, IP_A, IP_B, 8, 0);
    EXPECT_PROTO(&f, ETHD_P_ICMP);
    {
        B ipp, ic = {.n = 0};
        b32(&ic, 0x11000000);
        ip4_pkt(&ipp, 2, IP_A, (const uint8_t[]){224, 0, 0, 1}, &ic, 0);
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &ipp);
        EXPECT_PROTO(&f, ETHD_P_IGMP);
        ip4_pkt(&ipp, 47, IP_A, IP_B, &ic, 0);
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &ipp);
        EXPECT_PROTO(&f, ETHD_P_IPV4_OTHER);
        ip6_pkt(&ipp, 47, V6_LL1, V6_LL2, &ic);
        eth_frame(&f, MAC_B, MAC_A, 0x86dd, &ipp);
        EXPECT_PROTO(&f, ETHD_P_IPV6_OTHER);
        /* IPv4 ethertype with a payload that is not IPv4 */
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &pl);
        EXPECT_PROTO(&f, ETHD_P_IPV4_OTHER);
        eth_frame(&f, MAC_B, MAC_A, 0x86dd, &pl);
        EXPECT_PROTO(&f, ETHD_P_IPV6_OTHER);
    }
    for (unsigned t = 128; t <= 129; t++) {
        f_icmp6(&f, MAC_A, MAC_B, V6_LL1, V6_LL2, t, &e);
        EXPECT_PROTO(&f, ETHD_P_ICMPV6);
    }
    for (unsigned t = 133; t <= 137; t++) {
        f_icmp6(&f, MAC_A, MAC_B, V6_LL1, V6_LL2, t, &e);
        EXPECT_PROTO(&f, ETHD_P_NDP);
    }
    f_icmp6(&f, MAC_A, MAC_B, V6_LL1, V6_LL2, 132, &e);
    EXPECT_PROTO(&f, ETHD_P_ICMPV6);

    static const struct { unsigned sp, dp; bool tcp; ethd_proto_t want; } ports[] = {
        {40000, 41000, false, ETHD_P_UDP},   {40000, 41000, true, ETHD_P_TCP},
        {68, 67, false, ETHD_P_DHCP},        {67, 68, false, ETHD_P_DHCP},
        {546, 547, false, ETHD_P_DHCPV6},    {40000, 53, false, ETHD_P_DNS},
        {40000, 53, true, ETHD_P_DNS},       {53, 40000, false, ETHD_P_DNS},
        {5353, 5353, false, ETHD_P_MDNS},    {40000, 5355, false, ETHD_P_LLMNR},
        {137, 137, false, ETHD_P_NBNS},      {138, 138, false, ETHD_P_NBNS},
        {40000, 1900, false, ETHD_P_SSDP},   {40000, 123, false, ETHD_P_NTP},
        {40000, 161, false, ETHD_P_SNMP},    {162, 40000, false, ETHD_P_SNMP},
        {40000, 514, false, ETHD_P_SYSLOG},  {40000, 80, true, ETHD_P_HTTP},
        {40000, 8080, true, ETHD_P_HTTP},    {40000, 443, true, ETHD_P_HTTPS},
        {40000, 443, false, ETHD_P_HTTPS},   {40000, 22, true, ETHD_P_SSH},
        {40000, 23, true, ETHD_P_TELNET},    {40000, 445, true, ETHD_P_SMB},
        {40000, 139, true, ETHD_P_SMB},      {40000, 3389, true, ETHD_P_RDP},
        {40000, 80, false, ETHD_P_UDP},      {40000, 22, false, ETHD_P_UDP},
    };
    for (size_t i = 0; i < sizeof ports / sizeof ports[0]; i++) {
        if (ports[i].tcp) {
            f_tcp4(&f, MAC_A, MAC_B, IP_A, IP_B, ports[i].sp, ports[i].dp, 0x10);
        } else {
            f_udp4(&f, MAC_A, MAC_B, IP_A, IP_B, ports[i].sp, ports[i].dp, &pl);
        }
        EXPECT_PROTO(&f, ports[i].want);
    }
    /* the same over IPv6 and behind a VLAN tag */
    f_udp6(&f, MAC_A, MAC_B, V6_LL1, V6_ALL, 5353, 5353, &pl);
    EXPECT_PROTO(&f, ETHD_P_MDNS);
    f_tcp6(&f, MAC_A, MAC_B, V6_LL1, V6_LL2, 40000, 443, 0x02);
    EXPECT_PROTO(&f, ETHD_P_HTTPS);
    {
        B u, ipp;
        udp_seg(&u, 40000, 53, &pl);
        ip4_pkt(&ipp, 17, IP_A, IP_B, &u, 0);
        eth_frame_vlan(&f, MAC_B, MAC_A, 20, 0x0800, &ipp);
        EXPECT_PROTO(&f, ETHD_P_DNS);
    }

    /* layer 2 protocols */
    eth_frame(&f, MAC_LLDP, MAC_A, 0x88cc, &pl);
    EXPECT_PROTO(&f, ETHD_P_LLDP);
    eth_llc(&f, MAC_CDP, MAC_A, 0xaa, 0xaa, true, 0x00000c, 0x2000, &pl);
    EXPECT_PROTO(&f, ETHD_P_CDP);
    eth_llc(&f, MAC_STP, MAC_A, 0x42, 0x42, false, 0, 0, &pl);
    EXPECT_PROTO(&f, ETHD_P_STP);
    eth_llc(&f, MAC_PVST, MAC_A, 0xaa, 0xaa, true, 0x00000c, 0x010b, &pl);
    EXPECT_PROTO(&f, ETHD_P_STP);
    {
        B lacp = {.n = 0};
        b8(&lacp, 1);   /* subtype 1: LACP */
        b8(&lacp, 1);
        eth_frame(&f, MAC_LACP, MAC_A, 0x8809, &lacp);
        EXPECT_PROTO(&f, ETHD_P_LACP);
        lacp.d[0] = 2;  /* marker protocol */
        eth_frame(&f, MAC_LACP, MAC_A, 0x8809, &lacp);
        EXPECT_PROTO(&f, ETHD_P_OTHER);
        eth_frame(&f, MAC_LACP, MAC_A, 0x8809, &e);
        EXPECT_PROTO(&f, ETHD_P_OTHER);
    }
    eth_frame(&f, MAC_LACP, MAC_A, 0x888e, &pl);
    EXPECT_PROTO(&f, ETHD_P_EAPOL);
    eth_frame(&f, MAC_B, MAC_A, 0x88b5, &pl);
    EXPECT_PROTO(&f, ETHD_P_OTHER);
    eth_llc(&f, MAC_B, MAC_A, 0xe0, 0xe0, false, 0, 0, &pl);   /* IPX over LLC */
    EXPECT_PROTO(&f, ETHD_P_OTHER);
    eth_llc(&f, MAC_B, MAC_A, 0xaa, 0xaa, true, 0x00000c, 0x2004, &pl);    /* DTP */
    EXPECT_PROTO(&f, ETHD_P_OTHER);
    eth_llc(&f, MAC_B, MAC_A, 0xaa, 0xaa, true, 0x080007, 0x809b, &pl);    /* AppleTalk */
    EXPECT_PROTO(&f, ETHD_P_OTHER);
    /* SNAP with OUI 0 carries an ethertype */
    eth_llc(&f, MAC_BC, MAC_A, 0xaa, 0xaa, true, 0, 0x0806, &arp);
    EXPECT_PROTO(&f, ETHD_P_ARP);

    /* ethd_classify fills the IP struct for IP frames and clears it otherwise */
    {
        ethd_frame_t fr;
        ethd_ip_t ip;
        f_tcp4(&f, MAC_A, MAC_B, IP_A, IP_B, 51544, 443, 0x02);
        CHECK(ethd_parse_frame(f.d, f.n, &fr));
        CHECK(ethd_classify(&fr, &ip) == ETHD_P_HTTPS && ip.ver == 4 && ip.dport == 443);
        eth_frame(&f, MAC_BC, MAC_A, 0x0806, &arp);
        CHECK(ethd_parse_frame(f.d, f.n, &fr));
        CHECK(ethd_classify(&fr, &ip) == ETHD_P_ARP && ip.ver == 0);
    }

    /* names */
    CHECK_STR(ethd_proto_name(ETHD_P_DHCP), "DHCP");
    CHECK_STR(ethd_proto_name(ETHD_P_LLDP), "LLDP");
    CHECK_STR(ethd_proto_name(ETHD_P_OTHER), "Other");
    CHECK_STR(ethd_proto_name(ETHD_P_MDNS), "mDNS");
    CHECK_STR(ethd_proto_name((ethd_proto_t)999), "Other");
    for (int p = 0; p < ETHD_P_COUNT; p++) {
        CHECK(ethd_proto_name((ethd_proto_t)p)[0] != '\0');
    }
}

/* ------------------------------------------------------------------ ARP */

static void test_arp(void)
{
    B p;
    ethd_arp_t a;
    build_arp(&p, 1, MAC_A, IP_A, MAC_BC, IP_B);
    CHECK(ethd_parse_arp(p.d, p.n, &a));
    CHECK(a.op == 1 && memcmp(a.sha, MAC_A, 6) == 0 && memcmp(a.spa, IP_A, 4) == 0);
    CHECK(memcmp(a.tha, MAC_BC, 6) == 0 && memcmp(a.tpa, IP_B, 4) == 0 && !a.gratuitous && !a.probe);

    build_arp(&p, 2, MAC_B, IP_B, MAC_A, IP_A);
    CHECK(ethd_parse_arp(p.d, p.n, &a) && a.op == 2 && !a.gratuitous && !a.probe);
    CHECK(memcmp(a.sha, MAC_B, 6) == 0 && memcmp(a.tpa, IP_A, 4) == 0);

    build_arp(&p, 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_A);     /* gratuitous request */
    CHECK(ethd_parse_arp(p.d, p.n, &a) && a.gratuitous && !a.probe);
    build_arp(&p, 2, MAC_A, IP_A, MAC_BC, IP_A);                    /* gratuitous reply */
    CHECK(ethd_parse_arp(p.d, p.n, &a) && a.gratuitous && a.op == 2);
    build_arp(&p, 1, MAC_A, IP_ZERO, (const uint8_t[6]){0}, IP_A);  /* RFC 5227 probe */
    CHECK(ethd_parse_arp(p.d, p.n, &a) && a.probe && !a.gratuitous);
    build_arp(&p, 2, MAC_A, IP_ZERO, MAC_B, IP_A);                  /* a reply from 0.0.0.0 is no probe */
    CHECK(ethd_parse_arp(p.d, p.n, &a) && !a.probe);

    build_arp(&p, 1, MAC_A, IP_A, MAC_BC, IP_B);
    for (size_t n = 0; n < p.n; n++) {
        uint8_t *c = dup_n(p.d, n);
        CHECK(!ethd_parse_arp(c, n, &a));
        free(c);
    }
    p.d[1] = 6;     /* hardware type 6 */
    CHECK(!ethd_parse_arp(p.d, p.n, &a));
    p.d[1] = 1;
    p.d[3] = 0x86;  /* protocol type 0x0886 */
    CHECK(!ethd_parse_arp(p.d, p.n, &a));
    p.d[3] = 0;
    p.d[7] = 3;     /* op 3: not request or reply */
    CHECK(!ethd_parse_arp(p.d, p.n, &a));
    p.d[7] = 1;
    p.d[5] = 16;    /* IPv6-sized protocol address */
    CHECK(!ethd_parse_arp(p.d, p.n, &a));
}

/* ------------------------------------------------------------------ DHCP */

static void test_dhcp(void)
{
    B p;
    ethd_dhcp_t d;
    const uint8_t srv[4] = {192, 168, 1, 1}, yi[4] = {192, 168, 1, 50};

    build_dhcp_discover(&p);
    CHECK(ethd_parse_dhcp(p.d, p.n, &d));
    CHECK(d.op == 1 && d.msg_type == ETHD_DHCP_DISCOVER && d.xid == 0xdeadbeef);
    CHECK(memcmp(d.chaddr, MAC_A, 6) == 0 && memcmp(d.yiaddr, IP_ZERO, 4) == 0);
    CHECK_STR(d.hostname, "tab5-lab");
    CHECK_STR(d.vendor_class, "Sentinel");
    CHECK(!d.has_server_id && !d.has_requested && !d.has_lease && d.n_dns == 0 && !d.has_relay_info);
    CHECK_STR(ethd_dhcp_type_name(d.msg_type), "Discover");

    build_dhcp_offer(&p, srv, yi, ETHD_DHCP_OFFER);
    CHECK(ethd_parse_dhcp(p.d, p.n, &d));
    CHECK(d.op == 2 && d.msg_type == ETHD_DHCP_OFFER && memcmp(d.yiaddr, yi, 4) == 0);
    CHECK(d.has_server_id && memcmp(d.server_id, srv, 4) == 0);
    CHECK(d.has_subnet && memcmp(d.subnet, "\xff\xff\xff\x00", 4) == 0);
    CHECK(d.has_router && memcmp(d.router, "\xc0\xa8\x01\x01", 4) == 0);    /* the first of two */
    CHECK(d.n_dns == 2 && memcmp(d.dns[0], "\x08\x08\x08\x08", 4) == 0 &&
          memcmp(d.dns[1], "\x01\x01\x01\x01", 4) == 0);                     /* the first two of three */
    CHECK(d.has_lease && d.lease_s == 86400);
    CHECK_STR(d.domain, "lab.example");
    CHECK_STR(ethd_dhcp_type_name(d.msg_type), "Offer");
    {   /* every prefix: false below the cookie, then true only where an option ends */
        for (size_t n = 0; n < p.n; n++) {
            uint8_t *c = dup_n(p.d, n);
            CHECK(ethd_parse_dhcp(c, n, &d) == (n >= 240 && at_bound(n)));
            free(c);
        }
    }

    build_dhcp_request(&p);
    CHECK(ethd_parse_dhcp(p.d, p.n, &d));
    CHECK(d.msg_type == ETHD_DHCP_REQUEST && d.has_requested && memcmp(d.requested_ip, yi, 4) == 0);
    CHECK(d.has_server_id && d.server_id[3] == 1 && d.has_relay_info);
    CHECK_STR(d.hostname, "tab5-lab");
    CHECK_STR(ethd_dhcp_type_name(d.msg_type), "Request");

    build_dhcp_offer(&p, srv, yi, ETHD_DHCP_ACK);
    CHECK(ethd_parse_dhcp(p.d, p.n, &d) && d.msg_type == ETHD_DHCP_ACK);
    CHECK_STR(ethd_dhcp_type_name(d.msg_type), "Ack");
    build_dhcp_offer(&p, srv, yi, ETHD_DHCP_NAK);
    CHECK(ethd_parse_dhcp(p.d, p.n, &d) && d.msg_type == ETHD_DHCP_NAK);

    /* plain BOOTP: no options at all */
    dhcp_begin(&p, 2, 7, MAC_A, yi);
    dhcp_end(&p);
    CHECK(ethd_parse_dhcp(p.d, p.n, &d) && d.msg_type == 0);
    CHECK_STR(ethd_dhcp_type_name(0), "BOOTP");
    CHECK_STR(ethd_dhcp_type_name(9), "?");
    CHECK_STR(ethd_dhcp_type_name(255), "?");
    CHECK_STR(ethd_dhcp_type_name(ETHD_DHCP_DECLINE), "Decline");
    CHECK_STR(ethd_dhcp_type_name(ETHD_DHCP_RELEASE), "Release");
    CHECK_STR(ethd_dhcp_type_name(ETHD_DHCP_INFORM), "Inform");

    /* strings from the wire: non-printable bytes, trailing NUL and spaces */
    dhcp_begin(&p, 1, 7, MAC_A, IP_ZERO);
    opt(&p, 12, "pc\x01x\x00\x00 ", 7);
    dhcp_end(&p);
    CHECK(ethd_parse_dhcp(p.d, p.n, &d));
    CHECK_STR(d.hostname, "pc.x");
    {   /* a 100-byte host name is cut at 63 characters */
        char longname[100];
        memset(longname, 'h', sizeof longname);
        dhcp_begin(&p, 1, 7, MAC_A, IP_ZERO);
        opt(&p, 12, longname, sizeof longname);
        dhcp_end(&p);
        CHECK(ethd_parse_dhcp(p.d, p.n, &d) && strlen(d.hostname) == 63);
    }

    /* malformed */
    build_dhcp_offer(&p, srv, yi, ETHD_DHCP_OFFER);
    p.d[239] ^= 1;
    CHECK(!ethd_parse_dhcp(p.d, p.n, &d));          /* bad cookie */
    p.d[239] ^= 1;
    p.d[0] = 3;
    CHECK(!ethd_parse_dhcp(p.d, p.n, &d));          /* op 3 */
    p.d[0] = 2;
    dhcp_begin(&p, 1, 7, MAC_A, IP_ZERO);
    b8(&p, 12);
    b8(&p, 20);
    bs(&p, "short");                                /* an option that runs past the end */
    CHECK(!ethd_parse_dhcp(p.d, p.n, &d));
    CHECK(!ethd_parse_dhcp(NULL, 300, &d));
}

/* ------------------------------------------------------------------ LLDP */

static void test_lldp(void)
{
    B p, f;
    ethd_lldp_t l;
    build_lldp_switch(&p);
    eth_frame(&f, MAC_LLDP, MAC_A, 0x88cc, &p);
    ethd_frame_t fr;
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(ethd_classify(&fr, NULL) == ETHD_P_LLDP);
    CHECK(ethd_parse_lldp(fr.payload, fr.payload_len, &l));
    CHECK(l.chassis_subtype == 4);
    CHECK_STR(l.chassis_id, "00:11:22:33:44:55");
    CHECK(l.port_subtype == 5);
    CHECK_STR(l.port_id, "Gi1/0/12");
    CHECK(l.ttl == 120);
    CHECK_STR(l.port_desc, "uplink to core");
    CHECK_STR(l.sys_name, "sw-core-1");
    CHECK_STR(l.sys_desc, "Cisco IOS Software, C3750E");
    CHECK(l.has_caps && l.caps == 0x0014 && l.caps_enabled == 0x0004);
    CHECK_STR(l.mgmt_addr, "10.0.0.2");
    CHECK(l.has_pvid && l.pvid == 10);
    CHECK(l.n_vlans == 2 && l.vlan_id[0] == 10 && l.vlan_id[1] == 20);
    CHECK_STR(l.vlan_name[0], "users");
    CHECK_STR(l.vlan_name[1], "voice");
    CHECK(l.has_macphy && l.autoneg_supported && l.autoneg_enabled && l.mau_type == 16);
    CHECK(l.has_power && l.power_pse && l.power_class == 4);
    CHECK(l.power_requested_dw == 600 && l.power_allocated_dw == 400);
    CHECK(l.has_max_frame && l.max_frame == 1522);
    CHECK(l.has_med_policy && l.med_app_type == 1 && l.med_tagged && l.med_vlan == 20 &&
          l.med_pcp == 5 && l.med_dscp == 46);
    CHECK(l.has_med_power && l.med_power_dw == 150 && l.med_power_prio == 2);

    /* every prefix of the TLV stream: false until the three mandatory TLVs are in, then true
       exactly where a TLV ends (the End TLV is optional on a cut capture) */
    size_t mand = g_bound[2];
    for (size_t n = 0; n < p.n; n++) {
        uint8_t *c = dup_n(p.d, n);
        bool want = n >= mand && at_bound(n);
        CHECK(ethd_parse_lldp(c, n, &l) == want);
        free(c);
    }
    CHECK(!ethd_parse_lldp(NULL, 100, &l));

    /* Ethernet padding after the End TLV is ignored */
    {
        B padded = p;
        bz(&padded, 20);
        CHECK(ethd_parse_lldp(padded.d, padded.n, &l) && l.ttl == 120);
    }

    /* other ID subtypes */
    {
        B q = {.n = 0}, v = {.n = 0};
        b8(&v, 5);          /* chassis: network address */
        b8(&v, 1);          /* IPv4 */
        bn(&v, "\xc0\x00\x02\x01", 4);
        lldp_tlv(&q, 1, v.d, v.n);
        v.n = 0;
        b8(&v, 3);          /* port: MAC */
        bn(&v, MAC_B, 6);
        lldp_tlv(&q, 2, v.d, v.n);
        v.n = 0;
        b16(&v, 0);         /* TTL 0: the neighbor is going away */
        lldp_tlv(&q, 3, v.d, v.n);
        v.n = 0;            /* management address: IPv6 */
        b8(&v, 17);
        b8(&v, 2);
        bn(&v, V6_G1, 16);
        b8(&v, 1);
        b32(&v, 0);
        b8(&v, 0);
        lldp_tlv(&q, 8, v.d, v.n);
        b16(&q, 0);
        CHECK(ethd_parse_lldp(q.d, q.n, &l));
        CHECK(l.chassis_subtype == 5 && l.port_subtype == 3 && l.ttl == 0);
        CHECK_STR(l.chassis_id, "192.0.2.1");
        CHECK_STR(l.port_id, "00:1a:2b:3c:4d:5e");
        CHECK_STR(l.mgmt_addr, "2001:db8::1");

        q.n = 0;            /* locally assigned chassis and port, a name with junk in it */
        lldp_str(&q, 1, 7, "rack-7");
        lldp_str(&q, 2, 7, "port-7");
        b16(&q, 0x0000 | (3u << 9) | 2);
        b16(&q, 30);
        lldp_tlv(&q, 5, "ab\x01" "c\x00\x00", 6);
        b16(&q, 0);
        CHECK(ethd_parse_lldp(q.d, q.n, &l));
        CHECK_STR(l.chassis_id, "rack-7");
        CHECK_STR(l.port_id, "port-7");
        CHECK(l.ttl == 30 && l.chassis_subtype == 7 && l.port_subtype == 7);
        CHECK_STR(l.sys_name, "ab.c");
    }
    /* a name longer than the field is cut, and more VLANs than slots are dropped */
    {
        B q = {.n = 0}, v = {.n = 0};
        char big[150];
        memset(big, 'n', sizeof big);
        lldp_mandatory(&q, MAC_A, "p1", 60);
        lldp_tlv(&q, 5, big, sizeof big);
        for (unsigned i = 0; i < 10; i++) {
            v.n = 0;
            b16(&v, 100 + i);
            b8(&v, 2);
            bs(&v, "vl");
            lldp_org(&q, 0x0080c2, 3, v.d, v.n);
        }
        b16(&q, 0);
        CHECK(ethd_parse_lldp(q.d, q.n, &l));
        CHECK(strlen(l.sys_name) == sizeof l.sys_name - 1);
        CHECK(l.n_vlans == ETHD_LLDP_MAX_VLANS && l.vlan_id[7] == 107);
    }
    /* mandatory TLVs missing, or a TLV that overruns the buffer */
    {
        B q = {.n = 0}, v = {.n = 0};
        b8(&v, 4);
        bn(&v, MAC_A, 6);
        lldp_tlv(&q, 1, v.d, v.n);
        lldp_str(&q, 2, 5, "x");
        b16(&q, 0);
        CHECK(!ethd_parse_lldp(q.d, q.n, &l));      /* no TTL */
        q.n = 0;
        lldp_str(&q, 2, 5, "x");
        v.n = 0;
        b16(&v, 20);
        lldp_tlv(&q, 3, v.d, v.n);
        CHECK(!ethd_parse_lldp(q.d, q.n, &l));      /* no chassis ID */
        q.n = 0;
        lldp_mandatory(&q, MAC_A, "x", 20);
        b16(&q, (5u << 9) | 40);
        bs(&q, "short");
        CHECK(!ethd_parse_lldp(q.d, q.n, &l));      /* a TLV longer than what is left */
    }

    /* capabilities text */
    char s[128];
    ethd_lldp_caps_str(0x0014, s, sizeof s);
    CHECK_STR(s, "Bridge, Router");
    ethd_lldp_caps_str(0, s, sizeof s);
    CHECK_STR(s, "");
    ethd_lldp_caps_str(0x0080, s, sizeof s);
    CHECK_STR(s, "Station");
    ethd_lldp_caps_str(0x0021, s, sizeof s);
    CHECK_STR(s, "Other, Telephone");
    ethd_lldp_caps_str(0x07ff, s, sizeof s);
    CHECK(strncmp(s, "Other, Repeater, Bridge, WLAN AP, Router, Telephone, DOCSIS, Station", 66) == 0);
    {
        char tiny[8];
        memset(tiny, 'X', sizeof tiny);
        ethd_lldp_caps_str(0x0014, tiny, 6);
        CHECK(strlen(tiny) <= 5 && tiny[6] == 'X');
        memset(tiny, 'X', sizeof tiny);
        ethd_lldp_caps_str(0x0014, tiny, 1);
        CHECK(tiny[0] == '\0' && tiny[1] == 'X');
    }
}

/* ------------------------------------------------------------------ CDP */

static void test_cdp(void)
{
    B p, f;
    ethd_cdp_t c;
    build_cdp(&p);
    eth_llc(&f, MAC_CDP, MAC_A, 0xaa, 0xaa, true, 0x00000c, 0x2000, &p);
    ethd_frame_t fr;
    CHECK(ethd_parse_frame(f.d, f.n, &fr));
    CHECK(ethd_classify(&fr, NULL) == ETHD_P_CDP);
    CHECK(ethd_parse_cdp(fr.payload, fr.payload_len, &c));
    CHECK(c.version == 2 && c.ttl == 180);
    CHECK_STR(c.device_id, "sw-access-3.lab");
    CHECK_STR(c.port_id, "GigabitEthernet1/0/7");
    CHECK_STR(c.platform, "cisco WS-C2960-24TT-L");
    CHECK_STR(c.software, "Cisco IOS Software, C2960 Software, Version 15.0(2)SE11");
    CHECK_STR(c.vtp_domain, "LAB");
    CHECK_STR(c.sys_name, "sw-access-3");
    CHECK(c.caps == 0x28);
    CHECK(c.has_native_vlan && c.native_vlan == 10);
    CHECK(c.has_voice_vlan && c.voice_vlan == 20);
    CHECK_STR(c.addr, "10.0.0.9");
    CHECK_STR(c.mgmt_addr, "10.0.0.10");
    CHECK(c.has_duplex && c.full_duplex);
    CHECK(c.has_power && c.power_mw == 6300);

    for (size_t n = 0; n < p.n; n++) {
        uint8_t *cp = dup_n(p.d, n);
        bool want = n >= g_bound[0] && at_bound(n);
        CHECK(ethd_parse_cdp(cp, n, &c) == want);
        free(cp);
    }
    p.d[0] = 3;
    CHECK(!ethd_parse_cdp(p.d, p.n, &c));
    p.d[0] = 1;     /* version 1 is accepted */
    CHECK(ethd_parse_cdp(p.d, p.n, &c) && c.version == 1);
    CHECK(!ethd_parse_cdp(NULL, 50, &c));

    /* a TLV length below 4 is malformed */
    {
        B q = {.n = 0};
        b8(&q, 2);
        b8(&q, 180);
        b16(&q, 0);
        b16(&q, 1);
        b16(&q, 2);
        CHECK(!ethd_parse_cdp(q.d, q.n, &c));
    }
    /* half duplex, and no Device ID is not a CDP announcement */
    {
        B q = {.n = 0};
        b8(&q, 2);
        b8(&q, 180);
        b16(&q, 0);
        cdp_tlv(&q, 0x000b, "\x00", 1);
        CHECK(!ethd_parse_cdp(q.d, q.n, &c));
        cdp_tlv(&q, 0x0001, "x", 1);
        CHECK(ethd_parse_cdp(q.d, q.n, &c) && c.has_duplex && !c.full_duplex);
    }

    char s[128];
    ethd_cdp_caps_str(0x28, s, sizeof s);
    CHECK_STR(s, "Switch, IGMP");
    ethd_cdp_caps_str(0x89, s, sizeof s);
    CHECK_STR(s, "Router, Switch, Phone");
    ethd_cdp_caps_str(0, s, sizeof s);
    CHECK_STR(s, "");
    ethd_cdp_caps_str(0xff, s, sizeof s);
    CHECK_STR(s, "Router, TB Bridge, SR Bridge, Switch, Host, IGMP, Repeater, Phone");
}

/* ------------------------------------------------------------------ STP */

static void test_stp(void)
{
    B p, f;
    ethd_stp_t s;
    ethd_frame_t fr;
    build_bpdu(&p, 0, 0, ROOT1, 19, BR1);
    CHECK(p.n == 35);
    stp_frame(&f, &p);
    CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_classify(&fr, NULL) == ETHD_P_STP);
    CHECK(ethd_parse_stp(fr.payload, fr.payload_len, fr.snap, &s));
    CHECK(s.version == 0 && s.bpdu_type == 0 && s.flags == 0 && !s.tc && !s.pvst && s.pvst_vlan == 0);
    CHECK(memcmp(s.root_id, ROOT1, 8) == 0 && s.root_cost == 19 && memcmp(s.bridge_id, BR1, 8) == 0);
    CHECK(s.port_id == 0x8001 && s.msg_age == 0x0100 && s.max_age == 0x1400 && s.hello == 0x0200 &&
          s.fwd_delay == 0x0f00);
    for (size_t n = 0; n < p.n; n++) {
        uint8_t *c = dup_n(p.d, n);
        CHECK(!ethd_parse_stp(c, n, false, &s));
        free(c);
    }
    build_bpdu(&p, 0, 1, ROOT1, 19, BR1);       /* topology change flag in a config BPDU */
    CHECK(ethd_parse_stp(p.d, p.n, false, &s) && s.tc && s.flags == 1);

    /* RSTP, with the TC flag and the port role/state bits */
    build_bpdu(&p, 2, 0x3d, ROOT2, 4, BR1);
    CHECK(p.n == 36);
    CHECK(ethd_parse_stp(p.d, p.n, false, &s));
    CHECK(s.version == 2 && s.bpdu_type == 0x02 && s.flags == 0x3d && s.tc);
    CHECK(memcmp(s.root_id, ROOT2, 8) == 0 && s.root_cost == 4);
    for (size_t n = 0; n < p.n; n++) {
        uint8_t *c = dup_n(p.d, n);
        CHECK(!ethd_parse_stp(c, n, false, &s));
        free(c);
    }
    build_bpdu(&p, 2, 0x3c, ROOT2, 4, BR1);
    CHECK(ethd_parse_stp(p.d, p.n, false, &s) && !s.tc);

    /* TCN */
    B tcn = {.n = 0};
    b16(&tcn, 0);
    b8(&tcn, 0);
    b8(&tcn, 0x80);
    CHECK(ethd_parse_stp(tcn.d, tcn.n, false, &s) && s.bpdu_type == 0x80 && s.tc);
    for (size_t n = 0; n < tcn.n; n++) {
        uint8_t *c = dup_n(tcn.d, n);
        CHECK(!ethd_parse_stp(c, n, false, &s));
        free(c);
    }
    tcn.d[3] = 0x44;
    CHECK(!ethd_parse_stp(tcn.d, tcn.n, false, &s));    /* unknown BPDU type */
    tcn.d[3] = 0x80;
    tcn.d[1] = 1;
    CHECK(!ethd_parse_stp(tcn.d, tcn.n, false, &s));    /* protocol ID is not 0 */

    /* PVST+: the SNAP header 00000c/010b, the originating VLAN TLV after the BPDU */
    pvst_frame(&f, 10, ROOT2);
    CHECK(ethd_parse_frame(f.d, f.n, &fr) && ethd_classify(&fr, NULL) == ETHD_P_STP && fr.snap);
    CHECK(ethd_parse_stp(fr.payload, fr.payload_len, fr.snap, &s));
    CHECK(s.pvst && s.pvst_vlan == 10 && memcmp(s.root_id, ROOT2, 8) == 0);
    for (size_t n = 0; n < fr.payload_len; n++) {
        uint8_t *c = dup_n(fr.payload, n);
        bool ok = ethd_parse_stp(c, n, true, &s);
        CHECK(ok == (n >= 35));
        if (ok) {
            CHECK(s.pvst_vlan == 0);        /* the TLV is only taken when all of it is there */
        }
        free(c);
    }
    /* the same bytes read as plain STP: no PVST+ TLV is looked for */
    CHECK(ethd_parse_stp(fr.payload, fr.payload_len, false, &s) && !s.pvst && s.pvst_vlan == 0);

    char b[40];
    ethd_bridge_id_str(ROOT1, b, sizeof b);
    CHECK_STR(b, "32768/00:11:22:33:44:55");
    ethd_bridge_id_str(ROOT2, b, sizeof b);
    CHECK_STR(b, "4096/00:1a:2b:3c:4d:5e");
    ethd_bridge_id_str(BR1, b, sizeof b);
    CHECK_STR(b, "32769/02:aa:bb:cc:dd:ee");
    {
        char tiny[10];
        memset(tiny, 'X', sizeof tiny);
        ethd_bridge_id_str(ROOT1, tiny, 8);
        CHECK(strlen(tiny) == 7 && tiny[8] == 'X');
    }
}

/* ------------------------------------------------------------------ router advertisements */

static void test_ra(void)
{
    B p;
    ethd_ra_t ra;
    build_ra(&p);
    CHECK(p.n == 88);
    CHECK(ethd_parse_ra(p.d, p.n, &ra));
    CHECK(ra.hop_limit == 64 && ra.managed && ra.other && ra.router_lifetime_s == 1800);
    CHECK(ra.has_src_mac && memcmp(ra.src_mac, MAC_B, 6) == 0);
    CHECK(ra.has_prefix && ra.prefix_len == 64 && memcmp(ra.prefix, "\x20\x01\x0d\xb8\x00\x01", 6) == 0);
    CHECK(ra.has_mtu && ra.mtu == 1480);
    CHECK(ra.has_rdnss && ra.rdnss[0] == 0x20 && ra.rdnss[15] == 0x53);
    for (size_t n = 0; n < p.n; n++) {
        uint8_t *c = dup_n(p.d, n);
        bool want = n == 16 || n == 24 || n == 32 || n == 64;
        CHECK(ethd_parse_ra(c, n, &ra) == want);
        free(c);
    }
    p.n = 16;
    p.d[5] = 0;
    CHECK(ethd_parse_ra(p.d, p.n, &ra) && !ra.managed && !ra.other && !ra.has_prefix && !ra.has_mtu &&
          !ra.has_rdnss && !ra.has_src_mac);
    build_ra(&p);
    p.d[17] = 0;        /* an option of length 0 would loop forever */
    CHECK(!ethd_parse_ra(p.d, p.n, &ra));
    build_ra(&p);
    p.d[0] = 135;
    CHECK(!ethd_parse_ra(p.d, p.n, &ra));
}

/* ------------------------------------------------------------------ text */

static void ip6g(uint8_t out[16], uint16_t a, uint16_t b, uint16_t c, uint16_t d, uint16_t e, uint16_t f,
                 uint16_t g, uint16_t h)
{
    const uint16_t v[8] = {a, b, c, d, e, f, g, h};
    for (int i = 0; i < 8; i++) {
        out[2 * i] = (uint8_t)(v[i] >> 8);
        out[2 * i + 1] = (uint8_t)v[i];
    }
}

static void test_text(void)
{
    char s[64];
    uint8_t a[16];

    ethd_mac_str(MAC_A, s);
    CHECK_STR(s, "00:11:22:33:44:55");
    ethd_mac_str((const uint8_t[]){0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff}, s);
    CHECK_STR(s, "aa:bb:cc:dd:ee:ff");
    ethd_ip4_str(IP_ZERO, s);
    CHECK_STR(s, "0.0.0.0");
    ethd_ip4_str(IP_BC, s);
    CHECK_STR(s, "255.255.255.255");
    ethd_ip4_str((const uint8_t[]){192, 168, 100, 7}, s);
    CHECK_STR(s, "192.168.100.7");
    ethd_ip4_str((const uint8_t[]){10, 0, 10, 100}, s);
    CHECK_STR(s, "10.0.10.100");

    ip6g(a, 0x2001, 0x0db8, 0, 0, 1, 0, 0, 1);      /* two runs of two: the first is compressed */
    ethd_ip6_str(a, s);
    CHECK_STR(s, "2001:db8::1:0:0:1");
    ip6g(a, 0x2001, 0x0db8, 0, 0, 0, 0, 0, 1);      /* leading zeros dropped, one run */
    ethd_ip6_str(a, s);
    CHECK_STR(s, "2001:db8::1");
    ip6g(a, 0, 0, 0, 0, 0, 0, 0, 0);
    ethd_ip6_str(a, s);
    CHECK_STR(s, "::");
    ip6g(a, 0, 0, 0, 0, 0, 0, 0, 1);
    ethd_ip6_str(a, s);
    CHECK_STR(s, "::1");
    ip6g(a, 0x2001, 0x0db8, 0, 1, 1, 1, 1, 1);      /* a single zero group stays */
    ethd_ip6_str(a, s);
    CHECK_STR(s, "2001:db8:0:1:1:1:1:1");
    ip6g(a, 1, 0, 0, 2, 0, 0, 0, 3);                /* the longest run wins */
    ethd_ip6_str(a, s);
    CHECK_STR(s, "1:0:0:2::3");
    ip6g(a, 1, 0, 0, 0, 2, 0, 0, 0);                /* equal runs: the first */
    ethd_ip6_str(a, s);
    CHECK_STR(s, "1::2:0:0:0");
    ip6g(a, 0, 0, 1, 0, 0, 0, 0, 0);
    ethd_ip6_str(a, s);
    CHECK_STR(s, "0:0:1::");
    ip6g(a, 0x2001, 0x0db8, 0, 0, 0, 0, 0, 0);
    ethd_ip6_str(a, s);
    CHECK_STR(s, "2001:db8::");
    ip6g(a, 0xfe80, 0, 0, 0, 0x0211, 0x22ff, 0xfe33, 0x4455);
    ethd_ip6_str(a, s);
    CHECK_STR(s, "fe80::211:22ff:fe33:4455");
    ip6g(a, 1, 2, 3, 4, 5, 6, 7, 8);
    ethd_ip6_str(a, s);
    CHECK_STR(s, "1:2:3:4:5:6:7:8");
    ip6g(a, 0, 0, 0, 0, 0, 0xffff, 0xc000, 0x0204);  /* IPv4-mapped, printed in hex form */
    ethd_ip6_str(a, s);
    CHECK_STR(s, "::ffff:c000:204");
    ip6g(a, 0xabcd, 0xef01, 0x2345, 0x6789, 0xabcd, 0xef01, 0x2345, 0x6789);
    ethd_ip6_str(a, s);
    CHECK_STR(s, "abcd:ef01:2345:6789:abcd:ef01:2345:6789");
    ip6g(a, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff);
    {
        char exact[40];
        ethd_ip6_str(a, exact);
        CHECK(strlen(exact) == 39);
    }
    ip6g(a, 0x0001, 0x0010, 0x0100, 0x1000, 0, 0, 0, 0);
    ethd_ip6_str(a, s);
    CHECK_STR(s, "1:10:100:1000::");
    ethd_ip6_str(V6_LL1, s);
    CHECK_STR(s, "fe80::1");
}

static void test_summary(void)
{
    B f, p, pl = {.n = 0}, none = {.n = 0};
    char s[200];
    const uint8_t srv[4] = {192, 168, 1, 1}, yi[4] = {192, 168, 1, 50};
    bs(&pl, "x");

    build_lldp_switch(&p);
    eth_frame(&f, MAC_LLDP, MAC_A, 0x88cc, &p);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "LLDP sw-core-1 port Gi1/0/12 VLAN 10");

    {   /* DHCP offer in UDP/IPv4 from the server */
        B d;
        build_dhcp_offer(&d, srv, yi, ETHD_DHCP_OFFER);
        f_udp4(&f, MAC_B, MAC_BC, srv, IP_BC, 67, 68, &d);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "DHCP Offer 192.168.1.50 from 192.168.1.1");
        build_dhcp_offer(&d, srv, yi, ETHD_DHCP_NAK);
        f_udp4(&f, MAC_B, MAC_BC, srv, IP_BC, 67, 68, &d);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "DHCP Nak from 192.168.1.1");
        build_dhcp_discover(&d);
        f_udp4(&f, MAC_A, MAC_BC, IP_ZERO, IP_BC, 68, 67, &d);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "DHCP Discover from 00:11:22:33:44:55 (tab5-lab)");
        build_dhcp_request(&d);
        f_udp4(&f, MAC_A, MAC_BC, IP_ZERO, IP_BC, 68, 67, &d);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "DHCP Request 192.168.1.50 from 00:11:22:33:44:55 (tab5-lab)");
        f_udp4(&f, MAC_A, MAC_BC, IP_ZERO, IP_BC, 68, 67, &pl);    /* not a DHCP packet */
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "DHCP (malformed)");
    }

    arp_frame(&f, 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_B);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "ARP who has 10.0.0.1? tell 10.0.0.5");
    arp_frame(&f, 2, MAC_B, IP_B, MAC_A, IP_A);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "ARP 10.0.0.1 is at 00:1a:2b:3c:4d:5e");
    arp_frame(&f, 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_A);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "ARP gratuitous 10.0.0.5 is at 00:11:22:33:44:55");
    arp_frame(&f, 1, MAC_A, IP_ZERO, (const uint8_t[6]){0}, IP_A);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "ARP probe for 10.0.0.5");

    f_tcp4(&f, MAC_A, MAC_B, IP_A, IP_B, 51544, 443, 0x02);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "TCP 10.0.0.5:51544 > 10.0.0.1:443 [S]");
    f_tcp4(&f, MAC_A, MAC_B, IP_A, IP_B, 51544, 443, 0x00);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "TCP 10.0.0.5:51544 > 10.0.0.1:443 [none]");
    f_tcp6(&f, MAC_A, MAC_B, V6_G1, V6_LL1, 443, 51544, 0x12);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "TCP [2001:db8::1]:443 > [fe80::1]:51544 [SA]");
    f_udp4(&f, MAC_A, MAC_B, IP_A, IP_B, 40000, 53, &pl);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "DNS 10.0.0.5:40000 > 10.0.0.1:53");
    f_udp4(&f, MAC_A, MAC_B, IP_A, IP_B, 40000, 41000, &pl);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "UDP 10.0.0.5:40000 > 10.0.0.1:41000");
    f_udp4(&f, MAC_A, MAC_MDNS, IP_A, IP_MDNS, 5353, 5353, &pl);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "mDNS 10.0.0.5:5353 > 224.0.0.251:5353");
    f_icmp4(&f, MAC_A, MAC_B, IP_A, IP_B, 8, 0);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "ICMP echo request 10.0.0.5 > 10.0.0.1");
    f_icmp4(&f, MAC_A, MAC_B, IP_A, IP_B, 42, 7);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "ICMP type 42 code 7 10.0.0.5 > 10.0.0.1");
    {
        B ipp, raw = {.n = 0};
        bs(&raw, "fragment-data");
        ip4_pkt(&ipp, 17, IP_A, IP_B, &raw, 0x00b9);
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &ipp);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "IPv4 fragment proto 17 10.0.0.5 > 10.0.0.1");
        ip4_pkt(&ipp, 47, IP_A, IP_B, &raw, 0);
        eth_frame(&f, MAC_B, MAC_A, 0x0800, &ipp);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "IPv4 proto 47 10.0.0.5 > 10.0.0.1");
    }
    {   /* neighbor discovery: a solicitation for 2001:db8::1, then a router advertisement */
        B body = {.n = 0};
        b32(&body, 0);
        bn(&body, V6_G1, 16);
        f_icmp6(&f, MAC_A, MAC_V6ALL, V6_LL2, V6_ALL, 135, &body);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "NDP who has 2001:db8::1? tell fe80::2");
        B ra;
        build_ra(&ra);
        f.n = 0;
        B ipp;
        ip6_pkt(&ipp, 58, V6_LL1, V6_ALL, &ra);
        eth_frame(&f, MAC_V6ALL, MAC_B, 0x86dd, &ipp);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "NDP router advertisement fe80::1 prefix 2001:db8:1::/64 lifetime 1800s");
        f_icmp6(&f, MAC_A, MAC_V6ALL, V6_LL2, V6_ALL, 128, &none);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "ICMPv6 echo request fe80::2 > ff02::1");
    }

    {
        B bp;
        build_bpdu(&bp, 0, 0, ROOT1, 19, BR1);
        stp_frame(&f, &bp);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "STP root 32768/00:11:22:33:44:55 cost 19");
        build_bpdu(&bp, 2, 1, ROOT1, 19, BR1);
        stp_frame(&f, &bp);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "RSTP root 32768/00:11:22:33:44:55 cost 19 [TC]");
        bp.n = 0;
        b16(&bp, 0);
        b8(&bp, 0);
        b8(&bp, 0x80);
        stp_frame(&f, &bp);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "STP topology change notice");
        pvst_frame(&f, 10, ROOT2);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "PVST+ VLAN 10 root 4096/00:1a:2b:3c:4d:5e cost 4");
    }
    {
        B c;
        build_cdp(&c);
        eth_llc(&f, MAC_CDP, MAC_A, 0xaa, 0xaa, true, 0x00000c, 0x2000, &c);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "CDP sw-access-3.lab port GigabitEthernet1/0/7 VLAN 10");
    }
    eth_frame(&f, MAC_B, MAC_A, 0x88b5, &pl);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "Ethertype 0x88b5 00:11:22:33:44:55 > 00:1a:2b:3c:4d:5e");
    eth_llc(&f, MAC_B, MAC_A, 0xe0, 0xe0, false, 0, 0, &pl);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "LLC DSAP 0xe0 SSAP 0xe0 00:11:22:33:44:55 > 00:1a:2b:3c:4d:5e");
    {
        B lacp = {.n = 0};
        b8(&lacp, 1);
        eth_frame(&f, MAC_LACP, MAC_A, 0x8809, &lacp);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "LACP 00:11:22:33:44:55");
        B eap = {.n = 0};
        b8(&eap, 2);
        b8(&eap, 1);
        b16(&eap, 0);
        eth_frame(&f, MAC_LACP, MAC_A, 0x888e, &eap);
        sum_str(&f, s, sizeof s);
        CHECK_STR(s, "EAPOL start");
    }

    /* broken input */
    ethd_summary((const uint8_t[]){1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, 10, s, sizeof s);
    CHECK_STR(s, "Runt frame, 10 bytes");
    ethd_summary(NULL, 0, s, sizeof s);
    CHECK_STR(s, "Runt frame, 0 bytes");
    f.n = 0;
    eth_hdr(&f, MAC_B, MAC_A);
    b16(&f, 0x8100);
    b16(&f, 5);
    CHECK(f.n == 16);
    ethd_summary(f.d, f.n, s, sizeof s);
    CHECK_STR(s, "Malformed frame, 16 bytes");
    eth_frame(&f, MAC_LLDP, MAC_A, 0x88cc, &pl);
    sum_str(&f, s, sizeof s);
    CHECK_STR(s, "LLDP (malformed)");
    ethd_summary(f.d, f.n, s, 0);    /* n == 0 writes nothing and does not crash */
}

/* Never overflows, whatever the buffer size, and always ends in a NUL. */
static void check_summary_bounds(const uint8_t *frame, size_t len)
{
    static const size_t sizes[] = {1, 2, 3, 8, 17, 40, 100, 200};
    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        size_t n = sizes[k];
        char *o = malloc(n + 8);
        if (!o) {
            abort();
        }
        memset(o, 0x5a, n + 8);
        ethd_summary(frame, len, o, n);
        bool term = false;
        for (size_t i = 0; i < n; i++) {
            if (o[i] == '\0') {
                term = true;
                break;
            }
        }
        CHECK(term);
        for (size_t i = n; i < n + 8; i++) {
            CHECK(o[i] == 0x5a);
        }
        free(o);
    }
}

static uint32_t rng_state = 2463534242u;
static uint32_t rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

/* Prefixes of every kind of frame, and random bytes behind every ethertype, through every
   parser, on exactly sized heap blocks. */
static void test_robust(void)
{
    B frames[16];
    int nf = 0;
    B p, pl = {.n = 0};
    bs(&pl, "x");
    build_lldp_switch(&p);
    eth_frame(&frames[nf++], MAC_LLDP, MAC_A, 0x88cc, &p);
    build_cdp(&p);
    eth_llc(&frames[nf++], MAC_CDP, MAC_A, 0xaa, 0xaa, true, 0x00000c, 0x2000, &p);
    build_dhcp_offer(&p, (const uint8_t[]){192, 168, 1, 1}, (const uint8_t[]){192, 168, 1, 50}, 2);
    f_udp4(&frames[nf++], MAC_B, MAC_BC, (const uint8_t[]){192, 168, 1, 1}, IP_BC, 67, 68, &p);
    arp_frame(&frames[nf++], 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_B);
    pvst_frame(&frames[nf++], 10, ROOT2);
    build_ra(&p);
    {
        B ipp;
        ip6_pkt(&ipp, 58, V6_LL1, V6_ALL, &p);
        eth_frame(&frames[nf++], MAC_V6ALL, MAC_B, 0x86dd, &ipp);
    }
    f_tcp6(&frames[nf++], MAC_A, MAC_B, V6_G1, V6_LL1, 443, 51544, 0x12);
    f_tcp4(&frames[nf++], MAC_A, MAC_B, IP_A, IP_B, 51544, 443, 0x02);
    eth_frame_vlan(&frames[nf++], MAC_B, MAC_A, 5, 0x88b5, &pl);

    ethd_stats_t *st = ethd_stats_create();
    CHECK(st != NULL);
    for (int i = 0; i < nf; i++) {
        for (size_t n = 0; n <= frames[i].n; n++) {
            uint8_t *c = dup_n(frames[i].d, n);
            check_summary_bounds(c, n);
            ethd_stats_feed(st, 0, c, n, (int64_t)n * 1000);
            ethd_frame_t fr;
            if (ethd_parse_frame(c, n, &fr)) {
                ethd_proto_t pr = ethd_classify(&fr, NULL);
                CHECK((int)pr >= 0 && pr < ETHD_P_COUNT);
            }
            free(c);
        }
    }
    for (int round = 0; round < 3000; round++) {
        static const unsigned ets[] = {0x0800, 0x86dd, 0x0806, 0x88cc, 0x8809, 0x888e, 0x8100, 0x88a8, 0x0030};
        size_t len = rnd() % 180;
        uint8_t *c = malloc(len ? len : 1);
        if (!c) {
            abort();
        }
        for (size_t i = 0; i < len; i++) {
            c[i] = (uint8_t)rnd();
        }
        if (len >= 14) {
            unsigned et = ets[rnd() % (sizeof ets / sizeof ets[0])];
            c[12] = (uint8_t)(et >> 8);
            c[13] = (uint8_t)et;
            if (et == 0x0800 && len >= 15) {
                c[14] = (uint8_t)(0x40 | (rnd() % 16));
            }
            if (et == 0x86dd && len >= 15) {
                c[14] = 0x60 | (c[14] & 15);
            }
            if (len >= 24 && (rnd() & 1)) {
                c[20] = 17;     /* often UDP/TCP in IPv4, hop-by-hop or 6 in IPv6 */
            }
        }
        ethd_frame_t fr;
        ethd_ip_t ip;
        if (ethd_parse_frame(c, len, &fr)) {
            ethd_classify(&fr, &ip);
            ethd_parse_ip(&fr, &ip);
        }
        check_summary_bounds(c, len);
        ethd_stats_feed(st, (int)(rnd() & 1), c, len, 1000000 + round);
        /* the payload parsers on raw bytes too */
        ethd_lldp_t l;
        ethd_cdp_t cd;
        ethd_stp_t sp;
        ethd_dhcp_t dh;
        ethd_arp_t ar;
        ethd_ra_t ra;
        (void)ethd_parse_lldp(c, len, &l);
        (void)ethd_parse_cdp(c, len, &cd);
        (void)ethd_parse_stp(c, len, round & 1, &sp);
        (void)ethd_parse_dhcp(c, len, &dh);
        (void)ethd_parse_arp(c, len, &ar);
        (void)ethd_parse_ra(c, len, &ra);
        free(c);
    }
    ethd_stats_destroy(st);
}

/* ------------------------------------------------------------------ statistics */

#define SEC(x) ((int64_t)(x) * 1000000)

static bool near_d(double a, double b)
{
    double d = a - b;
    return (d < 0 ? -d : d) < 1e-9;
}

static void sfeed(ethd_stats_t *s, int dir, const B *f, int64_t t)
{
    ethd_stats_feed(s, dir, f->d, f->n, t);
}

static int count_ev(const ethd_stats_t *s, ethd_ev_type_t type)
{
    ethd_event_t ev[64];
    uint32_t last;
    int n = ethd_stats_events(s, 0, ev, 64, &last);
    int c = 0;
    for (int i = 0; i < n; i++) {
        if (ev[i].type == type) {
            c++;
        }
    }
    return c;
}

/* The k-th event of a type, oldest first; false if there are fewer. */
static bool nth_ev(const ethd_stats_t *s, ethd_ev_type_t type, int k, ethd_event_t *out)
{
    ethd_event_t ev[64];
    uint32_t last;
    int n = ethd_stats_events(s, 0, ev, 64, &last);
    for (int i = 0; i < n; i++) {
        if (ev[i].type == type && k-- == 0) {
            *out = ev[i];
            return true;
        }
    }
    return false;
}

static void pad_to(B *f, size_t n)
{
    if (f->n < n) {
        bz(f, n - f->n);
    }
}

static void dhcp_srv_frame(B *f, const uint8_t srv[4], const uint8_t smac[6], const uint8_t yi[4],
                           unsigned type)
{
    B d;
    build_dhcp_offer(&d, srv, yi, type);
    f_udp4(f, smac, MAC_BC, srv, IP_BC, 67, 68, &d);
}

static void test_stats_counts(void)
{
    ethd_stats_t *s = ethd_stats_create();
    CHECK(s != NULL);
    B tcp, arp, lldp, tagged, p, pl = {.n = 0};
    bs(&pl, "x");
    f_tcp4(&tcp, MAC_A, MAC_B, IP_A, IP_B, 51544, 443, 0x02);
    arp_frame(&arp, 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_B);
    build_lldp_switch(&p);
    eth_frame(&lldp, MAC_LLDP, MAC_A, 0x88cc, &p);
    eth_frame_vlan(&tagged, MAC_B, MAC_A, 42, 0x88b5, &pl);

    uint64_t bytes = 0;
    for (int i = 0; i < 3; i++) {
        sfeed(s, 0, &tcp, SEC(1) + i);
        bytes += tcp.n;
    }
    for (int i = 0; i < 2; i++) {
        sfeed(s, 0, &arp, SEC(1) + 10 + i);
        bytes += arp.n;
    }
    sfeed(s, 0, &lldp, SEC(1) + 20);
    bytes += lldp.n;
    sfeed(s, 0, &tagged, SEC(1) + 30);
    bytes += tagged.n;
    ethd_stats_feed(s, 0, tcp.d, 10, SEC(1) + 40);      /* a runt */
    bytes += 10;
    sfeed(s, 1, &tcp, SEC(1) + 50);
    sfeed(s, 1, &arp, SEC(1) + 60);

    ethd_dir_stats_t d0, d1, dx;
    ethd_stats_dir(s, 0, &d0);
    ethd_stats_dir(s, 1, &d1);
    CHECK(d0.frames == 8 && d0.bytes == bytes);
    CHECK(d0.bcast == 2 && d0.mcast == 3 && d0.runts == 1 && d0.tagged == 1);
    CHECK(d0.proto[ETHD_P_HTTPS] == 3 && d0.proto[ETHD_P_ARP] == 2 && d0.proto[ETHD_P_LLDP] == 1);
    CHECK(d0.proto[ETHD_P_OTHER] == 2);     /* the tagged 0x88b5 frame and the runt */
    CHECK(d1.frames == 2 && d1.bytes == tcp.n + arp.n && d1.bcast == 1 && d1.runts == 0);
    CHECK(d1.proto[ETHD_P_HTTPS] == 1 && d1.proto[ETHD_P_ARP] == 1);
    uint64_t sum = 0;
    for (int i = 0; i < ETHD_P_COUNT; i++) {
        sum += d0.proto[i];
    }
    CHECK(sum == d0.frames);
    ethd_stats_dir(s, 2, &dx);          /* a direction that does not exist reads as zeros */
    CHECK(dx.frames == 0);
    ethd_stats_feed(s, 5, tcp.d, tcp.n, SEC(2));    /* and is ignored */
    ethd_stats_dir(s, 0, &d0);
    CHECK(d0.frames == 8);

    /* reset clears everything */
    ethd_stats_reset(s);
    ethd_stats_dir(s, 0, &d0);
    ethd_talker_t tk[4];
    CHECK(d0.frames == 0 && d0.bytes == 0 && ethd_stats_talkers(s, tk, 4) == 0);
    CHECK(count_ev(s, ETHD_EV_VLAN) == 0);
    sfeed(s, 0, &tagged, SEC(5));
    ethd_event_t ev;
    CHECK(nth_ev(s, ETHD_EV_VLAN, 0, &ev) && ev.seq == 1);
    ethd_stats_destroy(s);
    ethd_stats_destroy(NULL);
}

static void test_stats_rates(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B tcp, arp, none = {.n = 0};
    f_tcp4(&tcp, MAC_A, MAC_B, IP_A, IP_B, 51544, 80, 0x10);
    arp_frame(&arp, 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_B);
    (void)none;
    ethd_dir_stats_t d;
    int64_t t0 = SEC(100);
    for (int i = 0; i < 10; i++) {
        sfeed(s, 0, &tcp, t0 + i * 50000);
    }
    for (int i = 0; i < 4; i++) {
        sfeed(s, 0, &arp, t0 + 500000 + i * 1000);
    }
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.fps, 0) && near_d(d.mbps, 0));       /* no full second yet */
    sfeed(s, 0, &tcp, SEC(101) + 1);
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.fps, 14));
    CHECK(near_d(d.mbps, (double)(10 * tcp.n + 4 * arp.n) * 8.0 / 1e6));
    CHECK(near_d(d.bcast_fps, 4));
    CHECK(near_d(d.peak_fps, 14) && near_d(d.peak_mbps, d.mbps));
    sfeed(s, 0, &tcp, SEC(101) + 500000);
    sfeed(s, 0, &tcp, SEC(101) + 999999);
    sfeed(s, 0, &tcp, SEC(102));
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.fps, 3) && near_d(d.bcast_fps, 0) && near_d(d.peak_fps, 14));
    CHECK(near_d(d.mbps, 3.0 * (double)tcp.n * 8.0 / 1e6) && d.peak_mbps > d.mbps);
    sfeed(s, 0, &tcp, SEC(110));                        /* seconds 103 to 109 saw nothing */
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.fps, 0) && near_d(d.mbps, 0) && near_d(d.peak_fps, 14));
    for (int i = 0; i < 4; i++) {
        sfeed(s, 0, &tcp, SEC(110) + 100 * (i + 1));
    }
    ethd_stats_tick(s, SEC(111) + 5);                   /* closes second 110: five frames */
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.fps, 5));
    ethd_stats_tick(s, SEC(113));
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.fps, 0));
    /* a clock that steps back inside the second does not close it */
    sfeed(s, 0, &tcp, SEC(120) + 500000);
    sfeed(s, 0, &tcp, SEC(120) + 400000);
    sfeed(s, 0, &tcp, SEC(121));
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.fps, 2));
    /* the other direction keeps its own seconds */
    ethd_dir_stats_t d1;
    ethd_stats_dir(s, 1, &d1);
    CHECK(d1.frames == 0 && near_d(d1.fps, 0));
    ethd_stats_destroy(s);
}

static void test_stats_storm(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B arp, tcp;
    arp_frame(&arp, 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_B);
    f_tcp4(&tcp, MAC_A, MAC_B, IP_A, IP_B, 1, 2, 0x10);
    ethd_dir_stats_t d;
    ethd_event_t ev;
    for (int i = 0; i < 1001; i++) {
        sfeed(s, 0, &arp, SEC(5) + i * 50);
    }
    CHECK(count_ev(s, ETHD_EV_BCAST_STORM) == 0);       /* the second is not over yet */
    sfeed(s, 0, &tcp, SEC(6));
    CHECK(count_ev(s, ETHD_EV_BCAST_STORM) == 1);
    CHECK(nth_ev(s, ETHD_EV_BCAST_STORM, 0, &ev) && ev.t_us == SEC(6) && ev.dir == 0 &&
          strstr(ev.text, "1001") != NULL);
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.bcast_fps, 1001) && near_d(d.fps, 1001));

    for (int i = 0; i < 1001; i++) {            /* a second storm one second later: held back */
        sfeed(s, 0, &arp, SEC(6) + 1 + i * 50);
    }
    sfeed(s, 0, &tcp, SEC(7));
    CHECK(count_ev(s, ETHD_EV_BCAST_STORM) == 1);
    for (int i = 0; i < 1000; i++) {            /* exactly 1000 is not above the limit */
        sfeed(s, 0, &arp, SEC(8) + i * 50);
    }
    sfeed(s, 0, &tcp, SEC(9));
    CHECK(count_ev(s, ETHD_EV_BCAST_STORM) == 1);
    for (int i = 0; i < 1001; i++) {
        sfeed(s, 0, &arp, SEC(12) + i * 50);
    }
    sfeed(s, 0, &tcp, SEC(13));                 /* 7 s after the first event: held back */
    CHECK(count_ev(s, ETHD_EV_BCAST_STORM) == 1);
    for (int i = 0; i < 1001; i++) {
        sfeed(s, 0, &arp, SEC(15) + i * 50);
    }
    sfeed(s, 0, &tcp, SEC(16));                 /* 10 s after the first: allowed */
    CHECK(count_ev(s, ETHD_EV_BCAST_STORM) == 2);
    ethd_stats_dir(s, 0, &d);
    CHECK(near_d(d.peak_fps, 1002));            /* second 6: 1001 broadcasts and the TCP frame */
    ethd_stats_destroy(s);
}

static void test_stats_talkers(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B fa, fb, fc;
    f_udp4(&fa, MAC_A, MAC_B, IP_A, IP_B, 1000, 2000, &(B){.n = 0});
    pad_to(&fa, 100);
    f_udp4(&fb, MAC_B, MAC_A, IP_B, IP_A, 1000, 2000, &(B){.n = 0});
    pad_to(&fb, 1000);
    {
        B u, ipp;
        udp_seg(&u, 1, 2, &(B){.n = 0});
        ip4_pkt(&ipp, 17, (const uint8_t[]){10, 0, 0, 77}, IP_B, &u, 0);
        eth_frame_vlan(&fc, MAC_B, MAC_C, 77, 0x0800, &ipp);
        pad_to(&fc, 250);
    }
    for (int i = 0; i < 3; i++) {
        sfeed(s, 0, &fa, SEC(1) + i);
    }
    sfeed(s, 0, &fb, SEC(1) + 10);
    sfeed(s, 1, &fc, SEC(1) + 20);
    sfeed(s, 0, &fc, SEC(1) + 30);
    sfeed(s, 1, &fa, SEC(1) + 40);          /* the same MAC on the other direction counts too */
    ethd_talker_t t[8];
    CHECK(ethd_stats_talkers(s, t, 8) == 3);
    CHECK(memcmp(t[0].mac, MAC_B, 6) == 0 && t[0].frames == 1 && t[0].bytes == 1000);
    CHECK(memcmp(t[1].mac, MAC_C, 6) == 0 && t[1].frames == 2 && t[1].bytes == 500);
    CHECK(memcmp(t[2].mac, MAC_A, 6) == 0 && t[2].frames == 4 && t[2].bytes == 400);
    CHECK(t[1].vlan == 77 && t[2].vlan == 0);
    CHECK(t[1].has_ip4 && memcmp(t[1].ip4, "\x0a\x00\x00\x4d", 4) == 0);
    CHECK(t[2].has_ip4 && memcmp(t[2].ip4, IP_A, 4) == 0 && t[2].last_us == SEC(1) + 40);
    CHECK(ethd_stats_talkers(s, t, 2) == 2 && memcmp(t[0].mac, MAC_B, 6) == 0 &&
          memcmp(t[1].mac, MAC_C, 6) == 0);
    CHECK(ethd_stats_talkers(s, t, 1) == 1 && memcmp(t[0].mac, MAC_B, 6) == 0);
    CHECK(ethd_stats_talkers(s, t, 0) == 0);
    /* a frame with source 0.0.0.0 (DHCP discover) does not clear the address */
    {
        B d, f;
        build_dhcp_discover(&d);
        f_udp4(&f, MAC_A, MAC_BC, IP_ZERO, IP_BC, 68, 67, &d);
        sfeed(s, 0, &f, SEC(2));
        CHECK(ethd_stats_talkers(s, t, 8) == 3);
        for (int i = 0; i < 3; i++) {
            if (memcmp(t[i].mac, MAC_A, 6) == 0) {
                CHECK(t[i].has_ip4 && memcmp(t[i].ip4, IP_A, 4) == 0);
            }
        }
    }
    ethd_stats_destroy(s);

    /* more MACs than slots: the least recently seen one is replaced */
    s = ethd_stats_create();
    B f = {.n = 0};
    B pl = {.n = 0};
    bs(&pl, "x");
    ethd_talker_t *all = malloc(300 * sizeof *all);
    if (!all) {
        abort();
    }
    uint8_t m[6] = {0x02, 0, 0, 0, 0, 0};
    for (unsigned i = 0; i < 256; i++) {
        m[4] = (uint8_t)(i >> 8);
        m[5] = (uint8_t)i;
        eth_frame(&f, MAC_B, m, 0x88b5, &pl);
        sfeed(s, 0, &f, (int64_t)i + 1);
    }
    CHECK(ethd_stats_talkers(s, all, 300) == 256);
    m[4] = 0;
    m[5] = 0;
    eth_frame(&f, MAC_B, m, 0x88b5, &pl);
    sfeed(s, 0, &f, 1000);                  /* MAC 0 is the most recent now */
    m[4] = 1;
    m[5] = 0;                               /* MAC 256 is new: MAC 1 is the oldest and goes */
    eth_frame(&f, MAC_B, m, 0x88b5, &pl);
    sfeed(s, 0, &f, 1001);
    int n = ethd_stats_talkers(s, all, 300);
    CHECK(n == 256);
    bool has0 = false, has1 = false, has2 = false, has256 = false;
    for (int i = 0; i < n; i++) {
        unsigned id = ((unsigned)all[i].mac[4] << 8) | all[i].mac[5];
        has0 |= id == 0;
        has1 |= id == 1;
        has2 |= id == 2;
        has256 |= id == 256;
        if (id == 0) {
            CHECK(all[i].frames == 2);
        }
    }
    CHECK(has0 && !has1 && has2 && has256);
    m[4] = 1;
    m[5] = 1;                               /* MAC 257 evicts MAC 2 */
    eth_frame(&f, MAC_B, m, 0x88b5, &pl);
    sfeed(s, 0, &f, 1002);
    n = ethd_stats_talkers(s, all, 300);
    has2 = false;
    for (int i = 0; i < n; i++) {
        has2 |= all[i].mac[4] == 0 && all[i].mac[5] == 2;
    }
    CHECK(n == 256 && !has2);
    /* churn through thousands of MACs, then a MAC fed twice is one entry with two frames */
    for (unsigned i = 0; i < 5000; i++) {
        uint8_t r[6] = {0x06, (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)(i >> 8), (uint8_t)i};
        eth_frame(&f, MAC_B, r, 0x88b5, &pl);
        sfeed(s, 0, &f, 2000 + (int64_t)i);
    }
    uint8_t x[6] = {0x0a, 1, 2, 3, 4, 5};
    eth_frame(&f, MAC_B, x, 0x88b5, &pl);
    sfeed(s, 0, &f, 100000);
    sfeed(s, 0, &f, 100001);
    n = ethd_stats_talkers(s, all, 300);
    int seen = 0;
    for (int i = 0; i < n; i++) {
        if (memcmp(all[i].mac, x, 6) == 0) {
            seen++;
            CHECK(all[i].frames == 2);
        }
        CHECK(all[i].frames >= 1);
    }
    CHECK(n == 256 && seen == 1);
    free(all);
    ethd_stats_destroy(s);
}

static void test_stats_vlans(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B f, pl = {.n = 0};
    bs(&pl, "x");
    static const unsigned seq[] = {10, 30, 10, 20, 10, 30, 0};
    for (size_t i = 0; i < sizeof seq / sizeof seq[0]; i++) {
        eth_frame_vlan(&f, MAC_B, MAC_A, seq[i], 0x88b5, &pl);
        sfeed(s, 0, &f, SEC(1) + (int64_t)i);
    }
    eth_frame(&f, MAC_B, MAC_A, 0x88b5, &pl);   /* untagged: not a VLAN */
    sfeed(s, 0, &f, SEC(2));
    ethd_vlan_t v[8];
    CHECK(ethd_stats_vlans(s, v, 8) == 3);
    CHECK(v[0].vid == 10 && v[0].frames == 3 && v[1].vid == 30 && v[1].frames == 2 &&
          v[2].vid == 20 && v[2].frames == 1);
    CHECK(v[1].last_us == SEC(1) + 5 && v[0].last_us == SEC(1) + 4);
    CHECK(ethd_stats_vlans(s, v, 1) == 1 && v[0].vid == 10);
    ethd_dir_stats_t d;
    ethd_stats_dir(s, 0, &d);
    CHECK(d.tagged == 7);                       /* the priority tag (VID 0) is a tag */
    CHECK(count_ev(s, ETHD_EV_VLAN) == 3);
    ethd_event_t ev;
    CHECK(nth_ev(s, ETHD_EV_VLAN, 0, &ev) && strcmp(ev.text, "New VLAN 10") == 0 && ev.t_us == SEC(1));
    CHECK(nth_ev(s, ETHD_EV_VLAN, 1, &ev) && strcmp(ev.text, "New VLAN 30") == 0);
    CHECK(nth_ev(s, ETHD_EV_VLAN, 2, &ev) && strcmp(ev.text, "New VLAN 20") == 0);
    /* QinQ counts the outer tag */
    f.n = 0;
    eth_hdr(&f, MAC_B, MAC_A);
    b16(&f, 0x88a8);
    b16(&f, 300);
    b16(&f, 0x8100);
    b16(&f, 40);
    b16(&f, 0x88b5);
    bb(&f, &pl);
    sfeed(s, 0, &f, SEC(3));
    CHECK(ethd_stats_vlans(s, v, 8) == 4);
    bool has300 = false, has40 = false;
    for (int i = 0; i < 4; i++) {
        has300 |= v[i].vid == 300;
        has40 |= v[i].vid == 40;
    }
    CHECK(has300 && !has40);
    ethd_stats_destroy(s);

    /* the table holds 64 and replaces the least recently seen */
    s = ethd_stats_create();
    ethd_vlan_t *big = malloc(100 * sizeof *big);
    if (!big) {
        abort();
    }
    for (unsigned i = 1; i <= 70; i++) {
        eth_frame_vlan(&f, MAC_B, MAC_A, i, 0x88b5, &pl);
        sfeed(s, 0, &f, SEC(1) + i);
    }
    CHECK(ethd_stats_vlans(s, big, 100) == 64);
    ethd_stats_destroy(s);
    free(big);
}

static void test_stats_neighbors(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B p, f;
    build_lldp_switch(&p);
    eth_frame(&f, MAC_LLDP, MAC_A, 0x88cc, &p);
    sfeed(s, 0, &f, SEC(1));
    ethd_neighbor_t *nb = malloc(10 * sizeof *nb);
    if (!nb) {
        abort();
    }
    CHECK(ethd_stats_neighbors(s, nb, 10) == 1);
    CHECK(nb[0].kind == ETHD_NB_LLDP && nb[0].dir == 0 && nb[0].count == 1);
    CHECK(memcmp(nb[0].src, MAC_A, 6) == 0 && nb[0].first_us == SEC(1) && nb[0].last_us == SEC(1));
    CHECK_STR(nb[0].u.lldp.sys_name, "sw-core-1");
    CHECK(count_ev(s, ETHD_EV_NEIGHBOR) == 1);
    ethd_event_t ev;
    CHECK(nth_ev(s, ETHD_EV_NEIGHBOR, 0, &ev) &&
          strcmp(ev.text, "New LLDP neighbor sw-core-1 port Gi1/0/12") == 0);

    /* the same neighbor again, now with a new name: one entry, updated */
    {
        B q = {.n = 0};
        lldp_mandatory(&q, MAC_A, "Gi1/0/12", 120);
        lldp_tlv(&q, 5, "sw-core-1-renamed", 17);
        b16(&q, 0);
        eth_frame(&f, MAC_LLDP, MAC_A, 0x88cc, &q);
        sfeed(s, 1, &f, SEC(31));
        CHECK(ethd_stats_neighbors(s, nb, 10) == 1);
        CHECK(nb[0].count == 2 && nb[0].first_us == SEC(1) && nb[0].last_us == SEC(31) && nb[0].dir == 1);
        CHECK_STR(nb[0].u.lldp.sys_name, "sw-core-1-renamed");
        CHECK(count_ev(s, ETHD_EV_NEIGHBOR) == 1);

        /* the same chassis on another port is another neighbor, listed first */
        q.n = 0;
        lldp_mandatory(&q, MAC_A, "Gi1/0/13", 120);
        b16(&q, 0);
        eth_frame(&f, MAC_LLDP, MAC_A, 0x88cc, &q);
        sfeed(s, 0, &f, SEC(32));
        CHECK(ethd_stats_neighbors(s, nb, 10) == 2);
        CHECK_STR(nb[0].u.lldp.port_id, "Gi1/0/13");
        CHECK_STR(nb[1].u.lldp.port_id, "Gi1/0/12");
        CHECK(count_ev(s, ETHD_EV_NEIGHBOR) == 2);
    }
    /* a CDP neighbor */
    build_cdp(&p);
    eth_llc(&f, MAC_CDP, MAC_B, 0xaa, 0xaa, true, 0x00000c, 0x2000, &p);
    sfeed(s, 1, &f, SEC(33));
    sfeed(s, 1, &f, SEC(93));
    CHECK(ethd_stats_neighbors(s, nb, 10) == 3);
    CHECK(nb[0].kind == ETHD_NB_CDP && nb[0].count == 2 && nb[0].dir == 1);
    CHECK(memcmp(nb[0].src, MAC_B, 6) == 0);
    CHECK_STR(nb[0].u.cdp.device_id, "sw-access-3.lab");
    CHECK_STR(nb[0].u.cdp.port_id, "GigabitEthernet1/0/7");
    CHECK(count_ev(s, ETHD_EV_NEIGHBOR) == 3);
    CHECK(nth_ev(s, ETHD_EV_NEIGHBOR, 2, &ev) &&
          strcmp(ev.text, "New CDP neighbor sw-access-3.lab port GigabitEthernet1/0/7") == 0);
    CHECK(ethd_stats_neighbors(s, nb, 2) == 2 && nb[0].kind == ETHD_NB_CDP);
    /* ten more: eight are kept, the newest first */
    for (unsigned i = 0; i < 10; i++) {
        B q = {.n = 0};
        char name[16];
        name[0] = 'p';
        name[1] = (char)('0' + i);
        name[2] = '\0';
        lldp_mandatory(&q, MAC_C, name, 120);
        b16(&q, 0);
        eth_frame(&f, MAC_LLDP, MAC_C, 0x88cc, &q);
        sfeed(s, 0, &f, SEC(100) + SEC(i));
    }
    CHECK(ethd_stats_neighbors(s, nb, 10) == 8);
    CHECK_STR(nb[0].u.lldp.port_id, "p9");
    CHECK_STR(nb[7].u.lldp.port_id, "p2");
    free(nb);
    ethd_stats_destroy(s);
}

static void test_stats_dhcp(void)
{
    ethd_stats_t *s = ethd_stats_create();
    const uint8_t srv1[4] = {192, 168, 1, 1}, srv2[4] = {192, 168, 1, 99}, srv3[4] = {192, 168, 1, 77};
    const uint8_t yi[4] = {192, 168, 1, 50};
    B f, d;
    ethd_dhcp_server_t sv[8];
    ethd_event_t ev;

    build_dhcp_discover(&d);
    f_udp4(&f, MAC_A, MAC_BC, IP_ZERO, IP_BC, 68, 67, &d);
    sfeed(s, 0, &f, SEC(1));
    CHECK(ethd_stats_dhcp_servers(s, sv, 8) == 0);      /* a client's message is not a server */
    dhcp_srv_frame(&f, srv1, MAC_B, yi, ETHD_DHCP_OFFER);
    sfeed(s, 0, &f, SEC(2));
    CHECK(count_ev(s, ETHD_EV_DHCP_SERVER) == 1 && count_ev(s, ETHD_EV_ROGUE_DHCP) == 0);
    CHECK(nth_ev(s, ETHD_EV_DHCP_SERVER, 0, &ev) && strstr(ev.text, "192.168.1.1") != NULL &&
          strstr(ev.text, "00:1a:2b:3c:4d:5e") != NULL);
    build_dhcp_request(&d);
    f_udp4(&f, MAC_A, MAC_BC, IP_ZERO, IP_BC, 68, 67, &d);
    sfeed(s, 0, &f, SEC(3));
    dhcp_srv_frame(&f, srv1, MAC_B, yi, ETHD_DHCP_ACK);
    sfeed(s, 0, &f, SEC(4));
    CHECK(count_ev(s, ETHD_EV_DHCP_SERVER) == 1 && count_ev(s, ETHD_EV_ROGUE_DHCP) == 0);

    dhcp_srv_frame(&f, srv2, MAC_C, (const uint8_t[]){10, 9, 9, 9}, ETHD_DHCP_OFFER);
    sfeed(s, 1, &f, SEC(5));
    CHECK(count_ev(s, ETHD_EV_DHCP_SERVER) == 1 && count_ev(s, ETHD_EV_ROGUE_DHCP) == 1);
    CHECK(nth_ev(s, ETHD_EV_ROGUE_DHCP, 0, &ev) && ev.dir == 1 && ev.t_us == SEC(5));
    CHECK(strcmp(ev.text, "Second DHCP server 192.168.1.99 (02:aa:bb:cc:dd:ee) answering") == 0);
    sfeed(s, 1, &f, SEC(6));
    CHECK(count_ev(s, ETHD_EV_ROGUE_DHCP) == 1);
    dhcp_srv_frame(&f, srv2, MAC_C, yi, ETHD_DHCP_NAK);
    sfeed(s, 1, &f, SEC(7));
    CHECK(count_ev(s, ETHD_EV_ROGUE_DHCP) == 1);
    dhcp_srv_frame(&f, srv3, MAC_A, yi, ETHD_DHCP_OFFER);
    sfeed(s, 0, &f, SEC(8));
    CHECK(count_ev(s, ETHD_EV_ROGUE_DHCP) == 2 && count_ev(s, ETHD_EV_DHCP_SERVER) == 1);

    CHECK(ethd_stats_dhcp_servers(s, sv, 8) == 3);
    CHECK(memcmp(sv[0].server_id, srv1, 4) == 0 && memcmp(sv[0].mac, MAC_B, 6) == 0);
    CHECK(sv[0].offers == 1 && sv[0].acks == 1 && sv[0].naks == 0);
    CHECK(sv[0].first_us == SEC(2) && sv[0].last_us == SEC(4) && memcmp(sv[0].last_yiaddr, yi, 4) == 0);
    CHECK(sv[0].has_router && memcmp(sv[0].router, "\xc0\xa8\x01\x01", 4) == 0);
    CHECK(sv[0].has_subnet && memcmp(sv[0].subnet, "\xff\xff\xff\x00", 4) == 0);
    CHECK(sv[0].n_dns == 2 && sv[0].lease_s == 86400);
    CHECK(memcmp(sv[1].server_id, srv2, 4) == 0 && sv[1].offers == 2 && sv[1].naks == 1);
    CHECK(memcmp(sv[2].server_id, srv3, 4) == 0);
    CHECK(ethd_stats_dhcp_servers(s, sv, 2) == 2);

    ethd_dhcp_counts_t c;
    ethd_stats_dhcp_counts(s, &c);
    CHECK(c.by_type[ETHD_DHCP_DISCOVER] == 1 && c.by_type[ETHD_DHCP_OFFER] == 4 &&
          c.by_type[ETHD_DHCP_REQUEST] == 1 && c.by_type[ETHD_DHCP_ACK] == 1 &&
          c.by_type[ETHD_DHCP_NAK] == 1 && c.by_type[0] == 0);

    /* a server that sends no server identifier is told by its IP source address */
    {
        ethd_stats_t *s2 = ethd_stats_create();
        dhcp_begin(&d, 2, 5, MAC_A, yi);
        dhcp_type(&d, ETHD_DHCP_OFFER);
        dhcp_end(&d);
        f_udp4(&f, MAC_B, MAC_BC, srv1, IP_BC, 67, 68, &d);
        sfeed(s2, 0, &f, SEC(1));
        CHECK(ethd_stats_dhcp_servers(s2, sv, 8) == 1 && memcmp(sv[0].server_id, srv1, 4) == 0);
        ethd_stats_destroy(s2);
    }
    ethd_stats_destroy(s);
}

static void test_stats_dup_ip(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B f;
    const uint8_t ipx[4] = {10, 0, 0, 7}, ipy[4] = {10, 0, 0, 8};
    const uint8_t zero[6] = {0};
    ethd_event_t ev;
    arp_frame(&f, 1, MAC_A, ipx, zero, IP_B);
    sfeed(s, 0, &f, SEC(10));
    sfeed(s, 0, &f, SEC(20));                           /* the same MAC again */
    arp_frame(&f, 1, MAC_A, IP_ZERO, zero, ipx);        /* probes do not claim an address */
    sfeed(s, 0, &f, SEC(21));
    arp_frame(&f, 1, MAC_B, IP_ZERO, zero, ipx);
    sfeed(s, 0, &f, SEC(22));
    CHECK(count_ev(s, ETHD_EV_DUP_IP) == 0);
    arp_frame(&f, 1, MAC_B, ipx, zero, IP_A);           /* 20 s after MAC_A's last: a clash */
    sfeed(s, 1, &f, SEC(40));
    CHECK(count_ev(s, ETHD_EV_DUP_IP) == 1);
    CHECK(nth_ev(s, ETHD_EV_DUP_IP, 0, &ev) && ev.dir == 1 && ev.t_us == SEC(40) &&
          strstr(ev.text, "10.0.0.7") != NULL && strstr(ev.text, "00:11:22:33:44:55") != NULL &&
          strstr(ev.text, "00:1a:2b:3c:4d:5e") != NULL);
    arp_frame(&f, 1, MAC_A, ipx, zero, IP_B);           /* it keeps flipping: one event per minute */
    sfeed(s, 0, &f, SEC(50));
    CHECK(count_ev(s, ETHD_EV_DUP_IP) == 1);

    arp_frame(&f, 2, MAC_A, ipy, MAC_B, IP_B);
    sfeed(s, 0, &f, SEC(10));
    arp_frame(&f, 2, MAC_B, ipy, MAC_A, IP_B);
    sfeed(s, 0, &f, SEC(71));                           /* 61 s later: no clash */
    CHECK(count_ev(s, ETHD_EV_DUP_IP) == 1);
    arp_frame(&f, 2, MAC_C, ipy, MAC_A, IP_B);          /* a third MAC 5 s after the second: a clash */
    sfeed(s, 0, &f, SEC(76));
    CHECK(count_ev(s, ETHD_EV_DUP_IP) == 2);
    ethd_stats_destroy(s);
}

static void test_stats_stp(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B bp, f;
    ethd_stp_state_t st;
    ethd_stats_stp(s, &st);
    CHECK(!st.seen && st.bpdus == 0);

    build_bpdu(&bp, 0, 0, ROOT1, 19, BR1);
    stp_frame(&f, &bp);
    sfeed(s, 0, &f, SEC(1));
    CHECK(count_ev(s, ETHD_EV_STP_ROOT) == 1);
    ethd_event_t ev;
    CHECK(nth_ev(s, ETHD_EV_STP_ROOT, 0, &ev) && strstr(ev.text, "32768/00:11:22:33:44:55") != NULL);
    sfeed(s, 0, &f, SEC(3));
    CHECK(count_ev(s, ETHD_EV_STP_ROOT) == 1);
    ethd_stats_stp(s, &st);
    CHECK(st.seen && st.bpdus == 2 && st.tc_count == 0 && st.last_us == SEC(3));
    CHECK(memcmp(st.last.root_id, ROOT1, 8) == 0 && st.last.root_cost == 19);

    build_bpdu(&bp, 0, 0, ROOT2, 4, BR1);               /* a different root bridge */
    stp_frame(&f, &bp);
    sfeed(s, 1, &f, SEC(5));
    CHECK(count_ev(s, ETHD_EV_STP_ROOT) == 2);
    CHECK(nth_ev(s, ETHD_EV_STP_ROOT, 1, &ev) && strstr(ev.text, "4096/00:1a:2b:3c:4d:5e") != NULL &&
          strstr(ev.text, "32768/00:11:22:33:44:55") != NULL && ev.dir == 1);

    build_bpdu(&bp, 2, 0x3d, ROOT2, 4, BR1);            /* RSTP with the topology change flag */
    stp_frame(&f, &bp);
    sfeed(s, 0, &f, SEC(100));
    CHECK(count_ev(s, ETHD_EV_STP_TC) == 1 && count_ev(s, ETHD_EV_STP_ROOT) == 2);
    sfeed(s, 0, &f, SEC(105));
    CHECK(count_ev(s, ETHD_EV_STP_TC) == 1);
    sfeed(s, 0, &f, SEC(110));
    CHECK(count_ev(s, ETHD_EV_STP_TC) == 2);
    B tcn = {.n = 0};
    b16(&tcn, 0);
    b8(&tcn, 0);
    b8(&tcn, 0x80);
    stp_frame(&f, &tcn);
    sfeed(s, 0, &f, SEC(112));
    CHECK(count_ev(s, ETHD_EV_STP_TC) == 2);
    sfeed(s, 0, &f, SEC(125));
    CHECK(count_ev(s, ETHD_EV_STP_TC) == 3 && count_ev(s, ETHD_EV_STP_ROOT) == 2);
    CHECK(nth_ev(s, ETHD_EV_STP_TC, 2, &ev) && strstr(ev.text, "notification") != NULL);
    ethd_stats_stp(s, &st);
    CHECK(st.bpdus == 8 && st.tc_count == 5 && st.last.bpdu_type == 0x80);
    ethd_stats_destroy(s);

    /* PVST+ keeps one root per VLAN */
    s = ethd_stats_create();
    pvst_frame(&f, 10, ROOT1);
    sfeed(s, 0, &f, SEC(1));
    pvst_frame(&f, 20, ROOT2);
    sfeed(s, 0, &f, SEC(2));
    pvst_frame(&f, 10, ROOT1);
    sfeed(s, 0, &f, SEC(3));
    CHECK(count_ev(s, ETHD_EV_STP_ROOT) == 2);
    CHECK(nth_ev(s, ETHD_EV_STP_ROOT, 0, &ev) && strstr(ev.text, "VLAN 10") != NULL);
    pvst_frame(&f, 10, ROOT2);
    sfeed(s, 0, &f, SEC(4));
    CHECK(count_ev(s, ETHD_EV_STP_ROOT) == 3);
    ethd_stats_stp(s, &st);
    CHECK(st.last.pvst && st.last.pvst_vlan == 10);
    ethd_stats_destroy(s);
}

static void ra_frame(B *f, const uint8_t src6[16], const uint8_t smac[6])
{
    B ra, ipp;
    build_ra(&ra);
    ip6_pkt(&ipp, 58, src6, V6_ALL, &ra);
    eth_frame(f, MAC_V6ALL, smac, 0x86dd, &ipp);
}

static void test_stats_ra(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B f;
    ethd_router_t r[8];
    ethd_event_t ev;
    ra_frame(&f, V6_LL1, MAC_B);
    sfeed(s, 0, &f, SEC(1));
    CHECK(count_ev(s, ETHD_EV_RA_ROUTER) == 1);
    CHECK(nth_ev(s, ETHD_EV_RA_ROUTER, 0, &ev) &&
          strcmp(ev.text, "New IPv6 router fe80::1 (00:1a:2b:3c:4d:5e)") == 0);
    sfeed(s, 0, &f, SEC(2));
    CHECK(count_ev(s, ETHD_EV_RA_ROUTER) == 1);
    CHECK(ethd_stats_routers(s, r, 8) == 1);
    CHECK(memcmp(r[0].mac, MAC_B, 6) == 0 && memcmp(r[0].ip6, V6_LL1, 16) == 0 && r[0].count == 2);
    CHECK(r[0].last_us == SEC(2) && r[0].ra.router_lifetime_s == 1800 && r[0].ra.has_prefix &&
          r[0].ra.managed);
    {   /* a neighbor solicitation is not an advertisement */
        B body = {.n = 0};
        b32(&body, 0);
        bn(&body, V6_G1, 16);
        f_icmp6(&f, MAC_C, MAC_V6ALL, V6_LL2, V6_ALL, 135, &body);
        sfeed(s, 0, &f, SEC(3));
        CHECK(ethd_stats_routers(s, r, 8) == 1);
    }
    ra_frame(&f, V6_LL2, MAC_C);
    sfeed(s, 1, &f, SEC(4));
    CHECK(count_ev(s, ETHD_EV_RA_ROUTER) == 2);
    CHECK(ethd_stats_routers(s, r, 8) == 2);
    CHECK(memcmp(r[0].ip6, V6_LL1, 16) == 0 && memcmp(r[1].ip6, V6_LL2, 16) == 0);   /* oldest first */
    for (unsigned i = 0; i < 5; i++) {
        uint8_t a6[16];
        memcpy(a6, V6_LL1, 16);
        a6[14] = 1;
        a6[15] = (uint8_t)(10 + i);
        ra_frame(&f, a6, MAC_C);
        sfeed(s, 0, &f, SEC(10 + i));
    }
    CHECK(ethd_stats_routers(s, r, 8) == 4);
    CHECK(r[3].ip6[15] == 14);
    ethd_stats_destroy(s);
}

static void test_stats_events(void)
{
    ethd_stats_t *s = ethd_stats_create();
    B f, pl = {.n = 0};
    bs(&pl, "x");
    ethd_event_t *ev = malloc(200 * sizeof *ev);
    if (!ev) {
        abort();
    }
    uint32_t last = 99;
    CHECK(ethd_stats_events(s, 0, ev, 200, &last) == 0 && last == 0);
    for (unsigned i = 1; i <= 100; i++) {
        eth_frame_vlan(&f, MAC_B, MAC_A, i, 0x88b5, &pl);
        sfeed(s, 0, &f, SEC(1) + i);
    }
    int n = ethd_stats_events(s, 0, ev, 200, &last);
    CHECK(n == 64 && last == 100 && ev[0].seq == 37 && ev[63].seq == 100);
    CHECK(strcmp(ev[63].text, "New VLAN 100") == 0 && strcmp(ev[0].text, "New VLAN 37") == 0);
    CHECK(ev[0].type == ETHD_EV_VLAN && ev[0].t_us == SEC(1) + 37 && ev[0].dir == 0);
    n = ethd_stats_events(s, 36, ev, 200, &last);
    CHECK(n == 64 && ev[0].seq == 37);
    n = ethd_stats_events(s, 20, ev, 200, &last);
    CHECK(n == 64 && ev[0].seq == 37 && last == 100);   /* older events are gone */
    n = ethd_stats_events(s, 90, ev, 200, &last);
    CHECK(n == 10 && ev[0].seq == 91 && last == 100);
    n = ethd_stats_events(s, 100, ev, 200, &last);
    CHECK(n == 0 && last == 100);
    n = ethd_stats_events(s, 500, ev, 200, &last);
    CHECK(n == 0 && last == 500);
    n = ethd_stats_events(s, 50, ev, 5, &last);
    CHECK(n == 5 && ev[0].seq == 51 && ev[4].seq == 55 && last == 55);
    /* paging through with a small buffer sees every event once, in order */
    uint32_t after = 36;
    int total = 0;
    uint32_t prev = 36;
    for (;;) {
        n = ethd_stats_events(s, after, ev, 7, &last);
        if (n == 0) {
            break;
        }
        for (int i = 0; i < n; i++) {
            CHECK(ev[i].seq == prev + 1);
            prev = ev[i].seq;
        }
        total += n;
        after = last;
    }
    CHECK(total == 64 && after == 100);
    CHECK(ethd_stats_events(s, 0, ev, 0, &last) == 0 && last == 0);
    CHECK(ethd_stats_events(s, 0, ev, 3, NULL) == 3);
    /* a new event after paging is seen from the last sequence number */
    eth_frame_vlan(&f, MAC_B, MAC_A, 200, 0x88b5, &pl);
    sfeed(s, 0, &f, SEC(500));
    n = ethd_stats_events(s, 100, ev, 200, &last);
    CHECK(n == 1 && ev[0].seq == 101 && last == 101);
    free(ev);
    ethd_stats_destroy(s);
}

static void test_stats_size(void)
{
    ethd_stats_t *s = ethd_stats_create();
    CHECK(s != NULL);
    ethd_stats_destroy(s);
}

/* ------------------------------------------------------------------ PCAP */

typedef struct {
    const uint8_t *d;
    size_t n, pos, chunk;
} mem_t;

static size_t mem_read(void *ctx, void *buf, size_t n)
{
    mem_t *m = ctx;
    size_t k = m->n - m->pos;
    if (k > n) {
        k = n;
    }
    if (m->chunk && k > m->chunk) {
        k = m->chunk;
    }
    if (k) {
        memcpy(buf, m->d + m->pos, k);
    }
    m->pos += k;
    return k;
}

static void mem_init(mem_t *m, const B *b, size_t chunk)
{
    m->d = b->d;
    m->n = b->n;
    m->pos = 0;
    m->chunk = chunk;
}

static void test_pcap_write(void)
{
    uint8_t h[ETHD_PCAP_HDR_LEN];
    ethd_pcap_file_header(h, 65535);
    static const uint8_t want[24] = {0xd4, 0xc3, 0xb2, 0xa1, 2, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                     0xff, 0xff, 0, 0, 1, 0, 0, 0};
    CHECK(memcmp(h, want, 24) == 0);
    ethd_pcap_file_header(h, 0x01020304);
    CHECK(h[16] == 4 && h[17] == 3 && h[18] == 2 && h[19] == 1);

    B f;
    f_tcp4(&f, MAC_A, MAC_B, IP_A, IP_B, 1, 2, 0x10);
    uint8_t rec[200];
    size_t k = ethd_pcap_record(rec, sizeof rec, 1700000000123456LL, f.d, f.n, 65535);
    CHECK(k == 16 + f.n);
    /* 1700000000 = 0x6553f100, 123456 = 0x0001e240 */
    static const uint8_t rh[8] = {0x00, 0xf1, 0x53, 0x65, 0x40, 0xe2, 0x01, 0x00};
    CHECK(memcmp(rec, rh, 8) == 0);
    CHECK(rec[8] == f.n && rec[9] == 0 && rec[12] == f.n && rec[13] == 0);
    CHECK(memcmp(rec + 16, f.d, f.n) == 0);
    CHECK(ethd_pcap_record(rec, 16 + f.n - 1, 5, f.d, f.n, 65535) == 0);    /* one byte short */
    CHECK(ethd_pcap_record(rec, 16 + f.n, 5, f.d, f.n, 65535) == 16 + f.n);
    CHECK(ethd_pcap_record(rec, 15, 5, f.d, 0, 65535) == 0);
    /* snaplen cuts the captured part, not the original length */
    k = ethd_pcap_record(rec, sizeof rec, 2000001, f.d, f.n, 20);
    CHECK(k == 36 && rec[8] == 20 && rec[12] == f.n && rec[0] == 2 && rec[4] == 1);
    CHECK(ethd_pcap_record(rec, 35, 2000001, f.d, f.n, 20) == 0);
}

static void cw16(B *out, bool be, unsigned v)
{
    if (be) {
        b16(out, v);
    } else {
        b8(out, v & 0xff);
        b8(out, v >> 8);
    }
}

static void cw32(B *out, bool be, uint32_t v)
{
    if (be) {
        b32(out, v);
    } else {
        cw16(out, false, v & 0xffff);
        cw16(out, false, v >> 16);
    }
}

/* A classic file with records f[i] at times t[i]; swap and ns as asked; link type as given. */
static void classic_file(B *out, bool be, bool nsec, unsigned link, const B *fr, const int64_t *t,
                         int n, unsigned snap)
{
    out->n = 0;
    uint8_t m[4] = {0xa1, 0xb2, nsec ? 0x3c : 0xc3, nsec ? 0x4d : 0xd4};
    for (int i = 0; i < 4; i++) {
        b8(out, be ? m[i] : m[3 - i]);
    }
    cw16(out, be, 2);
    cw16(out, be, 4);
    cw32(out, be, 0);
    cw32(out, be, 0);
    cw32(out, be, snap);
    cw32(out, be, link);
    for (int i = 0; i < n; i++) {
        cw32(out, be, (uint32_t)(t[i] / 1000000));
        cw32(out, be, nsec ? (uint32_t)(t[i] % 1000000) * 1000u + 789u : (uint32_t)(t[i] % 1000000));
        size_t incl = fr[i].n < snap ? fr[i].n : snap;
        cw32(out, be, (uint32_t)incl);
        cw32(out, be, (uint32_t)fr[i].n);
        bn(out, fr[i].d, incl);
    }
}

static bool host_is_le(void)
{
    const uint16_t one = 1;
    return *(const uint8_t *)&one == 1;
}

static void test_pcap_read(void)
{
    B fr[3], file;
    f_tcp4(&fr[0], MAC_A, MAC_B, IP_A, IP_B, 1, 2, 0x10);
    f_udp4(&fr[1], MAC_B, MAC_A, IP_B, IP_A, 3, 4, &(B){.n = 0});
    pad_to(&fr[1], 300);
    arp_frame(&fr[2], 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_B);
    const int64_t t[3] = {1700000000123456LL, 1700000001000000LL, 1700000002999999LL};

    /* a file written with the library's own writer */
    {
        uint8_t buf[2048];
        size_t n = 0;
        ethd_pcap_file_header(buf, 1500);
        n += ETHD_PCAP_HDR_LEN;
        for (int i = 0; i < 3; i++) {
            n += ethd_pcap_record(buf + n, sizeof buf - n, t[i], fr[i].d, fr[i].n, 1500);
        }
        B mem = {.n = 0};
        bn(&mem, buf, n);
        for (size_t chunk = 0; chunk < 3; chunk += 2) {    /* all at once, then byte by byte */
            mem_t m;
            mem_init(&m, &mem, chunk == 0 ? 0 : 1);
            ethd_pcap_reader_t r;
            CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
            CHECK(r.fmt == 1 && r.snaplen == 1500 && !r.nsec && r.n_ifs == 1 && r.if_ok[0]);
            for (int i = 0; i < 3; i++) {
                uint8_t out[1600];
                size_t cl = 0, ol = 0;
                int64_t ts = 0;
                CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
                CHECK(cl == fr[i].n && ol == fr[i].n && ts == t[i] && memcmp(out, fr[i].d, cl) == 0);
            }
            uint8_t out[16];
            size_t cl, ol;
            int64_t ts;
            CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_EOF);
            CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_EOF);
            CHECK(r.frames_read == 3 && r.frames_skipped == 0);
            CHECK(r.swap == !host_is_le());     /* the file is little-endian */
        }
        /* a file cut in the middle of the last record */
        mem_t m = {.d = buf, .n = n - 5, .pos = 0, .chunk = 0};
        ethd_pcap_reader_t r;
        uint8_t out[1600];
        size_t cl, ol;
        int64_t ts;
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_E_FORMAT);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_E_FORMAT);   /* and stays so */
        /* cut inside a record header */
        m = (mem_t){.d = buf, .n = ETHD_PCAP_HDR_LEN + 7, .pos = 0, .chunk = 0};
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_E_FORMAT);
    }

    /* snaplen: the record holds 20 bytes of a 54-byte frame */
    {
        classic_file(&file, false, false, 1, fr, t, 1, 20);
        mem_t m;
        mem_init(&m, &file, 0);
        ethd_pcap_reader_t r;
        uint8_t out[100];
        size_t cl, ol;
        int64_t ts;
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK && r.snaplen == 20);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
        CHECK(cl == 20 && ol == fr[0].n && memcmp(out, fr[0].d, 20) == 0);
    }

    /* the other byte order, and nanosecond timestamps in both */
    for (int variant = 0; variant < 4; variant++) {
        bool be = variant & 1, nsec = variant & 2;
        classic_file(&file, be, nsec, 1, fr, t, 3, 65535);
        mem_t m;
        mem_init(&m, &file, 5);
        ethd_pcap_reader_t r;
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
        CHECK(r.nsec == nsec && r.swap == (be == host_is_le()) && r.snaplen == 65535);
        for (int i = 0; i < 3; i++) {
            uint8_t out[400];
            size_t cl, ol;
            int64_t ts;
            CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
            CHECK(cl == fr[i].n && ol == fr[i].n && memcmp(out, fr[i].d, cl) == 0);
            CHECK(ts == t[i]);      /* the +789 ns in the nanosecond files is below a microsecond */
        }
    }

    /* the link type must be Ethernet */
    {
        classic_file(&file, false, false, 105, fr, t, 1, 65535);
        mem_t m;
        mem_init(&m, &file, 0);
        ethd_pcap_reader_t r;
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_E_LINK);
        classic_file(&file, true, false, 127, fr, t, 1, 65535);
        mem_init(&m, &file, 0);
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_E_LINK);
    }

    /* a record larger than the caller's buffer: E_SIZE, the record is skipped, the next one reads */
    {
        B big;
        f_udp4(&big, MAC_A, MAC_B, IP_A, IP_B, 1, 2, &(B){.n = 0});
        pad_to(&big, 1800);
        B fs[3] = {fr[0], big, fr[2]};
        classic_file(&file, false, false, 1, fs, t, 3, 65535);
        mem_t m;
        mem_init(&m, &file, 0);
        ethd_pcap_reader_t r;
        uint8_t out[1500];
        size_t cl, ol;
        int64_t ts;
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK && cl == fr[0].n);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_E_SIZE);
        CHECK(cl == 1800 && ol == 1800 && ts == t[1]);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
        CHECK(cl == fr[2].n && memcmp(out, fr[2].d, cl) == 0);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_EOF);
        CHECK(r.frames_read == 2 && r.frames_skipped == 1);
    }

    /* not a capture file */
    {
        uint8_t junk[100];
        for (size_t i = 0; i < sizeof junk; i++) {
            junk[i] = (uint8_t)rnd();
        }
        junk[0] = 0x55;
        B jb = {.n = 0};
        bn(&jb, junk, sizeof junk);
        mem_t m;
        mem_init(&m, &jb, 0);
        ethd_pcap_reader_t r;
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_E_FORMAT);
        uint8_t out[10];
        size_t cl, ol;
        int64_t ts;
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_E_FORMAT);
        jb.n = 0;
        mem_init(&m, &jb, 0);
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_E_FORMAT);    /* empty */
        bs(&jb, "abc");
        mem_init(&m, &jb, 0);
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_E_FORMAT);
        classic_file(&file, false, false, 1, fr, t, 0, 65535);
        for (size_t n = 0; n < file.n; n++) {   /* a header cut short is not a file */
            mem_t mm = {.d = file.d, .n = n, .pos = 0, .chunk = 0};
            CHECK(ethd_pcap_open(&r, mem_read, &mm) == ETHD_PCAP_E_FORMAT);
        }
        mem_init(&m, &file, 0);
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_EOF);   /* a file with no packets */
        file.d[4] = 3;                          /* version 3.4 */
        mem_init(&m, &file, 0);
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_E_FORMAT);
        CHECK(ethd_pcap_open(&r, NULL, NULL) == ETHD_PCAP_E_FORMAT);
    }
}

/* ---- pcapng */

static bool g_be;

static void w16(B *b, unsigned v)
{
    if (g_be) {
        b16(b, v);
    } else {
        b8(b, v & 0xff);
        b8(b, v >> 8);
    }
}

static void w32(B *b, uint32_t v)
{
    if (g_be) {
        b32(b, v);
    } else {
        w16(b, v & 0xffff);
        w16(b, v >> 16);
    }
}

static void ng_block(B *out, uint32_t type, const B *body)
{
    size_t padded = (body->n + 3) & ~(size_t)3;
    w32(out, type);
    w32(out, (uint32_t)(12 + padded));
    bb(out, body);
    bz(out, padded - body->n);
    w32(out, (uint32_t)(12 + padded));
}

static void ng_shb(B *out)
{
    B b = {.n = 0};
    w32(&b, 0x1a2b3c4d);
    w16(&b, 1);
    w16(&b, 0);
    w32(&b, 0xffffffff);
    w32(&b, 0xffffffff);
    /* an option: shb_userappl "t" */
    w16(&b, 4);
    w16(&b, 1);
    bs(&b, "t");
    bz(&b, 3);
    w16(&b, 0);
    w16(&b, 0);
    ng_block(out, 0x0a0d0d0a, &b);
}

/* tsresol < 0: no option; link type and snaplen as given, plus a name option to be skipped */
static void ng_idb(B *out, unsigned link, uint32_t snap, int tsresol)
{
    B b = {.n = 0};
    w16(&b, link);
    w16(&b, 0);
    w32(&b, snap);
    w16(&b, 2);     /* if_name */
    w16(&b, 4);
    bs(&b, "eth0");
    if (tsresol >= 0) {
        w16(&b, 9);
        w16(&b, 1);
        b8(&b, (unsigned)tsresol);
        bz(&b, 3);
    }
    w16(&b, 0);
    w16(&b, 0);
    ng_block(out, 0x00000001, &b);
}

static void ng_epb(B *out, unsigned ifid, uint64_t ticks, const B *fr, bool with_opt)
{
    B b = {.n = 0};
    w32(&b, ifid);
    w32(&b, (uint32_t)(ticks >> 32));
    w32(&b, (uint32_t)ticks);
    w32(&b, (uint32_t)fr->n);
    w32(&b, (uint32_t)fr->n);
    bb(&b, fr);
    bz(&b, ((fr->n + 3) & ~(size_t)3) - fr->n);
    if (with_opt) {
        w16(&b, 1);     /* opt_comment */
        w16(&b, 2);
        bs(&b, "hi");
        bz(&b, 2);
        w16(&b, 0);
        w16(&b, 0);
    }
    ng_block(out, 0x00000006, &b);
}

static void ng_spb(B *out, const B *fr, size_t origlen)
{
    B b = {.n = 0};
    w32(&b, (uint32_t)origlen);
    bn(&b, fr->d, fr->n);
    ng_block(out, 0x00000003, &b);
}

static void test_pcapng_one(bool be)
{
    g_be = be;
    B fr[4], file = {.n = 0}, odd, big;
    f_tcp4(&fr[0], MAC_A, MAC_B, IP_A, IP_B, 1, 2, 0x10);
    f_udp4(&fr[1], MAC_B, MAC_A, IP_B, IP_A, 3, 4, &(B){.n = 0});
    pad_to(&fr[1], 100);
    arp_frame(&fr[2], 1, MAC_A, IP_A, (const uint8_t[6]){0}, IP_B);
    f_udp4(&fr[3], MAC_B, MAC_A, IP_B, IP_A, 3, 4, &(B){.n = 0});
    pad_to(&fr[3], 61);                                 /* not a multiple of 4: padded in the block */
    odd = fr[3];
    f_udp4(&big, MAC_A, MAC_B, IP_A, IP_B, 1, 2, &(B){.n = 0});
    pad_to(&big, 2000);
    B skipme = {.n = 0};
    bs(&skipme, "this frame is on the wifi interface and not Ethernet");

    ng_shb(&file);
    ng_idb(&file, 1, 65535, -1);                        /* if 0: Ethernet, microseconds */
    ng_idb(&file, 1, 65535, 9);                         /* if 1: Ethernet, nanoseconds */
    ng_idb(&file, 105, 65535, 6);                       /* if 2: 802.11, skipped */
    const int64_t t0 = 1700000000123456LL;              /* microseconds */
    ng_epb(&file, 0, (uint64_t)t0, &fr[0], false);
    ng_epb(&file, 1, 1700000001987654321ULL, &fr[1], true);
    ng_epb(&file, 2, 5, &skipme, false);
    {
        B unk = {.n = 0};
        w32(&unk, 0x11223344);
        w32(&unk, 0x55667788);
        ng_block(&file, 0x00000bad, &unk);              /* an unknown block type */
        ng_block(&file, 0x00000005, &unk);              /* an interface statistics block */
    }
    ng_spb(&file, &fr[2], fr[2].n);                     /* simple packet block: on interface 0 */
    ng_epb(&file, 7, 5, &fr[0], false);                 /* no such interface: skipped */
    {   /* a simple packet block of 61 bytes carries 64 bytes of data with padding */
        B body = {.n = 0};
        w32(&body, 61);
        bb(&body, &odd);
        bz(&body, 3);
        ng_block(&file, 0x00000003, &body);
    }
    ng_epb(&file, 0, (uint64_t)t0 + 1000000, &odd, false);
    ng_epb(&file, 0, (uint64_t)t0 + 2000000, &big, false);
    ng_epb(&file, 0, (uint64_t)t0 + 3000000, &fr[0], false);

    for (int mode = 0; mode < 2; mode++) {
        mem_t m;
        mem_init(&m, &file, mode ? 3 : 0);
        ethd_pcap_reader_t r;
        uint8_t out[1500];
        size_t cl, ol;
        int64_t ts;
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
        CHECK(r.fmt == 2 && r.swap == (be == host_is_le()));
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
        CHECK(r.n_ifs == 3 && r.if_ok[0] && r.if_ok[1] && !r.if_ok[2]);
        CHECK(r.if_tsdiv[0] == 1000000 && r.if_tsdiv[1] == 1000000000);
        CHECK(cl == fr[0].n && ol == fr[0].n && ts == t0 && memcmp(out, fr[0].d, cl) == 0);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
        CHECK(cl == fr[1].n && memcmp(out, fr[1].d, cl) == 0 && ts == 1700000001987654LL);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);   /* the SPB */
        CHECK(cl == fr[2].n && ol == fr[2].n && ts == 0 && memcmp(out, fr[2].d, cl) == 0);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);   /* the 61-byte SPB */
        CHECK(cl == 61 && ol == 61 && memcmp(out, odd.d, 61) == 0);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);   /* the 61-byte EPB */
        CHECK(cl == 61 && ts == t0 + 1000000 && memcmp(out, odd.d, 61) == 0);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_E_SIZE);
        CHECK(cl == 2000 && ol == 2000 && ts == t0 + 2000000);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK);
        CHECK(cl == fr[0].n && ts == t0 + 3000000 && memcmp(out, fr[0].d, cl) == 0);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_EOF);
        CHECK(r.frames_read == 6 && r.frames_skipped == 3);     /* the 802.11 and unknown-interface EPBs, the big one */
    }

    /* every cut inside the file is an error, never a crash or a hang (a cut on a block boundary
       is a shorter file) */
    for (size_t n = 0; n < file.n; n++) {
        mem_t m = {.d = file.d, .n = n, .pos = 0, .chunk = 0};
        uint8_t *copy = dup_n(file.d, n);
        m.d = copy;
        ethd_pcap_reader_t r;
        uint8_t out[1500];
        size_t cl, ol;
        int64_t ts;
        int e = ethd_pcap_open(&r, mem_read, &m);
        if (e == ETHD_PCAP_OK) {
            int guard = 0;
            while ((e = ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts)) != ETHD_PCAP_EOF &&
                   e != ETHD_PCAP_E_FORMAT && guard++ < 100) {
            }
            CHECK(e == ETHD_PCAP_EOF || e == ETHD_PCAP_E_FORMAT);
        } else {
            CHECK(e == ETHD_PCAP_E_FORMAT);
        }
        free(copy);
    }

    /* a block length that is not a multiple of 4 */
    {
        B bad = {.n = 0};
        ng_shb(&bad);
        ng_idb(&bad, 1, 65535, -1);
        ng_epb(&bad, 0, 1, &fr[0], false);
        size_t at = bad.n - (12 + ((fr[0].n + 3) & ~(size_t)3) + 20);
        bad.d[at + (be ? 7 : 4)] ^= 2;      /* the block's total length, a bit flipped */
        mem_t m;
        mem_init(&m, &bad, 0);
        ethd_pcap_reader_t r;
        uint8_t out[1500];
        size_t cl, ol;
        int64_t ts;
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
        CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_E_FORMAT);
    }
}

static void test_pcapng(void)
{
    test_pcapng_one(false);
    test_pcapng_one(true);

    /* sections of both byte orders in one file, a binary timestamp resolution (2^-10 s) */
    B fr, file = {.n = 0};
    f_tcp4(&fr, MAC_A, MAC_B, IP_A, IP_B, 1, 2, 0x10);
    g_be = false;
    ng_shb(&file);
    ng_idb(&file, 1, 1500, 0x80 | 10);
    ng_epb(&file, 0, 1024 * 5 + 512, &fr, false);
    g_be = true;
    ng_shb(&file);
    ng_idb(&file, 1, 1500, 3);              /* milliseconds */
    ng_epb(&file, 0, 7123, &fr, false);
    ng_epb(&file, 1, 7123, &fr, false);     /* the new section has one interface only */
    g_be = false;
    mem_t m;
    mem_init(&m, &file, 0);
    ethd_pcap_reader_t r;
    uint8_t out[200];
    size_t cl, ol;
    int64_t ts;
    CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_OK);
    CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK && ts == 5500000);
    CHECK(r.if_tsdiv[0] == 1024);
    CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_OK && ts == 7123000);
    CHECK(r.if_tsdiv[0] == 1000 && r.n_ifs == 1);
    CHECK(ethd_pcap_next(&r, out, sizeof out, &cl, &ol, &ts) == ETHD_PCAP_EOF);
    CHECK(r.frames_read == 2 && r.frames_skipped == 1);

    /* a pcapng that starts with something other than a section header is not one */
    {
        B bad = {.n = 0};
        ng_idb(&bad, 1, 1500, -1);
        mem_init(&m, &bad, 0);
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_E_FORMAT);
        B shb = {.n = 0};
        ng_shb(&shb);
        shb.d[8] ^= 0xff;                   /* byte-order magic gone */
        mem_init(&m, &shb, 0);
        CHECK(ethd_pcap_open(&r, mem_read, &m) == ETHD_PCAP_E_FORMAT);
    }
}

int main(void)
{
    test_frames();
    test_ip();
    test_classify();
    test_arp();
    test_dhcp();
    test_lldp();
    test_cdp();
    test_stp();
    test_ra();
    test_text();
    test_summary();
    test_robust();
    test_stats_counts();
    test_stats_rates();
    test_stats_storm();
    test_stats_talkers();
    test_stats_vlans();
    test_stats_neighbors();
    test_stats_dhcp();
    test_stats_dup_ip();
    test_stats_stp();
    test_stats_ra();
    test_stats_events();
    test_stats_size();
    test_pcap_write();
    test_pcap_read();
    test_pcapng();
    return DONE();
}
