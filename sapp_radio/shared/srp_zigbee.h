/*
 * Sentinel radio protocol: the Zigbee mode (SRP_MODE_ZIGBEE), message types 0x90-0x9F.
 *
 * The C5 runs Espressif's Zigbee stack (esp-zigbee-lib) in its own image, firmware/c5_zigbee. The
 * Tab5 reads the stack's own view of the network: its state, the neighbour and route tables, live
 * link quality, and beacon and energy scans (the read side), and it takes part in a network: forms
 * one as the coordinator or joins one as a router, opens permit-join, leaves, and asks other devices for
 * their neighbour tables, endpoints, descriptors and attributes (the write side). The requests, replies
 * and events are listed in srp_msg.h; this file holds the layouts and codecs of the ones the C5 image
 * answers (NET, STATE, PERMIT, LEAVE, NBR, ROUTE, MGMT_LQI, LINK, DEVICES, DISCOVER, ZCL_READ, SCAN,
 * STATS, RESULT). ZCL_WRITE and OTA are listed in srp_msg.h only. Payloads are little-endian and grow
 * only at the end. Plain C, no ESP-IDF.
 *
 * Addresses. A short address and a PAN ID are u16. An IEEE (extended) address and an extended PAN
 * ID are 8 bytes in the order the stack stores them: the u64 value in little-endian, so the first
 * byte is the least significant, the reverse of how an address is usually printed. The codecs copy
 * the 8 bytes as they are.
 *
 * The Tab5 asks for a scan, the C5 answers at once and sends the result as an event when the radio
 * is done (every handler answers within about 100 ms).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "srp.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SRP_T_ZB_NET      = 0x90,
    SRP_T_ZB_STATE    = 0x91,
    SRP_T_ZB_PERMIT   = 0x92,
    SRP_T_ZB_LEAVE    = 0x93,
    SRP_T_ZB_NBR      = 0x94,
    SRP_T_ZB_ROUTE    = 0x95,
    SRP_T_ZB_MGMT_LQI = 0x96,
    SRP_T_ZB_LINK     = 0x97,
    SRP_T_ZB_DEVICES  = 0x98,
    SRP_T_ZB_DISCOVER = 0x99,
    SRP_T_ZB_ZCL_READ = 0x9A,
    SRP_T_ZB_ZCL_WRITE = 0x9B,  /* srp_msg.h only: the image answers SRP_ERR_UNSUPPORTED */
    SRP_T_ZB_SCAN     = 0x9C,
    SRP_T_ZB_OTA      = 0x9D,   /* srp_msg.h only: the image answers SRP_ERR_UNSUPPORTED */
    SRP_T_ZB_STATS    = 0x9E,
    SRP_T_ZB_RESULT   = 0x9F,
};

#define SRP_ZB_CH_MIN       11u
#define SRP_ZB_CH_MAX       26u
/* Channels 11-26 as a mask: bit n is channel n. */
#define SRP_ZB_CH_ALL       0x07FFF800u
#define SRP_ZB_ADDR_LEN     8u

/* ZB_NET: op */
#define SRP_ZB_NET_STOP     0u      /* give up searching or forming; the stack keeps running until the mode ends */
#define SRP_ZB_NET_JOIN     1u      /* join as a router (network steering) */
#define SRP_ZB_NET_FORM     2u      /* form a network as the coordinator */
/* ZB_NET: channel mask. 0 means every channel 11-26 for a join and for STOP; for a FORM it means SRP_ZB_FORM_DEFAULT_MASK
 * (channels 15, 20 and 25: clear of Wi-Fi 1, 6 and 11); the stack picks the quietest channel of the mask by an energy
 * scan, so a mask of one channel forms on that channel. */
#define SRP_ZB_FORM_DEFAULT_MASK ((1u << 15) | (1u << 20) | (1u << 25))
/* No silent resume. Every start of the mode erases the stack's storage (the zb_storage partition, where the stack keeps
 * the network it was on) before the stack starts, so the C5 comes up on no network, whatever it was on before, and is
 * on one only after a NET request in this mode session.
 *
 * ZB_NET: flags
 *   SRP_ZB_NET_F_FACTORY_NEW: forget the network the stack holds first (a local reset: the C5 leaves it and erases
 *     it). When the stack holds one (joined, formed, detached, or the error state after one), this is all the request
 *     does, and only with op STOP (a JOIN or FORM with the flag gets SRP_ERR_BUSY there): the reply is empty, then a
 *     ZB_STATE event (idle) and a ZB_RESULT event (token 0, class stack, SRP_ZB_STK_LEFT); join or form after that.
 *     When the stack holds no network the flag changes nothing and the op runs. When the stack cannot erase in place
 *     (its start failed, state error, or it holds a half-formed network it will not reset), the reply is empty and
 *     the C5 restarts a moment later (a hello event): the next start of the mode erases the storage.
 *   SRP_ZB_NET_F_KEEP: reserved, answers SRP_ERR_UNSUPPORTED. Resuming a stored network is not built: with the
 *     storage erased at every start there is nothing stored to resume.
 * ZB_NET: ext_pan, optional (a 7-byte NET has none): 8 bytes, the extended PAN ID as the u64 in little-endian; all
 * zero means any. A JOIN takes only a network with this extended PAN ID; a FORM forms with it (zero: a random one).
 * All ones is refused (SRP_ERR_BAD_PAYLOAD). STOP ignores it. */
