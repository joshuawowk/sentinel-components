/*
 * sapp_ethdec: Ethernet frame decoders, link statistics and PCAP files.
 *
 * Shared by the Ethernet tap app (CLKUP-3810) and the Ethernet diagnostic tool (CLKUP-3699).
 * Plain C11 with no ESP-IDF includes, so tests/host builds it on a PC. Every parser takes a
 * buffer and its length, never reads past it, and returns false on a truncated or malformed
 * input (an output struct may then be partly filled). Multi-byte fields on the wire are network
 * byte order; every integer in an output struct is host order.
 *
 * Written from the public standards (IEEE 802.3, 802.1Q, 802.1AB LLDP and its 802.1/802.3/
 * TIA-1057 LLDP-MED extensions, 802.1D/802.1w BPDUs, RFC 826 ARP, RFC 791/8200 IP, RFC 2131/2132
 * DHCP, RFC 4861 neighbor discovery, the published Cisco CDP TLV list, the libpcap and pcapng
 * file format documents) and Sentinel's own code; see CLEAN-ROOM.md.
 *
 * Thread safety: none. A caller that feeds a stats object from one task and reads it from
 * another holds its own lock around both.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- frames */

#define ETHD_MAX_VLANS 2

typedef struct {
    const uint8_t *dst, *src;       /* 6 bytes each, inside the caller's buffer */
    uint16_t ethertype;             /* after any VLAN tags; 0 for an 802.3 length frame */
    uint8_t n_vlans;                /* 0..ETHD_MAX_VLANS (802.1Q 0x8100, 802.1ad 0x88a8, 0x9100) */
    uint16_t vlan_id[ETHD_MAX_VLANS];   /* outer first */
    uint8_t vlan_pcp[ETHD_MAX_VLANS];
    bool llc;                       /* 802.3 length frame with an LLC header */
    uint8_t dsap, ssap, llc_ctrl;
    bool snap;                      /* LLC AA AA 03 + SNAP header */
    uint32_t snap_oui;              /* 24 bits */
    uint16_t snap_pid;
    const uint8_t *payload;         /* after the Ethernet, VLAN, LLC and SNAP headers */
    size_t payload_len;
    size_t frame_len;               /* the length passed in (FCS not expected) */
} ethd_frame_t;

/* False for a frame shorter than 14 bytes or with a truncated tag/LLC/SNAP header. */
bool ethd_parse_frame(const uint8_t *f, size_t len, ethd_frame_t *out);

bool ethd_is_broadcast(const uint8_t mac[6]);
bool ethd_is_multicast(const uint8_t mac[6]);   /* group bit set, broadcast included */

/* ---------------------------------------------------------------- IP */

typedef struct {
    uint8_t ver;                    /* 4 or 6 */
    uint8_t src[16], dst[16];       /* IPv4 in the first 4 bytes */
    uint8_t proto;                  /* IPv4 protocol / IPv6 next header after extension headers */
    uint8_t ttl;                    /* TTL or hop limit */
    bool fragment;                  /* not the first fragment: no L4 header */
    uint16_t sport, dport;          /* TCP/UDP; 0 otherwise */
    uint8_t tcp_flags;              /* TCP only */
    uint8_t icmp_type, icmp_code;   /* ICMP / ICMPv6 only */
    const uint8_t *l4;              /* L4 header (TCP/UDP/ICMP...) */
    size_t l4_len;
    const uint8_t *l7;              /* TCP/UDP payload; NULL otherwise */
    size_t l7_len;
} ethd_ip_t;

/* For ethertype 0x0800 and 0x86dd. */
bool ethd_parse_ip(const ethd_frame_t *fr, ethd_ip_t *out);

/* ---------------------------------------------------------------- protocol mix */

