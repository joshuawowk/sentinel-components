/*
 * Sentinel radio protocol: the Zigbee mode (SRP_MODE_ZIGBEE), message types 0x90-0x9F.
 *
 * The C5 runs Espressif's Zigbee stack (esp-zigbee-lib) in its own image, firmware/c5_zigbee. The
 * Tab5 reads the stack's own view of the network: its state, the neighbour and route tables, live
 * link quality, and beacon and energy scans. The requests, replies and events are listed in
 * srp_msg.h; this file holds the layouts and codecs of the ones the C5 image answers today
 * (NET, STATE, NBR, ROUTE, LINK, SCAN, STATS, RESULT). Payloads are little-endian and grow only at
 * the end. Plain C, no ESP-IDF.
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
    SRP_T_ZB_PERMIT   = 0x92,   /* documented in srp_msg.h; no codec yet */
    SRP_T_ZB_LEAVE    = 0x93,   /* documented in srp_msg.h; no codec yet */
    SRP_T_ZB_NBR      = 0x94,
    SRP_T_ZB_ROUTE    = 0x95,
    SRP_T_ZB_MGMT_LQI = 0x96,   /* documented in srp_msg.h; no codec yet */
    SRP_T_ZB_LINK     = 0x97,
    SRP_T_ZB_DEVICES  = 0x98,   /* documented in srp_msg.h; no codec yet */
    SRP_T_ZB_DISCOVER = 0x99,   /* documented in srp_msg.h; no codec yet */
    SRP_T_ZB_ZCL_READ = 0x9A,   /* documented in srp_msg.h; no codec yet */
    SRP_T_ZB_ZCL_WRITE = 0x9B,  /* documented in srp_msg.h; no codec yet */
    SRP_T_ZB_SCAN     = 0x9C,
    SRP_T_ZB_OTA      = 0x9D,   /* documented in srp_msg.h; no codec yet */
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
/* ZB_NET: flags */
#define SRP_ZB_NET_F_FACTORY_NEW 0x01u  /* erase the stored network first */
#define SRP_ZB_NET_F_KEEP        0x02u  /* use the stored network when there is one */

typedef struct {
    uint8_t op;                 /* SRP_ZB_NET_* */
    uint32_t channel_mask;      /* 0: all, 11 to 26 */
    uint8_t flags;
    int8_t tx_dbm;              /* capped for the region, as in the 802.15.4 mode */
} srp_zb_net_t;
#define SRP_ZB_NET_LEN 7u

/* ZB_STATE: state */
#define SRP_ZB_ST_IDLE      0u  /* the stack runs, on no network */
#define SRP_ZB_ST_SEARCHING 1u
#define SRP_ZB_ST_JOINED    2u
#define SRP_ZB_ST_FORMING   3u
#define SRP_ZB_ST_FORMED    4u
#define SRP_ZB_ST_DETACHED  5u  /* lost its network, trying to get back */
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
typedef struct {
    uint8_t kind;
    uint32_t channel_mask;      /* bit n = channel n, 11-26 */
    uint16_t dwell_ms;          /* per channel, 0 for the default (SRP_ZB_DWELL_DEFAULT_MS), up to SRP_ZB_DWELL_MAX_MS */
} srp_zb_scan_req_t;
#define SRP_ZB_SCAN_REQ_LEN 7u
#define SRP_ZB_DWELL_DEFAULT_MS 250u
#define SRP_ZB_DWELL_MAX_MS     1000u
/* The stack's scan duration n for a dwell: the smallest n (0-14) with (2^n + 1) * 15.36 ms >= dwell. */
uint8_t srp_zb_scan_exp(uint16_t dwell_ms);

/* ZB_SCAN event, when the scan is done: u8 kind, u8 status, u8 count, then count records. */
#define SRP_ZB_SCAN_DONE        0u
#define SRP_ZB_SCAN_FAILED      1u  /* the radio was busy or the stack refused: no records */
#define SRP_ZB_SCAN_TRUNCATED   2u  /* done, but more beacons were heard than the event holds */
#define SRP_ZB_SCAN_EV_HDR_LEN  3u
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
} srp_zb_scan_ev_t;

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

/* ZB_RESULT event: u16 token, u8 status class, u8 status, then optional text (no NUL). */
#define SRP_ZB_RES_OK    0u
#define SRP_ZB_RES_ZDO   1u
#define SRP_ZB_RES_APS   2u
#define SRP_ZB_RES_ZCL   3u
#define SRP_ZB_RES_STACK 4u
typedef struct {
    uint16_t token;
    uint8_t cls;                /* SRP_ZB_RES_* */
    uint8_t status;
    const char *text;           /* points into the payload; text_len bytes, not NUL-terminated */
    uint8_t text_len;
} srp_zb_result_t;
#define SRP_ZB_RESULT_HDR_LEN 4u
#define SRP_ZB_RESULT_TEXT_MAX 64u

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
/* One record of an event's list, put into out (SRP_ZB_ENERGY_LEN or SRP_ZB_BEACON_LEN bytes). */
size_t srp_zb_energy_put(uint8_t *out, size_t cap, uint8_t channel, int8_t dbm);
size_t srp_zb_beacon_put(uint8_t *out, size_t cap, const srp_zb_beacon_t *b);
bool srp_zb_scan_energy(const srp_zb_scan_ev_t *e, unsigned i, uint8_t *channel, int8_t *dbm);
bool srp_zb_scan_beacon(const srp_zb_scan_ev_t *e, unsigned i, srp_zb_beacon_t *b);

size_t srp_zb_stats_put(uint8_t *out, size_t cap, const srp_zb_stats_t *s);
bool srp_zb_stats_get(const uint8_t *in, size_t len, srp_zb_stats_t *s);

size_t srp_zb_result_put(uint8_t *out, size_t cap, const srp_zb_result_t *r);
bool srp_zb_result_get(const uint8_t *in, size_t len, srp_zb_result_t *r);

/* True for a channel mask that names only channels 11-26 and at least one of them. */
bool srp_zb_mask_ok(uint32_t mask);

#ifdef __cplusplus
}
#endif