#define SRP_ZB_NET_F_FACTORY_NEW 0x01u
#define SRP_ZB_NET_F_KEEP        0x02u  /* reserved: SRP_ERR_UNSUPPORTED */

typedef struct {
    uint8_t op;                 /* SRP_ZB_NET_* */
    uint32_t channel_mask;      /* 0: all, 11 to 26 */
    uint8_t flags;
    int8_t tx_dbm;              /* capped for the region, as in the 802.15.4 mode */
    uint8_t ext_pan[SRP_ZB_ADDR_LEN];   /* all zero: any */
} srp_zb_net_t;
#define SRP_ZB_NET_LEN     15u
#define SRP_ZB_NET_MIN_LEN 7u   /* without ext_pan: any */

/* ZB_STATE: state */
#define SRP_ZB_ST_IDLE      0u  /* the stack runs, on no network */
#define SRP_ZB_ST_SEARCHING 1u
#define SRP_ZB_ST_JOINED    2u
#define SRP_ZB_ST_FORMING   3u
#define SRP_ZB_ST_FORMED    4u
#define SRP_ZB_ST_DETACHED  5u  /* lost its network, or told to leave and rejoin it: trying to get back */
#define SRP_ZB_ST_ERROR     6u
/* ZB_STATE: role, the stack's ezb_nwk_device_type_t */
#define SRP_ZB_ROLE_COORDINATOR 0u
#define SRP_ZB_ROLE_ROUTER      1u
#define SRP_ZB_ROLE_END_DEVICE  2u
#define SRP_ZB_ROLE_NONE        3u

typedef struct {
    uint8_t state;              /* SRP_ZB_ST_* */
    uint8_t role;               /* SRP_ZB_ROLE_* */
    uint8_t channel;            /* 0 when on no network */
    uint16_t pan_id;
    uint16_t short_addr;
    uint8_t ext_pan[SRP_ZB_ADDR_LEN];
    uint8_t ieee[SRP_ZB_ADDR_LEN];      /* this device's own address */
    uint8_t update_id;
    uint8_t children;           /* neighbours that are this device's children */
    uint8_t fresh_routers;      /* routers with a fresh link (outgoing cost not 0) */
} srp_zb_state_t;
#define SRP_ZB_STATE_LEN 26u

/* ZB_NBR and ZB_ROUTE requests: a page of the table. max 0: as many as fit. */
typedef struct {
    uint16_t first;
    uint8_t max;
} srp_zb_page_t;
#define SRP_ZB_PAGE_LEN 3u
/* Reply: u16 total entries, u8 n, then n records. */
#define SRP_ZB_LIST_HDR_LEN 3u
#define SRP_ZB_LIST_MAX     64u     /* records the C5 puts in one reply, at most */

/* ZB_NBR record, 18 bytes */
#define SRP_ZB_REL_PARENT   0u
#define SRP_ZB_REL_CHILD    1u
#define SRP_ZB_REL_SIBLING  2u
#define SRP_ZB_REL_OTHER    3u
#define SRP_ZB_NBR_F_RX_ON  0x01u   /* receiver on when idle */
#define SRP_ZB_NBR_F_FRESH  0x02u   /* the link is fresh: outgoing cost not 0 */
typedef struct {
    uint16_t short_addr;
    uint8_t ieee[SRP_ZB_ADDR_LEN];
    uint8_t relationship;       /* SRP_ZB_REL_* */
    uint8_t flags;              /* SRP_ZB_NBR_F_* */
    uint8_t lqi;
    int8_t rssi;
    uint8_t outgoing_cost;
    uint8_t age;                /* link status periods since the last link status */
    uint16_t child_timeout_s;   /* a child's aging counter in seconds, 0xFFFF when 65535 or more; 0 for others */
} srp_zb_nbr_t;
#define SRP_ZB_NBR_LEN 18u

/* ZB_ROUTE record, 6 bytes */
#define SRP_ZB_RT_ACTIVE        0u
#define SRP_ZB_RT_DISCOVERING   1u
#define SRP_ZB_RT_FAILED        2u
#define SRP_ZB_RT_INACTIVE      3u
#define SRP_ZB_RT_F_MANY_TO_ONE     0x01u
#define SRP_ZB_RT_F_RECORD_REQUIRED 0x02u
#define SRP_ZB_RT_F_NO_CACHE        0x04u
typedef struct {
    uint16_t dest;
    uint16_t next_hop;
    uint8_t status;             /* SRP_ZB_RT_* */
    uint8_t flags;              /* SRP_ZB_RT_F_* */
} srp_zb_route_t;
#define SRP_ZB_ROUTE_LEN 6u