typedef enum {
    ETHD_P_OTHER = 0,
    ETHD_P_ARP,
    ETHD_P_IPV4_OTHER,
    ETHD_P_IPV6_OTHER,
    ETHD_P_ICMP,
    ETHD_P_ICMPV6,      /* except neighbor discovery and router advertisements below */
    ETHD_P_NDP,         /* ICMPv6 133-137 */
    ETHD_P_IGMP,
    ETHD_P_TCP,         /* TCP not matched by a port below */
    ETHD_P_UDP,         /* UDP not matched by a port below */
    ETHD_P_DHCP,        /* UDP 67/68 */
    ETHD_P_DHCPV6,      /* UDP 546/547 */
    ETHD_P_DNS,         /* UDP/TCP 53 */
    ETHD_P_MDNS,        /* UDP 5353 */
    ETHD_P_LLMNR,       /* UDP 5355 */
    ETHD_P_NBNS,        /* UDP 137/138 */
    ETHD_P_SSDP,        /* UDP 1900 */
    ETHD_P_NTP,         /* UDP 123 */
    ETHD_P_SNMP,        /* UDP 161/162 */
    ETHD_P_SYSLOG,      /* UDP 514 */
    ETHD_P_HTTP,        /* TCP 80/8080 */
    ETHD_P_HTTPS,       /* TCP 443, UDP 443 (QUIC) */
    ETHD_P_SSH,         /* TCP 22 */
    ETHD_P_TELNET,      /* TCP 23 */
    ETHD_P_SMB,         /* TCP 445/139 */
    ETHD_P_RDP,         /* TCP 3389 */
    ETHD_P_LLDP,        /* 0x88cc */
    ETHD_P_CDP,         /* SNAP 00000c/2000 */
    ETHD_P_STP,         /* LLC 42/42, SNAP 00000c/010b (PVST+) */
    ETHD_P_LACP,        /* 0x8809 subtype 1 */
    ETHD_P_EAPOL,       /* 0x888e */
    ETHD_P_VLAN_ONLY,   /* not used by ethd_classify; reserved */
    ETHD_P_COUNT
} ethd_proto_t;

/* Short display name ("DHCP", "LLDP", "Other"). */
const char *ethd_proto_name(ethd_proto_t p);

/* The protocol of a parsed frame. ip may be NULL; when given, it is filled for IP frames. */
ethd_proto_t ethd_classify(const ethd_frame_t *fr, ethd_ip_t *ip);

/* ---------------------------------------------------------------- ARP */

typedef struct {
    uint16_t op;                    /* 1 request, 2 reply */
    uint8_t sha[6], spa[4], tha[6], tpa[4];
    bool gratuitous;                /* spa == tpa */
    bool probe;                     /* request with spa 0.0.0.0 (RFC 5227) */
} ethd_arp_t;

/* payload = the frame's payload for ethertype 0x0806 (Ethernet/IPv4 ARP only). */
bool ethd_parse_arp(const uint8_t *p, size_t len, ethd_arp_t *out);

/* ---------------------------------------------------------------- DHCPv4 */

#define ETHD_DHCP_DISCOVER 1
#define ETHD_DHCP_OFFER    2
#define ETHD_DHCP_REQUEST  3
#define ETHD_DHCP_DECLINE  4
#define ETHD_DHCP_ACK      5
#define ETHD_DHCP_NAK      6
#define ETHD_DHCP_RELEASE  7
#define ETHD_DHCP_INFORM   8

typedef struct {
    uint8_t op;                     /* 1 BOOTREQUEST, 2 BOOTREPLY */
    uint8_t msg_type;               /* option 53; 0 if absent (plain BOOTP) */
    uint32_t xid;
    uint8_t chaddr[6];
    uint8_t ciaddr[4], yiaddr[4], siaddr[4], giaddr[4];
    bool has_server_id;  uint8_t server_id[4];      /* option 54 */
    bool has_requested;  uint8_t requested_ip[4];   /* option 50 */
    bool has_subnet;     uint8_t subnet[4];         /* option 1 */
    bool has_router;     uint8_t router[4];         /* option 3, first address */
    uint8_t n_dns;       uint8_t dns[2][4];         /* option 6, first two */
    bool has_lease;      uint32_t lease_s;          /* option 51 */
    char hostname[64];                              /* option 12 */
    char domain[64];                                /* option 15 */
    char vendor_class[64];                          /* option 60 */
    bool has_relay_info;                            /* option 82 present */
} ethd_dhcp_t;