/* ZB_LINK: sample the neighbour table every interval_s and send the changes as events. */
typedef struct {
    uint8_t on;
    uint16_t interval_s;        /* 5-60; ignored when on is 0 */
} srp_zb_link_req_t;
#define SRP_ZB_LINK_REQ_LEN 3u
#define SRP_ZB_LINK_INTERVAL_MIN 5u
#define SRP_ZB_LINK_INTERVAL_MAX 60u

typedef struct {
    uint16_t short_addr;
    uint8_t lqi;
    int8_t rssi;
    uint8_t fresh;              /* 0 or 1 */
    uint32_t uptime_ms;         /* the C5's clock when sampled */
} srp_zb_link_ev_t;
#define SRP_ZB_LINK_EV_LEN 9u

/* ZB_SCAN: kind */
#define SRP_ZB_SCAN_ENERGY  1u
#define SRP_ZB_SCAN_BEACON  2u
/* ZB_SCAN request: u8 kind, u32 channel mask, u16 dwell ms, then an optional u16 token (added 2026-12-08, #103). A
 * request of 7 bytes, or with token 0, has no token, and its end event echoes 0. An image built before that reads
 * the first 7 bytes and ignores the token. */
typedef struct {
    uint8_t kind;
    uint32_t channel_mask;      /* bit n = channel n, 11-26 */
    uint16_t dwell_ms;          /* per channel, 0 for the default (SRP_ZB_DWELL_DEFAULT_MS), up to SRP_ZB_DWELL_MAX_MS */
    uint16_t token;             /* 0: none (the request is put in 7 bytes) */
} srp_zb_scan_req_t;
#define SRP_ZB_SCAN_REQ_LEN     7u  /* the shortest request: no token */
#define SRP_ZB_SCAN_REQ_TOK_LEN 9u  /* with the token */
#define SRP_ZB_DWELL_DEFAULT_MS 250u
#define SRP_ZB_DWELL_MAX_MS     1000u
/* The stack's scan duration n for a dwell: the smallest n (0-14) with (2^n + 1) * 15.36 ms >= dwell. */
uint8_t srp_zb_scan_exp(uint16_t dwell_ms);

/* ZB_SCAN event, when the scan is done: u8 kind, u8 status, u8 count, then count records, then (added
 * 2026-12-08, #103) the tail: u16 token, u32 channel mask, u16 generation. The token and the mask are the request's, echoed;
 * the generation is the C5's scan number, counted up at each scan start and when a stuck scan is forgotten, for logs
 * (the token is what matches). An event without the tail is the old layout, from an older image: an older decoder checks
 * only that the records fit, so it reads the new layout and ignores the tail. The mask is the
 * one asked for, not the channels that were scanned: the stack reports no per-channel failure. */
#define SRP_ZB_SCAN_DONE        0u
#define SRP_ZB_SCAN_FAILED      1u  /* the radio was busy or the stack refused: no records */
#define SRP_ZB_SCAN_TRUNCATED   2u  /* done, but more beacons were heard than the event holds */
#define SRP_ZB_SCAN_EV_HDR_LEN  3u
#define SRP_ZB_SCAN_EV_TAIL_LEN 8u  /* u16 token, u32 channel mask, u16 generation */
#define SRP_ZB_ENERGY_LEN       2u  /* u8 channel, i8 highest dBm */
#define SRP_ZB_BEACON_LEN       16u /* u8 channel, u16 PAN, ext PAN[8], u16 short, u8 lqi, i8 rssi, u8 flags */
#define SRP_ZB_BEACON_MAX       64u /* records the C5 puts in one event, at most */
#define SRP_ZB_BCN_F_PERMIT_JOIN    0x01u
#define SRP_ZB_BCN_F_ROUTER_ROOM    0x02u
#define SRP_ZB_BCN_F_ENDDEV_ROOM    0x04u

typedef struct {
    uint8_t kind;
    uint8_t status;
    uint8_t count;
    const uint8_t *rec;         /* points into the payload it was read from */
    bool echo;                  /* the tail was there: token, channel_mask and gen are set (else 0) */
    uint16_t token;
    uint32_t channel_mask;
    uint16_t gen;
} srp_zb_scan_ev_t;

/* Whether a scan end event belongs to the request with this token and channel mask (srp_zb_scan_ev_match). */
typedef enum {
    SRP_ZB_SCAN_OTHER = 0,      /* the tail names another request: not this scan's end */
    SRP_ZB_SCAN_MINE = 1,       /* the tail names this request */
    SRP_ZB_SCAN_UNKNOWN = 2,    /* the old layout (no tail): it cannot tell; take it only with a check of your own */
} srp_zb_scan_match_t;

typedef struct {
    uint8_t channel;
    uint16_t pan_id;
    uint8_t ext_pan[SRP_ZB_ADDR_LEN];
    uint16_t short_addr;
    uint8_t lqi;
    int8_t rssi;
    uint8_t flags;              /* SRP_ZB_BCN_F_* */
} srp_zb_beacon_t;

/* ZB_STATS reply: seven u32. A counter the stack does not report is SRP_ZB_COUNTER_NA. */
#define SRP_ZB_COUNTER_NA 0xFFFFFFFFu
typedef struct {
    uint32_t tx, rx, retries, no_ack, route_discoveries;
    uint32_t heap_free, heap_min;
} srp_zb_stats_t;
#define SRP_ZB_STATS_LEN 28u

/* ZB_RESULT event: u16 token, u8 status class, u8 status, then optional text (no NUL). Token 0 is reserved for results
 * nobody asked for (a start or formation failure, a leave, an undone join); every request that carries a token must use
 * a non-zero one, and a request with token 0 is refused (SRP_ERR_BAD_PAYLOAD). The status is read by its class: ZDO,
 * APS and ZCL carry those layers' status codes, BDB the stack's raw commissioning status (ezb_bdb_comm_status_t), and
 * STACK one of the SRP_ZB_STK_* codes below, which belong to this protocol and are never a raw stack status. */
#define SRP_ZB_RES_OK    0u
#define SRP_ZB_RES_ZDO   1u
#define SRP_ZB_RES_APS   2u
#define SRP_ZB_RES_ZCL   3u
#define SRP_ZB_RES_STACK 4u
#define SRP_ZB_RES_BDB   5u
#define SRP_ZB_STK_NO_ANSWER 1u     /* no answer within 20 s: the request is given up */
#define SRP_ZB_STK_LEFT      2u     /* this C5 left its network and forgot it */
#define SRP_ZB_STK_UNDONE    3u     /* a join or form finished after NET STOP and was undone (local reset) */
#define SRP_ZB_STK_REJOIN    4u     /* told to leave and rejoin: the state is detached until it is back */
typedef struct {
    uint16_t token;
    uint8_t cls;                /* SRP_ZB_RES_* */
    uint8_t status;
    const char *text;           /* points into the payload; text_len bytes, not NUL-terminated */
    uint8_t text_len;
} srp_zb_result_t;
#define SRP_ZB_RESULT_HDR_LEN 4u
#define SRP_ZB_RESULT_TEXT_MAX 64u

/* ---- the write side ---- */

/* A target short address in PERMIT and LEAVE: SRP_ZB_TARGET_SELF (0xFFFE, not a short address a device can have) is this
 * C5 itself; 0 is the coordinator, here as everywhere else. */
#define SRP_ZB_TARGET_SELF      0xFFFEu
#define SRP_ZB_TARGET_COORD     0x0000u
#define SRP_ZB_TARGET_ROUTERS   0xFFFCu     /* broadcast to the coordinator and all routers */

/* ZB_PERMIT request, 5 bytes: u8 seconds (0 closes, 1-254 seconds, 0xFF open until closed), u16 target, u16 token (not
 * 0). Answered only on a network this C5 formed (state formed); in any other state, joined to another network
 * included, it answers SRP_ERR_DENIED. Reply: empty. For SRP_ZB_TARGET_SELF the reply is the result. For any other
 * target (0, which on a formed network is this C5 as the coordinator, a router, or SRP_ZB_TARGET_ROUTERS) the outcome
 * follows as a ZB_RESULT event carrying the token (class ZDO and the ZDO status, or class stack when no answer came).
 * The state of the window itself comes as a ZB_PERMIT event (below), when the stack reports it open or closed. */
#define SRP_ZB_PERMIT_OPEN      0xFFu
typedef struct {
    uint8_t seconds;
    uint16_t target;
    uint16_t token;
} srp_zb_permit_t;
#define SRP_ZB_PERMIT_LEN 5u
/* ZB_PERMIT event, 1 byte: u8 seconds the window stays open (0 closed, 0xFF until closed). Sent when the stack
 * reports the window of this C5's own network changed. */
#define SRP_ZB_PERMIT_EV_LEN 1u

/* ZB_LEAVE request, 5 bytes: u16 target, u8 flags, u16 token (not 0). Only the target SRP_ZB_TARGET_SELF with flags 0
 * is answered today: this C5 leaves its network and forgets it. Every other target (another device, the coordinator 0,
 * a broadcast) and the rejoin and remove-children flags are reserved for a later release and answer SRP_ERR_DENIED.
 * Reply: empty. The end of the leave follows as a ZB_RESULT event with the token and a ZB_STATE event (idle). It works
 * from the error state too (as NET with SRP_ZB_NET_F_FACTORY_NEW: when the stack cannot reset in place, the C5
 * restarts). On no network and not in the error state it answers SRP_ERR_NO_NETWORK. */