/* p = the UDP payload (BOOTP header + magic cookie + options). */
bool ethd_parse_dhcp(const uint8_t *p, size_t len, ethd_dhcp_t *out);
/* "Discover", "Offer", ... "BOOTP" for 0, "?" for an unknown type. */
const char *ethd_dhcp_type_name(uint8_t msg_type);

/* ---------------------------------------------------------------- LLDP */

#define ETHD_LLDP_MAX_VLANS 8

typedef struct {
    uint8_t chassis_subtype;
    char chassis_id[64];            /* MAC as aa:bb:cc:dd:ee:ff, network address as text, else the string */
    uint8_t port_subtype;
    char port_id[64];
    uint16_t ttl;
    char port_desc[96];
    char sys_name[96];
    char sys_desc[192];
    bool has_caps;  uint16_t caps, caps_enabled;    /* bit 0 Other ... bit 2 Bridge, 4 Router, 7 Station */
    char mgmt_addr[48];             /* first management address as text */
    /* IEEE 802.1 (OUI 00-80-C2) */
    bool has_pvid;  uint16_t pvid;                  /* subtype 1 port VLAN ID */
    uint8_t n_vlans;
    uint16_t vlan_id[ETHD_LLDP_MAX_VLANS];          /* subtype 3 VLAN name */
    char vlan_name[ETHD_LLDP_MAX_VLANS][33];
    /* IEEE 802.3 (OUI 00-12-0F) */
    bool has_macphy; bool autoneg_supported, autoneg_enabled; uint16_t mau_type;    /* subtype 1 */
    bool has_power;  bool power_pse; uint8_t power_class;   /* subtype 2; class 0..8 as sent (1 = class 0) */
    uint16_t power_requested_dw, power_allocated_dw;        /* 0.1 W, 0 when absent */
    bool has_max_frame; uint16_t max_frame;                 /* subtype 4 */
    /* TIA-1057 LLDP-MED (OUI 00-12-BB) */
    bool has_med_policy; uint8_t med_app_type; bool med_tagged;
    uint16_t med_vlan; uint8_t med_pcp, med_dscp;           /* subtype 2, first policy */
    bool has_med_power;  uint16_t med_power_dw; uint8_t med_power_prio;   /* subtype 4 */
} ethd_lldp_t;

/* p = the frame payload for ethertype 0x88cc. Needs the chassis ID, port ID and TTL TLVs. */
bool ethd_parse_lldp(const uint8_t *p, size_t len, ethd_lldp_t *out);
/* "Bridge, Router" from a capabilities bit mask; "" for 0. */
void ethd_lldp_caps_str(uint16_t caps, char *out, size_t n);

/* ---------------------------------------------------------------- CDP */

typedef struct {
    uint8_t version, ttl;
    char device_id[64];
    char port_id[64];
    char platform[64];
    char software[192];             /* version string, first line */
    char vtp_domain[33];
    char sys_name[64];
    uint32_t caps;                  /* bit 0 Router, 1 TB bridge, 2 SR bridge, 3 Switch, 4 Host, 5 IGMP, 6 Repeater, 7 Phone */
    bool has_native_vlan; uint16_t native_vlan;
    bool has_voice_vlan;  uint16_t voice_vlan;      /* appliance VLAN-ID TLV */
    char addr[48];                  /* first IPv4 address of the Addresses TLV */
    char mgmt_addr[48];             /* first IPv4 address of the Management Addresses TLV */
    bool has_duplex; bool full_duplex;
    bool has_power;  uint16_t power_mw;
} ethd_cdp_t;

/* p = the frame payload after SNAP OUI 00-00-0C PID 0x2000. */
bool ethd_parse_cdp(const uint8_t *p, size_t len, ethd_cdp_t *out);
/* "Router, Switch, Phone"; "" for 0. */
void ethd_cdp_caps_str(uint32_t caps, char *out, size_t n);

/* ---------------------------------------------------------------- STP */

typedef struct {
    uint8_t version;                /* 0 STP, 2 RSTP, 3 MSTP */
    uint8_t bpdu_type;              /* 0x00 config, 0x80 TCN, 0x02 RST/MST */
    uint8_t flags;
    bool tc;                        /* topology change flag, or a TCN BPDU */
    uint8_t root_id[8];             /* priority (2 bytes) + MAC */
    uint32_t root_cost;
    uint8_t bridge_id[8];
    uint16_t port_id;
    uint16_t msg_age, max_age, hello, fwd_delay;    /* 1/256 s as on the wire */
    bool pvst;                      /* Cisco PVST+ (SNAP 00000c/010b) */
    uint16_t pvst_vlan;             /* from the PVST+ originating VLAN TLV, 0 if absent */
} ethd_stp_t;

/* p = the BPDU (after LLC 42 42 03, or after the PVST+ SNAP header); pvst says which. */
bool ethd_parse_stp(const uint8_t *p, size_t len, bool pvst, ethd_stp_t *out);
/* "32768/00:11:22:33:44:55" (priority/MAC) for an 8-byte bridge ID. */
void ethd_bridge_id_str(const uint8_t id[8], char *out, size_t n);

/* ---------------------------------------------------------------- IPv6 router advertisements */

typedef struct {
    uint8_t hop_limit;
    bool managed, other;            /* M and O flags */
    uint16_t router_lifetime_s;
    bool has_src_mac;  uint8_t src_mac[6];
    bool has_prefix;   uint8_t prefix[16]; uint8_t prefix_len;   /* first prefix information option */
    bool has_mtu;      uint32_t mtu;
    bool has_rdnss;    uint8_t rdnss[16];                         /* first RDNSS address */
} ethd_ra_t;

/* p = the ICMPv6 message (type 134 first). */
bool ethd_parse_ra(const uint8_t *p, size_t len, ethd_ra_t *out);

/* ---------------------------------------------------------------- text */

void ethd_mac_str(const uint8_t mac[6], char out[18]);
void ethd_ip4_str(const uint8_t ip[4], char out[16]);
void ethd_ip6_str(const uint8_t ip[16], char out[40]);     /* RFC 5952 compressed form */

/* One-line description of a frame, like a capture tool's info column:
 * "LLDP sw-core-1 port Gi1/0/12 VLAN 10", "DHCP Offer 192.168.1.50 from 192.168.1.1",
 * "ARP who has 10.0.0.1? tell 10.0.0.5", "TCP 10.0.0.5:51544 > 10.0.0.1:443 [S]".
 * Always NUL-terminates out (n >= 1). */
void ethd_summary(const uint8_t *frame, size_t len, char *out, size_t n);

/* ---------------------------------------------------------------- link statistics */

/* One object per tapped link. Directions: 0 and 1 (a tap's two monitor ports; a single
 * source such as a SPAN port or a replayed file uses 0). Times are the caller's microseconds
 * (monotonic for live capture, the file's timestamps for a replay); they must not go backwards
 * per object by more than a second. */
typedef struct ethd_stats ethd_stats_t;

ethd_stats_t *ethd_stats_create(void);      /* malloc; NULL when out of memory */
void ethd_stats_destroy(ethd_stats_t *s);
void ethd_stats_reset(ethd_stats_t *s);
void ethd_stats_feed(ethd_stats_t *s, int dir, const uint8_t *frame, size_t len, int64_t t_us);
/* Closes the counted second at the caller's clock without a frame, so fps and mbps drop to 0 on an
 * idle link (rates are otherwise updated only when a frame arrives). Optional. */
void ethd_stats_tick(ethd_stats_t *s, int64_t t_us);

typedef struct {
    uint64_t frames, bytes;
    uint64_t bcast, mcast;          /* frames */
    uint64_t runts;                 /* shorter than 14 bytes (not decoded) */
    uint64_t tagged;                /* with at least one VLAN tag */
    double fps, mbps;               /* over the last full second */
    double peak_fps, peak_mbps;
    double bcast_fps;               /* broadcast frames per second, last full second */
    uint64_t proto[ETHD_P_COUNT];   /* frames per protocol */
} ethd_dir_stats_t;