#define SRP_ZB_LEAVE_F_REJOIN        0x01u  /* reserved */
#define SRP_ZB_LEAVE_F_REMOVE_CHILDREN 0x02u /* reserved */
typedef struct {
    uint16_t target;
    uint8_t flags;
    uint16_t token;
} srp_zb_leave_t;
#define SRP_ZB_LEAVE_LEN 5u

/* ZB_MGMT_LQI request, 5 bytes: u16 target short, u8 start index, u16 token (not 0). One Mgmt_Lqi_req per call; page
 * through the remote table by the start index. Reply: empty. Event (type SRP_T_ZB_MGMT_LQI), 9 bytes then count
 * records of rec_len bytes: u16 token, u8 status (a ZDO status: 0 success, 0x85 timeout, 0x84 not supported ...), u16
 * target, u8 total (entries in the remote table), u8 start index, u8 count (at most SRP_ZB_LQI_MAX; 0 unless the
 * status is 0), u8 rec_len (SRP_ZB_LQI_REC_LEN today; a later image may send longer records, with new fields at the
 * end: a reader steps by rec_len and reads the fields it knows). Record: u16 short, IEEE[8], then the Zigbee values as
 * they came: u8 device type (0 coordinator, 1 router, 2 end device, 3 unknown), u8 receiver on when idle (0 off, 1 on,
 * 2 unknown), u8 relationship (0 parent, 1 child, 2 sibling, 3 none, 4 previous child), u8 permit joining (0 no, 1
 * yes, 2 unknown), u8 depth (0 for the coordinator), u8 LQI. */
typedef struct {
    uint16_t target;
    uint8_t start;
    uint16_t token;
} srp_zb_lqi_req_t;
#define SRP_ZB_LQI_REQ_LEN 5u
#define SRP_ZB_LQI_EV_HDR_LEN 9u
#define SRP_ZB_LQI_REC_LEN 16u
#define SRP_ZB_LQI_MAX 16u
typedef struct {
    uint16_t short_addr;
    uint8_t ieee[SRP_ZB_ADDR_LEN];
    uint8_t dev_type;           /* raw: 0-3 */
    uint8_t rx_on;              /* raw: 0-2 */
    uint8_t relationship;       /* raw: 0-4 */
    uint8_t permit;             /* raw: 0-2 */
    uint8_t depth;
    uint8_t lqi;
} srp_zb_lqi_rec_t;
typedef struct {
    uint16_t token;
    uint8_t status;
    uint16_t target;
    uint8_t total;
    uint8_t start;
    uint8_t count;
    uint8_t rec_len;            /* at least SRP_ZB_LQI_REC_LEN */
    const uint8_t *rec;         /* points into the payload it was read from */
} srp_zb_lqi_ev_t;

/* ZB_DEVICES: the request is a page (srp_zb_page_t); the reply is u16 total, u8 n, u8 rec_len (SRP_ZB_DEV_LEN today; a
 * later image may send longer records with new fields at the end: a reader steps by rec_len), then n records: u16
 * short, IEEE[8], u8 node type (0 coordinator, 1 router, 2 end device, 3 unknown), u8 flags (SRP_ZB_DEV_F_*), u8 LQI
 * (meaningful only without SRP_ZB_DEV_F_NOT_NBR), u16 parent short (this C5's own short for its children, 0xFFFF when
 * not known), u16 last seen. The list is the C5's neighbour table, then the devices whose announcement it heard.
 * Last seen is seconds, saturating at 0xFFFE, since the newer of exactly two things the C5 keeps: the last link status
 * from a neighbouring router that is not its child (the neighbour table's age times the link status period, so its
 * resolution is that period, 15 s by default), and the device's announcement heard since the mode started. Polls and
 * other frames do not count. 0xFFFF when neither is known (an end device or a child that has not announced). */
#define SRP_ZB_DEV_HDR_LEN 4u
#define SRP_ZB_DEV_LEN 17u
#define SRP_ZB_LAST_SEEN_NA 0xFFFFu
#define SRP_ZB_PARENT_NA    0xFFFFu
#define SRP_ZB_DEV_F_NOT_NBR 0x01u  /* not in this C5's neighbour table (known from its announcement): no LQI */
typedef struct {
    uint16_t short_addr;
    uint8_t ieee[SRP_ZB_ADDR_LEN];
    uint8_t node_type;
    uint8_t flags;              /* SRP_ZB_DEV_F_* */
    uint8_t lqi;
    uint16_t parent;            /* SRP_ZB_PARENT_NA when not known */
    uint16_t last_seen_s;
} srp_zb_dev_t;