void ethd_stats_dir(const ethd_stats_t *s, int dir, ethd_dir_stats_t *out);

typedef struct {
    uint8_t mac[6];
    bool has_ip4; uint8_t ip4[4];   /* last IPv4 source address seen from this MAC */
    uint16_t vlan;                  /* last outer VLAN, 0 untagged */
    uint64_t frames, bytes;         /* sent by this MAC, both directions */
    int64_t last_us;
} ethd_talker_t;

/* Up to max talkers, most bytes first. Tracks at least 256 MACs; when full, the least
 * recently seen entry is replaced. Returns the number written. */
int ethd_stats_talkers(const ethd_stats_t *s, ethd_talker_t *out, int max);

typedef struct {
    uint16_t vid;
    uint64_t frames;
    int64_t last_us;
} ethd_vlan_t;

/* VLAN IDs seen (outer tag), most frames first. At least 64 tracked. */
int ethd_stats_vlans(const ethd_stats_t *s, ethd_vlan_t *out, int max);

typedef enum { ETHD_NB_LLDP = 1, ETHD_NB_CDP = 2 } ethd_nb_kind_t;

typedef struct {
    ethd_nb_kind_t kind;
    int dir;
    uint8_t src[6];
    uint32_t count;
    int64_t first_us, last_us;
    union { ethd_lldp_t lldp; ethd_cdp_t cdp; } u;  /* last announcement */
} ethd_neighbor_t;

/* Distinct LLDP/CDP neighbors (by kind + chassis/device ID + port ID), newest first. At least
 * 8 tracked. */
int ethd_stats_neighbors(const ethd_stats_t *s, ethd_neighbor_t *out, int max);

typedef struct {
    uint8_t server_id[4];           /* option 54, or the IPv4 source when absent */
    uint8_t mac[6];                 /* Ethernet source of its replies */
    uint64_t offers, acks, naks;
    int64_t first_us, last_us;
    uint8_t last_yiaddr[4];
    bool has_router; uint8_t router[4];
    bool has_subnet; uint8_t subnet[4];
    uint8_t n_dns;   uint8_t dns[2][4];
    uint32_t lease_s;
} ethd_dhcp_server_t;

typedef struct {
    uint64_t by_type[9];            /* index = DHCP message type 1..8; [0] = BOOTP without type */
} ethd_dhcp_counts_t;

/* DHCP servers that answered (offer, ack or nak), oldest first. At least 8 tracked. */
int ethd_stats_dhcp_servers(const ethd_stats_t *s, ethd_dhcp_server_t *out, int max);
void ethd_stats_dhcp_counts(const ethd_stats_t *s, ethd_dhcp_counts_t *out);

typedef struct {
    bool seen;
    ethd_stp_t last;                /* last BPDU */
    uint64_t bpdus, tc_count;
    int64_t last_us;
} ethd_stp_state_t;

void ethd_stats_stp(const ethd_stats_t *s, ethd_stp_state_t *out);

typedef struct {
    uint8_t mac[6];
    uint8_t ip6[16];                /* link-local source address */
    ethd_ra_t ra;                   /* last advertisement */
    uint64_t count;
    int64_t last_us;
} ethd_router_t;

/* IPv6 routers that sent router advertisements, oldest first. At least 4 tracked. */
int ethd_stats_routers(const ethd_stats_t *s, ethd_router_t *out, int max);

/* Notable events, in order. Each has a sequence number starting at 1; the object keeps the
 * last 64. */