/* ZB_DISCOVER request, 8 bytes: u16 short, u8 what, u8 endpoint, u16 cluster, u16 token (not 0). what: 1 active endpoints
 * (endpoint and cluster are ignored, send 0), 2 simple descriptor of the endpoint (1-240; cluster ignored), 3
 * attributes of a cluster (reserved: the image answers SRP_ERR_UNSUPPORTED). Reply: empty. Event (type
 * SRP_T_ZB_DISCOVER): u16 token, u8 what, u8 status (a ZDO status, 0 success), u16 short, then, for status 0, the
 * body. what 1: u8 count (at most SRP_ZB_EP_MAX), endpoints[count]. what 2: u8 endpoint, u16 profile, u16 device id,
 * u8 device version, u8 input cluster count, u8 output cluster count (each at most SRP_ZB_CLUSTER_MAX), u8 flags
 * (SRP_ZB_DISC_F_IN_CUT, SRP_ZB_DISC_F_OUT_CUT: that list was longer and is cut to SRP_ZB_CLUSTER_MAX), the input
 * clusters, then the output clusters, u16 each. */
#define SRP_ZB_DISC_ENDPOINTS   1u
#define SRP_ZB_DISC_SIMPLE      2u
#define SRP_ZB_DISC_ATTRIBUTES  3u
typedef struct {
    uint16_t short_addr;
    uint8_t what;
    uint8_t endpoint;
    uint16_t cluster;
    uint16_t token;
} srp_zb_discover_t;
#define SRP_ZB_DISCOVER_LEN 8u
#define SRP_ZB_DISC_EV_HDR_LEN 6u
#define SRP_ZB_EP_MAX 32u
#define SRP_ZB_CLUSTER_MAX 32u
#define SRP_ZB_DISC_SIMPLE_LEN 9u       /* the simple descriptor's fixed part, before the clusters */
#define SRP_ZB_DISC_F_IN_CUT  0x01u
#define SRP_ZB_DISC_F_OUT_CUT 0x02u
typedef struct {
    uint16_t token;
    uint8_t what;
    uint8_t status;
    uint16_t short_addr;
    uint8_t ep_count;                           /* what 1 */
    uint8_t eps[SRP_ZB_EP_MAX];
    uint8_t endpoint;                           /* what 2 */
    uint16_t profile;
    uint16_t device_id;
    uint8_t device_version;
    uint8_t n_in, n_out;
    uint8_t cut;                                /* SRP_ZB_DISC_F_* */
    uint16_t clusters[2 * SRP_ZB_CLUSTER_MAX];  /* inputs first */
} srp_zb_disc_ev_t;

/* ZB_ZCL_READ request, 10 + 2 n bytes: u16 short, u8 endpoint, u16 cluster, u8 n (1 to SRP_ZB_READ_MAX), n u16
 * attribute ids, u16 manufacturer code (0 none), u16 token (not 0). Reply: empty. Event (type SRP_T_ZB_ZCL_READ) when
 * the read response comes from that device (matched on its short address, its endpoint and the ZCL transaction
 * number): u16 token, u16 short, u8 endpoint, u16 cluster, u8 count, then count records: u16 attribute id, u8 status
 * (ZCL status, 0 success), u8 type (ZCL data type), u8 flags (SRP_ZB_ATTR_F_*), u8 length, value[length]. The type,
 * flags, length and value are 0 unless the status is 0. The value is in the ZCL wire form, little-endian, a string
 * with its own length prefix first (a long string's u16 too); a value longer than SRP_ZB_VALUE_MAX is cut to that
 * many bytes and flagged SRP_ZB_ATTR_F_CUT. A type this protocol does not size (data40-64 0x0C-0x0F, array 0x48,
 * structure 0x4C, set 0x50, bag 0x51, and any type not in the ZCL list) has length 0 and SRP_ZB_ATTR_F_LEFT_OUT.
 * When the device answers with a ZCL default response instead, or no response comes, a ZB_RESULT event with the token
 * says why instead (class ZCL and the default response's status; class APS; class stack, SRP_ZB_STK_NO_ANSWER). */
#define SRP_ZB_READ_MAX 16u
#define SRP_ZB_VALUE_MAX 64u
#define SRP_ZB_ATTR_F_CUT      0x01u    /* the value is longer than the length given: cut */
#define SRP_ZB_ATTR_F_LEFT_OUT 0x02u    /* the value is left out: its type is not decoded, or it does not fit */
typedef struct {
    uint16_t short_addr;
    uint8_t endpoint;
    uint16_t cluster;
    uint8_t n;
    uint16_t attr[SRP_ZB_READ_MAX];
    uint16_t manuf;
    uint16_t token;
} srp_zb_read_t;
#define SRP_ZB_READ_FIXED_LEN 10u
#define SRP_ZB_READ_EV_HDR_LEN 8u
#define SRP_ZB_READ_REC_HDR_LEN 6u
typedef struct {
    uint16_t token;
    uint16_t short_addr;
    uint8_t endpoint;
    uint16_t cluster;
    uint8_t count;
    const uint8_t *rec;         /* points into the payload it was read from */
    size_t rec_len;
} srp_zb_read_ev_t;
typedef struct {
    uint16_t id;
    uint8_t status;
    uint8_t type;
    uint8_t flags;              /* SRP_ZB_ATTR_F_* */
    uint8_t len;
    const uint8_t *value;
} srp_zb_attr_t;

/* put writes the full 15 bytes; get takes 7 (ext_pan all zero) or 15 or more. */
size_t srp_zb_net_put(uint8_t *out, size_t cap, const srp_zb_net_t *n);
bool srp_zb_net_get(const uint8_t *in, size_t len, srp_zb_net_t *n);
size_t srp_zb_state_put(uint8_t *out, size_t cap, const srp_zb_state_t *s);
bool srp_zb_state_get(const uint8_t *in, size_t len, srp_zb_state_t *s);
size_t srp_zb_page_put(uint8_t *out, size_t cap, const srp_zb_page_t *p);
bool srp_zb_page_get(const uint8_t *in, size_t len, srp_zb_page_t *p);

/* A list reply: the total, then n records (n at most SRP_ZB_LIST_MAX and at most what cap holds). */
size_t srp_zb_nbr_list_put(uint8_t *out, size_t cap, uint16_t total, const srp_zb_nbr_t *rec, uint8_t n);
/* Reads up to max records into rec; *n is how many the reply holds. False for a short or malformed reply
 * or one with more records than max. */
bool srp_zb_nbr_list_get(const uint8_t *in, size_t len, uint16_t *total, srp_zb_nbr_t *rec, uint8_t max, uint8_t *n);
size_t srp_zb_route_list_put(uint8_t *out, size_t cap, uint16_t total, const srp_zb_route_t *rec, uint8_t n);
bool srp_zb_route_list_get(const uint8_t *in, size_t len, uint16_t *total, srp_zb_route_t *rec, uint8_t max, uint8_t *n);

size_t srp_zb_link_req_put(uint8_t *out, size_t cap, const srp_zb_link_req_t *r);
bool srp_zb_link_req_get(const uint8_t *in, size_t len, srp_zb_link_req_t *r);
size_t srp_zb_link_ev_put(uint8_t *out, size_t cap, const srp_zb_link_ev_t *e);
bool srp_zb_link_ev_get(const uint8_t *in, size_t len, srp_zb_link_ev_t *e);

size_t srp_zb_scan_req_put(uint8_t *out, size_t cap, const srp_zb_scan_req_t *r);
bool srp_zb_scan_req_get(const uint8_t *in, size_t len, srp_zb_scan_req_t *r);
/* The event: header, then the records already in rec (count of them, SRP_ZB_ENERGY_LEN or SRP_ZB_BEACON_LEN bytes each). */
size_t srp_zb_scan_ev_put(uint8_t *out, size_t cap, uint8_t kind, uint8_t status, uint8_t count, const uint8_t *rec);
bool srp_zb_scan_ev_get(const uint8_t *in, size_t len, srp_zb_scan_ev_t *e);
/* Appends the tail to an event of len bytes already in out (srp_zb_scan_ev_put). Returns the new length, 0 if len is
 * 0 or the tail does not fit. */
size_t srp_zb_scan_ev_tail_put(uint8_t *out, size_t cap, size_t len, uint16_t token, uint32_t channel_mask, uint16_t gen);
/* Matches an event to a request: MINE when the tail's token and mask are the request's, OTHER when they are not,
 * UNKNOWN for the old layout. A request sent without a token matches on token 0. The old layout is accepted as
 * UNKNOWN for one release after the tail's, for C5 images built before it. */
srp_zb_scan_match_t srp_zb_scan_ev_match(const srp_zb_scan_ev_t *e, uint16_t token, uint32_t channel_mask);
/* One record of an event's list, put into out (SRP_ZB_ENERGY_LEN or SRP_ZB_BEACON_LEN bytes). */
size_t srp_zb_energy_put(uint8_t *out, size_t cap, uint8_t channel, int8_t dbm);
size_t srp_zb_beacon_put(uint8_t *out, size_t cap, const srp_zb_beacon_t *b);
bool srp_zb_scan_energy(const srp_zb_scan_ev_t *e, unsigned i, uint8_t *channel, int8_t *dbm);
bool srp_zb_scan_beacon(const srp_zb_scan_ev_t *e, unsigned i, srp_zb_beacon_t *b);

size_t srp_zb_stats_put(uint8_t *out, size_t cap, const srp_zb_stats_t *s);
bool srp_zb_stats_get(const uint8_t *in, size_t len, srp_zb_stats_t *s);

size_t srp_zb_result_put(uint8_t *out, size_t cap, const srp_zb_result_t *r);
bool srp_zb_result_get(const uint8_t *in, size_t len, srp_zb_result_t *r);