typedef enum {
    ETHD_EV_NEIGHBOR = 1,           /* a new LLDP/CDP neighbor */
    ETHD_EV_DHCP_SERVER,            /* the first DHCP server */
    ETHD_EV_ROGUE_DHCP,             /* a second (or later) DHCP server answering */
    ETHD_EV_DUP_IP,                 /* ARP: one IPv4 address from two MACs within 60 s */
    ETHD_EV_STP_ROOT,               /* the first root bridge, or a change of root bridge */
    ETHD_EV_STP_TC,                 /* topology change (at most one event per 10 s) */
    ETHD_EV_RA_ROUTER,              /* a new IPv6 router */
    ETHD_EV_VLAN,                   /* a new VLAN ID */
    ETHD_EV_BCAST_STORM,            /* broadcast > 1000 frames/s in a full second (at most one per 10 s) */
} ethd_ev_type_t;

typedef struct {
    uint32_t seq;
    ethd_ev_type_t type;
    int dir;
    int64_t t_us;
    char text[112];                 /* "Second DHCP server 10.0.0.9 (aa:bb:..) answering" */
} ethd_event_t;

/* Events with seq > after, oldest first, up to max. *last gets the newest seq returned (or
 * after if none). */
int ethd_stats_events(const ethd_stats_t *s, uint32_t after, ethd_event_t *out, int max,
                      uint32_t *last);

/* ---------------------------------------------------------------- PCAP files */

#define ETHD_PCAP_HDR_LEN 24
#define ETHD_PCAP_REC_HDR_LEN 16

/* Classic libpcap: magic a1b2c3d4 (microseconds), version 2.4, LINKTYPE_ETHERNET (1). Written
 * little-endian. */
void ethd_pcap_file_header(uint8_t out[ETHD_PCAP_HDR_LEN], uint32_t snaplen);
/* A record header + min(len, snaplen) bytes of the frame into out. t_us = microseconds since the
 * Unix epoch. Returns the bytes written, or 0 if cap is too small. */
size_t ethd_pcap_record(uint8_t *out, size_t cap, int64_t t_us, const uint8_t *frame, size_t len,
                        uint32_t snaplen);

/* Reader for classic pcap (either byte order, micro- or nanosecond magic) and pcapng (SHB, IDB,
 * EPB, SPB, any byte order, if_tsresol; other blocks skipped). Only LINKTYPE_ETHERNET
 * interfaces; packets on other interfaces are skipped. Reads through a callback so it works on
 * FILE*, a socket or a memory buffer. */
typedef size_t (*ethd_read_fn)(void *ctx, void *buf, size_t n);   /* returns bytes read, 0 at end */

#define ETHD_PCAP_MAX_IFS 8

typedef struct {
    ethd_read_fn read;
    void *ctx;
    uint8_t fmt;                    /* 1 pcap, 2 pcapng */
    bool swap;                      /* file byte order differs from the host's */
    bool nsec;                      /* classic pcap with nanosecond timestamps */
    uint32_t snaplen;
    uint8_t n_ifs;
    uint8_t if_ok[ETHD_PCAP_MAX_IFS];       /* interface is Ethernet */
    uint64_t if_tsdiv[ETHD_PCAP_MAX_IFS];   /* ticks per second (pcapng if_tsresol), 1000000 default */
    uint64_t frames_read, frames_skipped;
} ethd_pcap_reader_t;

#define ETHD_PCAP_OK        0
#define ETHD_PCAP_EOF       1
#define ETHD_PCAP_E_FORMAT  (-1)    /* not a pcap/pcapng file, or a malformed block */
#define ETHD_PCAP_E_LINK    (-2)    /* classic pcap whose link type is not Ethernet */
#define ETHD_PCAP_E_SIZE    (-3)    /* a record larger than the caller's buffer (skipped; call again) */

/* Reads and checks the file header. ETHD_PCAP_OK or a negative error. */
int ethd_pcap_open(ethd_pcap_reader_t *r, ethd_read_fn read, void *ctx);
/* Next Ethernet frame: ETHD_PCAP_OK with *caplen bytes in buf (*origlen = length on the wire,
 * *t_us = microseconds since the epoch), ETHD_PCAP_EOF at the end, or a negative error. */
int ethd_pcap_next(ethd_pcap_reader_t *r, uint8_t *buf, size_t cap, size_t *caplen,
                   size_t *origlen, int64_t *t_us);

#ifdef __cplusplus
}
#endif