size_t srp_zb_permit_put(uint8_t *out, size_t cap, const srp_zb_permit_t *p);
bool srp_zb_permit_get(const uint8_t *in, size_t len, srp_zb_permit_t *p);
size_t srp_zb_permit_ev_put(uint8_t *out, size_t cap, uint8_t seconds);
bool srp_zb_permit_ev_get(const uint8_t *in, size_t len, uint8_t *seconds);
size_t srp_zb_leave_put(uint8_t *out, size_t cap, const srp_zb_leave_t *l);
bool srp_zb_leave_get(const uint8_t *in, size_t len, srp_zb_leave_t *l);

size_t srp_zb_lqi_req_put(uint8_t *out, size_t cap, const srp_zb_lqi_req_t *r);
bool srp_zb_lqi_req_get(const uint8_t *in, size_t len, srp_zb_lqi_req_t *r);
/* The event: rec holds count records (count at most SRP_ZB_LQI_MAX; 0 when status is not 0); put writes rec_len
 * SRP_ZB_LQI_REC_LEN. get takes any rec_len of at least SRP_ZB_LQI_REC_LEN. */
size_t srp_zb_lqi_ev_put(uint8_t *out, size_t cap, uint16_t token, uint8_t status, uint16_t target, uint8_t total,
                         uint8_t start, const srp_zb_lqi_rec_t *rec, uint8_t count);
bool srp_zb_lqi_ev_get(const uint8_t *in, size_t len, srp_zb_lqi_ev_t *e);
bool srp_zb_lqi_rec(const srp_zb_lqi_ev_t *e, unsigned i, srp_zb_lqi_rec_t *r);

/* As the NBR list, with the u8 rec_len after n: put writes SRP_ZB_DEV_LEN, get takes any rec_len of at least that. */
size_t srp_zb_dev_list_put(uint8_t *out, size_t cap, uint16_t total, const srp_zb_dev_t *rec, uint8_t n);
bool srp_zb_dev_list_get(const uint8_t *in, size_t len, uint16_t *total, srp_zb_dev_t *rec, uint8_t max, uint8_t *n);

size_t srp_zb_discover_put(uint8_t *out, size_t cap, const srp_zb_discover_t *d);
bool srp_zb_discover_get(const uint8_t *in, size_t len, srp_zb_discover_t *d);
size_t srp_zb_disc_ev_put(uint8_t *out, size_t cap, const srp_zb_disc_ev_t *e);
bool srp_zb_disc_ev_get(const uint8_t *in, size_t len, srp_zb_disc_ev_t *e);

size_t srp_zb_read_put(uint8_t *out, size_t cap, const srp_zb_read_t *r);
bool srp_zb_read_get(const uint8_t *in, size_t len, srp_zb_read_t *r);
/* Builds the read event: begin writes the header (count 0), add appends one attribute and returns false when it does
 * not fit or count would pass SRP_ZB_READ_MAX; *len is the payload length so far. add reads at most SRP_ZB_VALUE_MAX
 * bytes of value, whatever value_len says: a longer value_len is cut and flagged SRP_ZB_ATTR_F_CUT. flags adds
 * SRP_ZB_ATTR_F_LEFT_OUT (then value_len must be 0). A record whose status is not 0 carries type, flags and value 0. */
bool srp_zb_read_ev_begin(uint8_t *out, size_t cap, size_t *len, uint16_t token, uint16_t short_addr, uint8_t endpoint,
                          uint16_t cluster);
bool srp_zb_read_ev_add(uint8_t *out, size_t cap, size_t *len, uint16_t id, uint8_t status, uint8_t type, uint8_t flags,
                        const uint8_t *value, size_t value_len);
bool srp_zb_read_ev_get(const uint8_t *in, size_t len, srp_zb_read_ev_t *e);
/* Walks the records: set *pos to 0 first; false at the end. */
bool srp_zb_read_ev_next(const srp_zb_read_ev_t *e, size_t *pos, srp_zb_attr_t *a);
/* The size in bytes a ZCL value of this data type says it has in wire form: the type's fixed size, or for a string its
 * length prefix plus the length it declares (a long string's u16 too; the invalid length 0xFF or 0xFFFF is the prefix
 * alone). Reads at most the prefix (2 bytes), and only within avail, and does not check the declared length against
 * avail: a caller copies at most what it can trust (srp_zb_read_ev_add stops at SRP_ZB_VALUE_MAX). 0 for a type it
 * does not size (see ZB_ZCL_READ) or when avail is shorter than the prefix. */
size_t srp_zb_zcl_value_len(uint8_t type, const uint8_t *value, size_t avail);

/* True for a channel mask that names only channels 11-26 and at least one of them. */
bool srp_zb_mask_ok(uint32_t mask);

#ifdef __cplusplus
}
#endif
