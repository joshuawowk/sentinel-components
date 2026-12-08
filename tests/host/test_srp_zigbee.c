/* Sentinel radio protocol, Zigbee mode: payload codecs with byte vectors, the scan dwell rule, the
 * capability bit, and the Tab5's typed calls (sapp_radio/radio_zigbee.c) against a fake radio_call(). */
#include <stdlib.h>
#include <string.h>
#include "sapp_radio_zigbee.h"
#include "srp_zigbee.h"
#include "t.h"

static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = 0;
    while (s[0] && s[1]) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            char c = s[k];
            v = v * 16 + (unsigned)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
        }
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static int is(const uint8_t *b, size_t len, const char *hex)
{
    uint8_t x[256];
    size_t n = unhex(hex, x);
    return n == len && memcmp(b, x, n) == 0;
}

static void test_ids(void)
{
    CHECK(SRP_MODE_ZIGBEE == 7 && strcmp(srp_mode_str(SRP_MODE_ZIGBEE), "zigbee") == 0);
    CHECK(SRP_CAP_ZIGBEE == (1u << 12));
    /* no other capability bit is the Zigbee one */
    CHECK((SRP_CAP_ZIGBEE & (SRP_CAP_802154 | SRP_CAP_OT_RCP | SRP_CAP_WIFI | SRP_CAP_BLE | SRP_CAP_ESPNOW | SRP_CAP_PPP |
                             SRP_CAP_FPV | SRP_CAP_BLE_MESH | SRP_CAP_CC1101 | SRP_CAP_NRF24 | SRP_CAP_SX1262 |
                             SRP_CAP_LR2021)) == 0);
    CHECK(SRP_T_ZB_NET == 0x90 && SRP_T_ZB_STATE == 0x91 && SRP_T_ZB_NBR == 0x94 && SRP_T_ZB_ROUTE == 0x95 &&
          SRP_T_ZB_LINK == 0x97 && SRP_T_ZB_SCAN == 0x9C && SRP_T_ZB_STATS == 0x9E && SRP_T_ZB_RESULT == 0x9F);
}

static void test_sizes(void)
{
    CHECK(SRP_ZB_NET_LEN == 15 && SRP_ZB_NET_MIN_LEN == 7 && SRP_ZB_STATE_LEN == 26 && SRP_ZB_NBR_LEN == 18 && SRP_ZB_ROUTE_LEN == 6);
    CHECK(SRP_ZB_LINK_EV_LEN == 9 && SRP_ZB_SCAN_REQ_LEN == 7 && SRP_ZB_STATS_LEN == 28 && SRP_ZB_BEACON_LEN == 16);
    /* the biggest replies and events fit in one frame */
    CHECK(SRP_ZB_LIST_HDR_LEN + SRP_ZB_LIST_MAX * SRP_ZB_NBR_LEN <= SRP_MAX_PAYLOAD);
    CHECK(SRP_ZB_SCAN_EV_HDR_LEN + SRP_ZB_BEACON_MAX * SRP_ZB_BEACON_LEN <= SRP_MAX_PAYLOAD);
}

static void test_net(void)
{
    uint8_t b[16];
    srp_zb_net_t n = {.op = SRP_ZB_NET_JOIN, .channel_mask = 0x07FFF800u, .flags = 3, .tx_dbm = -4,
                      .ext_pan = {0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11}};
    CHECK(srp_zb_net_put(b, sizeof(b), &n) == 15 && is(b, 15, "0100f8ff0703fc" "8877665544332211"));
    srp_zb_net_t q;
    CHECK(srp_zb_net_get(b, 15, &q) && q.op == 1 && q.channel_mask == 0x07FFF800u && q.flags == 3 && q.tx_dbm == -4 &&
          q.ext_pan[0] == 0x88 && q.ext_pan[7] == 0x11);
    CHECK(srp_zb_net_get(b, 16, &q));                   /* grows only at the end */
    CHECK(srp_zb_net_get(b, 7, &q) && q.ext_pan[0] == 0 && q.ext_pan[7] == 0);     /* without it: any */
    CHECK(!srp_zb_net_get(b, 6, &q) && !srp_zb_net_get(b, 8, &q) && !srp_zb_net_get(b, 14, &q));
    memset(b + 7, 0xFF, 8);
    CHECK(!srp_zb_net_get(b, 15, &q));                  /* all ones is no extended PAN ID */
    b[14] = 0x7F;
    CHECK(srp_zb_net_get(b, 15, &q) && q.ext_pan[7] == 0x7F);
    CHECK(srp_zb_net_put(b, 14, &n) == 0);
    b[0] = 3;
    CHECK(!srp_zb_net_get(b, 7, &q));           /* op out of range */
    b[0] = 0;
    b[5] = 4;
    CHECK(!srp_zb_net_get(b, 7, &q));           /* reserved flag */
    b[5] = 0;
    srp_put32(b + 1, 0x00000800u);              /* channel 11 only */
    CHECK(srp_zb_net_get(b, 7, &q));
    srp_put32(b + 1, 0x00000400u);              /* channel 10 */
    CHECK(!srp_zb_net_get(b, 7, &q));
    srp_put32(b + 1, 0);                        /* 0: all */
    CHECK(srp_zb_net_get(b, 7, &q) && q.channel_mask == 0);
    CHECK(srp_zb_net_put(b, 6, &n) == 0);
}

static void test_state(void)
{
    uint8_t b[40];
    srp_zb_state_t s = {.state = SRP_ZB_ST_JOINED, .role = SRP_ZB_ROLE_ROUTER, .channel = 15, .pan_id = 0x1234,
                        .short_addr = 0xABCD, .update_id = 7, .children = 2, .fresh_routers = 3};
    for (int i = 0; i < 8; i++) {
        s.ext_pan[i] = (uint8_t)(0x10 + i);
        s.ieee[i] = (uint8_t)(0xA0 + i);
    }
    CHECK(srp_zb_state_put(b, sizeof(b), &s) == 26);
    /* the IEEE address and extended PAN ID go out as given: the u64's least significant byte first */
    CHECK(is(b, 26, "0201" "0f" "3412" "cdab" "1011121314151617" "a0a1a2a3a4a5a6a7" "07" "02" "03"));
    srp_zb_state_t q;
    CHECK(srp_zb_state_get(b, 26, &q) && q.state == 2 && q.role == 1 && q.channel == 15 && q.pan_id == 0x1234 &&
          q.short_addr == 0xABCD && memcmp(q.ext_pan, s.ext_pan, 8) == 0 && memcmp(q.ieee, s.ieee, 8) == 0 &&
          q.update_id == 7 && q.children == 2 && q.fresh_routers == 3);
    CHECK(srp_zb_state_get(b, 30, &q));         /* longer: read the same */
    CHECK(!srp_zb_state_get(b, 25, &q));
    b[0] = 7;
    CHECK(!srp_zb_state_get(b, 26, &q));
    b[0] = 0;
    b[1] = 4;
    CHECK(!srp_zb_state_get(b, 26, &q));
    CHECK(srp_zb_state_put(b, 25, &s) == 0);
}

static void test_lists(void)
{
    uint8_t b[SRP_ZB_LIST_HDR_LEN + 2 * SRP_ZB_NBR_LEN + 8];
    srp_zb_nbr_t r[2];
    memset(r, 0, sizeof(r));
    r[0] = (srp_zb_nbr_t){.short_addr = 0x0000, .relationship = SRP_ZB_REL_PARENT, .flags = 3, .lqi = 200, .rssi = -61,
                          .outgoing_cost = 1, .age = 4, .child_timeout_s = 0};
    for (int i = 0; i < 8; i++) {
        r[0].ieee[i] = (uint8_t)(i + 1);
    }
    r[1] = (srp_zb_nbr_t){.short_addr = 0x5A01, .relationship = SRP_ZB_REL_CHILD, .flags = 1, .lqi = 17, .rssi = -90,
                          .outgoing_cost = 0, .age = 0, .child_timeout_s = 0xFFFF};
    CHECK(srp_zb_nbr_list_put(b, sizeof(b), 9, r, 2) == 3 + 36);
    CHECK(is(b, 3, "090002"));
    CHECK(is(b + 3, 18, "0000" "0102030405060708" "00" "03" "c8" "c3" "01" "04" "0000"));
    CHECK(is(b + 21, 18, "015a" "0000000000000000" "01" "01" "11" "a6" "00" "00" "ffff"));
    srp_zb_nbr_t q[2];
    uint16_t total = 0;
    uint8_t n = 0;
    CHECK(srp_zb_nbr_list_get(b, sizeof(b), &total, q, 2, &n) && total == 9 && n == 2);
    CHECK(q[0].lqi == 200 && q[0].rssi == -61 && q[0].ieee[7] == 8 && q[1].short_addr == 0x5A01 &&
          q[1].child_timeout_s == 0xFFFF && q[1].rssi == -90);
    CHECK(!srp_zb_nbr_list_get(b, sizeof(b), &total, q, 1, &n));    /* more records than room */
    CHECK(!srp_zb_nbr_list_get(b, 3 + 35, &total, q, 2, &n));       /* cut short */
    CHECK(srp_zb_nbr_list_put(b, 3 + 35, 9, r, 2) == 0);
    CHECK(srp_zb_nbr_list_put(b, sizeof(b), 0, NULL, 0) == 3 && is(b, 3, "000000"));   /* an empty table */
    CHECK(srp_zb_nbr_list_get(b, 3, &total, q, 2, &n) && total == 0 && n == 0);
    CHECK(srp_zb_nbr_list_put(b, sizeof(b), 0, r, SRP_ZB_LIST_MAX + 1) == 0);

    srp_zb_route_t rt[2] = {{.dest = 0x1234, .next_hop = 0x0001, .status = SRP_ZB_RT_ACTIVE, .flags = 1},
                            {.dest = 0xFFFF, .next_hop = 0xABCD, .status = SRP_ZB_RT_INACTIVE, .flags = 6}};
    CHECK(srp_zb_route_list_put(b, sizeof(b), 300, rt, 2) == 15);
    CHECK(is(b, 15, "2c0102" "3412" "0100" "00" "01" "ffff" "cdab" "03" "06"));
    srp_zb_route_t rq[2];
    CHECK(srp_zb_route_list_get(b, 15, &total, rq, 2, &n) && total == 300 && n == 2 && rq[1].next_hop == 0xABCD &&
          rq[1].flags == 6);
    CHECK(!srp_zb_route_list_get(b, 14, &total, rq, 2, &n));

    srp_zb_page_t p = {.first = 0x0102, .max = 8}, pq;
    CHECK(srp_zb_page_put(b, sizeof(b), &p) == 3 && is(b, 3, "020108"));
    CHECK(srp_zb_page_get(b, 3, &pq) && pq.first == 0x0102 && pq.max == 8 && !srp_zb_page_get(b, 2, &pq));
}

static void test_link(void)
{
    uint8_t b[16];
    srp_zb_link_req_t r = {.on = 1, .interval_s = 30}, q;
    CHECK(srp_zb_link_req_put(b, sizeof(b), &r) == 3 && is(b, 3, "011e00"));
    CHECK(srp_zb_link_req_get(b, 3, &q) && q.on == 1 && q.interval_s == 30);
    b[1] = 4;
    CHECK(!srp_zb_link_req_get(b, 3, &q));      /* under 5 s */
    b[1] = 61;
    CHECK(!srp_zb_link_req_get(b, 3, &q));      /* over 60 s */
    b[0] = 0;
    CHECK(srp_zb_link_req_get(b, 3, &q) && q.on == 0);  /* off: the interval is ignored */
    b[0] = 2;
    CHECK(!srp_zb_link_req_get(b, 3, &q));
    srp_zb_link_ev_t e = {.short_addr = 0x1A2B, .lqi = 180, .rssi = -70, .fresh = 1, .uptime_ms = 0x01020304u}, eq;
    CHECK(srp_zb_link_ev_put(b, sizeof(b), &e) == 9 && is(b, 9, "2b1a" "b4" "ba" "01" "04030201"));
    CHECK(srp_zb_link_ev_get(b, 9, &eq) && eq.short_addr == 0x1A2B && eq.rssi == -70 && eq.uptime_ms == 0x01020304u);
    b[4] = 2;
    CHECK(!srp_zb_link_ev_get(b, 9, &eq) && !srp_zb_link_ev_get(b, 8, &eq));
}

static void test_scan(void)
{
    uint8_t b[128];
    srp_zb_scan_req_t r = {.kind = SRP_ZB_SCAN_BEACON, .channel_mask = SRP_ZB_CH_ALL, .dwell_ms = 250}, q;
    CHECK(srp_zb_scan_req_put(b, sizeof(b), &r) == 7 && is(b, 7, "0200f8ff07" "fa00"));
    CHECK(srp_zb_scan_req_get(b, 7, &q) && q.kind == 2 && q.channel_mask == SRP_ZB_CH_ALL && q.dwell_ms == 250);
    b[0] = 3;
    CHECK(!srp_zb_scan_req_get(b, 7, &q));
    b[0] = 1;
    srp_put16(b + 5, 1001);
    CHECK(!srp_zb_scan_req_get(b, 7, &q));
    srp_put16(b + 5, 1000);
    CHECK(srp_zb_scan_req_get(b, 7, &q));
    srp_put32(b + 1, 0);
    CHECK(!srp_zb_scan_req_get(b, 7, &q));      /* no channel */
    srp_put32(b + 1, 1u << 27);
    CHECK(!srp_zb_scan_req_get(b, 7, &q));      /* channel 27 */

    /* the stack's scan duration for a dwell: (2^n + 1) * 15.36 ms */
    CHECK(srp_zb_scan_exp(1) == 0 && srp_zb_scan_exp(30) == 0 && srp_zb_scan_exp(31) == 1 && srp_zb_scan_exp(76) == 2 &&
          srp_zb_scan_exp(77) == 3 && srp_zb_scan_exp(250) == 4 && srp_zb_scan_exp(0) == 4 && srp_zb_scan_exp(261) == 4 &&
          srp_zb_scan_exp(262) == 5 && srp_zb_scan_exp(1000) == 7);

    /* a beacon event with two records */
    uint8_t rec[2 * SRP_ZB_BEACON_LEN];
    srp_zb_beacon_t bc = {.channel = 15, .pan_id = 0x1234, .short_addr = 0x5678, .lqi = 90, .rssi = -50, .flags = 5};
    for (int i = 0; i < 8; i++) {
        bc.ext_pan[i] = (uint8_t)(i + 1);
    }
    CHECK(srp_zb_beacon_put(rec, sizeof(rec), &bc) == 16);
    CHECK(is(rec, 16, "0f" "3412" "0102030405060708" "7856" "5a" "ce" "05"));
    bc.channel = 20;
    bc.flags = 0;
    CHECK(srp_zb_beacon_put(rec + 16, 16, &bc) == 16);
    CHECK(srp_zb_scan_ev_put(b, sizeof(b), SRP_ZB_SCAN_BEACON, SRP_ZB_SCAN_DONE, 2, rec) == 3 + 32 && is(b, 3, "020002"));
    srp_zb_scan_ev_t ev;
    srp_zb_beacon_t g;
    CHECK(srp_zb_scan_ev_get(b, 35, &ev) && ev.kind == 2 && ev.count == 2 && ev.status == 0);
    CHECK(srp_zb_scan_beacon(&ev, 1, &g) && g.channel == 20 && g.pan_id == 0x1234 && g.ext_pan[7] == 8 && g.rssi == -50 &&
          g.flags == 0);
    CHECK(srp_zb_scan_beacon(&ev, 0, &g) && g.flags == 5 && g.short_addr == 0x5678);
    CHECK(!srp_zb_scan_beacon(&ev, 2, &g));
    uint8_t ch;
    int8_t dbm;
    CHECK(!srp_zb_scan_energy(&ev, 0, &ch, &dbm));      /* the wrong kind */
    CHECK(!srp_zb_scan_ev_get(b, 34, &ev));             /* cut short */
    CHECK(srp_zb_scan_ev_put(b, 34, SRP_ZB_SCAN_BEACON, 0, 2, rec) == 0);
    CHECK(srp_zb_scan_ev_put(b, sizeof(b), SRP_ZB_SCAN_BEACON, 3, 0, NULL) == 0);       /* unknown status */
    CHECK(srp_zb_scan_ev_put(b, sizeof(b), 0, 0, 0, NULL) == 0);                        /* unknown kind */
    CHECK(srp_zb_scan_ev_put(b, sizeof(b), SRP_ZB_SCAN_BEACON, SRP_ZB_SCAN_FAILED, 0, NULL) == 3 && is(b, 3, "020100"));

    /* an energy event */
    uint8_t en[4];
    CHECK(srp_zb_energy_put(en, 2, 11, -88) == 2 && srp_zb_energy_put(en + 2, 2, 26, -40) == 2 && is(en, 4, "0ba81ad8"));
    CHECK(srp_zb_scan_ev_put(b, sizeof(b), SRP_ZB_SCAN_ENERGY, SRP_ZB_SCAN_DONE, 2, en) == 7 && is(b, 7, "010002" "0ba81ad8"));
    CHECK(srp_zb_scan_ev_get(b, 7, &ev) && srp_zb_scan_energy(&ev, 1, &ch, &dbm) && ch == 26 && dbm == -40);
    CHECK(srp_zb_scan_energy(&ev, 0, &ch, &dbm) && ch == 11 && dbm == -88);
    CHECK(srp_zb_scan_ev_put(b, sizeof(b), SRP_ZB_SCAN_ENERGY, 0, 17, rec) == 0);       /* 16 channels at most */
}

static void test_stats_result(void)
{
    uint8_t b[64];
    srp_zb_stats_t s = {.tx = SRP_ZB_COUNTER_NA, .rx = SRP_ZB_COUNTER_NA, .retries = SRP_ZB_COUNTER_NA,
                        .no_ack = SRP_ZB_COUNTER_NA, .route_discoveries = SRP_ZB_COUNTER_NA, .heap_free = 0x10203,
                        .heap_min = 0x4050}, q;
    CHECK(srp_zb_stats_put(b, sizeof(b), &s) == 28);
    CHECK(is(b, 28, "ffffffff" "ffffffff" "ffffffff" "ffffffff" "ffffffff" "03020100" "50400000"));
    CHECK(srp_zb_stats_get(b, 28, &q) && q.heap_free == 0x10203 && q.heap_min == 0x4050 && q.tx == SRP_ZB_COUNTER_NA);
    CHECK(!srp_zb_stats_get(b, 27, &q));

    srp_zb_result_t r = {.token = 0x0102, .cls = SRP_ZB_RES_ZDO, .status = 0x84, .text = "no entry", .text_len = 8}, rq;
    CHECK(srp_zb_result_put(b, sizeof(b), &r) == 12 && is(b, 12, "0201" "01" "84" "6e6f20656e747279"));
    CHECK(srp_zb_result_get(b, 12, &rq) && rq.token == 0x0102 && rq.status == 0x84 && rq.text_len == 8 &&
          memcmp(rq.text, "no entry", 8) == 0);
    r.text = NULL;
    r.text_len = 0;
    CHECK(srp_zb_result_put(b, sizeof(b), &r) == 4 && srp_zb_result_get(b, 4, &rq) && rq.text_len == 0);
    CHECK(!srp_zb_result_get(b, 3, &rq));
    b[2] = SRP_ZB_RES_BDB;
    CHECK(srp_zb_result_get(b, 4, &rq) && rq.cls == SRP_ZB_RES_BDB);
    b[2] = 6;
    CHECK(!srp_zb_result_get(b, 4, &rq));
    r.cls = 6;
    CHECK(srp_zb_result_put(b, sizeof(b), &r) == 0);
    /* the stack codes of this protocol: never a raw BDB status, which has its own class */
    CHECK(SRP_ZB_STK_NO_ANSWER == 1 && SRP_ZB_STK_LEFT == 2 && SRP_ZB_STK_UNDONE == 3 && SRP_ZB_STK_REJOIN == 4);
}

/* --- the Tab5's typed calls, against a fake radio_call() --- */
static struct {
    int calls, rc;
    uint8_t type;
    uint8_t req[64];
    size_t req_len;
    uint8_t rsp[512];
    size_t rsp_len;
} fake;

/* radio_refused_here(): the real one is in radio.c; this counts the calls. */
static int g_refused;
int radio_refused_here(void)
{
    g_refused++;
    return SRP_ERR_BAD_PAYLOAD;
}

int radio_call(uint8_t type, const void *req, size_t req_len, void *rsp, size_t rsp_cap, size_t *rsp_len,
               uint32_t timeout_ms)
{
    (void)timeout_ms;
    fake.calls++;
    fake.type = type;
    fake.req_len = req_len;
    if (req_len) {
        memcpy(fake.req, req, req_len);
    }
    if (fake.rc != SRP_OK) {
        return fake.rc;
    }
    size_t n = fake.rsp_len < rsp_cap ? fake.rsp_len : rsp_cap;
    if (rsp && n) {
        memcpy(rsp, fake.rsp, n);
    }
    *rsp_len = n;
    return SRP_OK;
}

static int g_scans, g_states, g_links, g_results;
static srp_zb_beacon_t g_beacon;
static void on_scan(void *ctx, const srp_zb_scan_ev_t *ev)
{
    (void)ctx;
    g_scans++;
    srp_zb_scan_beacon(ev, 0, &g_beacon);
}
static void on_state(void *ctx, const srp_zb_state_t *st)
{
    (void)ctx;
    g_states += st->state;
}
static void on_link(void *ctx, const srp_zb_link_ev_t *ev)
{
    (void)ctx;
    g_links += ev->lqi;
}
static void on_result(void *ctx, const srp_zb_result_t *r)
{
    (void)ctx;
    g_results += r->status;
}

static void test_calls(void)
{
    memset(&fake, 0, sizeof(fake));
    CHECK(radio_zb_scan(SRP_ZB_SCAN_BEACON, SRP_ZB_CH_ALL, 0) == SRP_OK && fake.type == 0x9C && fake.req_len == 7 &&
          is(fake.req, 7, "0200f8ff070000"));
    CHECK(radio_zb_scan(3, SRP_ZB_CH_ALL, 0) == SRP_ERR_BAD_PAYLOAD && fake.calls == 1);    /* nothing sent */
    CHECK(radio_zb_scan(SRP_ZB_SCAN_ENERGY, 0, 0) == SRP_ERR_BAD_PAYLOAD && fake.calls == 1);
    CHECK(radio_zb_link(true, 2) == SRP_ERR_BAD_PAYLOAD && fake.calls == 1);
    CHECK(radio_zb_link(true, 10) == SRP_OK && fake.type == 0x97 && is(fake.req, 3, "010a00"));
    CHECK(radio_zb_net(SRP_ZB_NET_STOP, 0, 0, 0, NULL) == SRP_OK && fake.type == 0x90 && fake.req_len == 15 &&
          is(fake.req, 15, "00000000000000" "0000000000000000"));
    const uint8_t epid[8] = {1, 2, 3, 4, 5, 6, 7, 8}, ones[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(radio_zb_net(SRP_ZB_NET_JOIN, 1u << 25, 0, 0, epid) == SRP_OK && is(fake.req, 15, "01000000020000" "0102030405060708"));
    int calls = fake.calls;
    CHECK(radio_zb_net(9, 0, 0, 0, NULL) == SRP_ERR_BAD_PAYLOAD && radio_zb_net(SRP_ZB_NET_JOIN, 0, 0, 0, ones) == SRP_ERR_BAD_PAYLOAD &&
          fake.calls == calls);

    srp_zb_state_t s = {.state = SRP_ZB_ST_FORMED, .role = SRP_ZB_ROLE_COORDINATOR, .channel = 20};
    fake.rsp_len = srp_zb_state_put(fake.rsp, sizeof(fake.rsp), &s);
    srp_zb_state_t q;
    CHECK(radio_zb_state(&q) == SRP_OK && q.state == SRP_ZB_ST_FORMED && q.channel == 20 && fake.type == 0x91);
    fake.rsp_len = 10;
    CHECK(radio_zb_state(&q) == SRP_E_REPLY);
    fake.rc = SRP_ERR_MODE;
    CHECK(radio_zb_state(&q) == SRP_ERR_MODE && radio_zb_stats(NULL) == SRP_ERR_BAD_PAYLOAD);
    fake.rc = SRP_OK;

    srp_zb_nbr_t nb[3] = {{.short_addr = 1}, {.short_addr = 2}};
    fake.rsp_len = srp_zb_nbr_list_put(fake.rsp, sizeof(fake.rsp), 40, nb, 2);
    srp_zb_nbr_t out[4];
    uint16_t total = 0;
    uint8_t n = 0;
    CHECK(radio_zb_nbr(8, out, 4, &total, &n) == SRP_OK && total == 40 && n == 2 && out[1].short_addr == 2 &&
          fake.type == 0x94 && is(fake.req, 3, "080004"));
    CHECK(radio_zb_nbr(0, out, 1, &total, &n) == SRP_E_REPLY);                  /* the C5 sent more than asked */
    CHECK(radio_zb_nbr(0, out, SRP_ZB_LIST_MAX + 1, &total, &n) == SRP_ERR_BAD_PAYLOAD);
    srp_zb_route_t rt[1] = {{.dest = 7}};
    fake.rsp_len = srp_zb_route_list_put(fake.rsp, sizeof(fake.rsp), 1, rt, 1);
    srp_zb_route_t rout[2];
    CHECK(radio_zb_route(0, rout, 2, &total, &n) == SRP_OK && n == 1 && rout[0].dest == 7 && fake.type == 0x95);

    srp_zb_stats_t st = {.heap_free = 99000};
    fake.rsp_len = srp_zb_stats_put(fake.rsp, sizeof(fake.rsp), &st);
    srp_zb_stats_t sq;
    CHECK(radio_zb_stats(&sq) == SRP_OK && sq.heap_free == 99000 && fake.type == 0x9E);
}

static void test_events(void)
{
    uint8_t pl[64];
    srp_frame_t f = {.flags = SRP_F_EVENT, .payload = pl};
    uint8_t rec[SRP_ZB_BEACON_LEN];
    srp_zb_beacon_t bc = {.channel = 25, .pan_id = 0xBEEF};
    srp_zb_beacon_put(rec, sizeof(rec), &bc);
    f.type = SRP_T_ZB_SCAN;
    f.len = (uint16_t)srp_zb_scan_ev_put(pl, sizeof(pl), SRP_ZB_SCAN_BEACON, 0, 1, rec);
    CHECK(radio_zb_handle_event(&f) && g_scans == 0);       /* no callback set: dropped, still handled */
    radio_zb_on_scan(on_scan, NULL);
    radio_zb_on_state(on_state, NULL);
    radio_zb_on_link(on_link, NULL);
    radio_zb_on_result(on_result, NULL);
    CHECK(radio_zb_handle_event(&f) && g_scans == 1 && g_beacon.channel == 25 && g_beacon.pan_id == 0xBEEF);
    f.len = 2;
    CHECK(radio_zb_handle_event(&f) && g_scans == 1);       /* malformed: handled, callback not called */
    srp_zb_state_t s = {.state = SRP_ZB_ST_JOINED};
    f.type = SRP_T_ZB_STATE;
    f.len = (uint16_t)srp_zb_state_put(pl, sizeof(pl), &s);
    CHECK(radio_zb_handle_event(&f) && g_states == SRP_ZB_ST_JOINED);
    srp_zb_link_ev_t l = {.lqi = 77};
    f.type = SRP_T_ZB_LINK;
    f.len = (uint16_t)srp_zb_link_ev_put(pl, sizeof(pl), &l);
    CHECK(radio_zb_handle_event(&f) && g_links == 77);
    srp_zb_result_t r = {.status = 9};
    f.type = SRP_T_ZB_RESULT;
    f.len = (uint16_t)srp_zb_result_put(pl, sizeof(pl), &r);
    CHECK(radio_zb_handle_event(&f) && g_results == 9);
    f.type = 0x41;
    CHECK(!radio_zb_handle_event(&f));                       /* another mode's type */
    f.type = SRP_T_ZB_SCAN;
    f.flags = SRP_F_REPLY;
    CHECK(!radio_zb_handle_event(&f));                       /* not an event */
}

/* ---- the write side ---- */

static void test_write_ids(void)
{
    CHECK(SRP_T_ZB_PERMIT == 0x92 && SRP_T_ZB_LEAVE == 0x93 && SRP_T_ZB_MGMT_LQI == 0x96 && SRP_T_ZB_DEVICES == 0x98 &&
          SRP_T_ZB_DISCOVER == 0x99 && SRP_T_ZB_ZCL_READ == 0x9A);
    CHECK(SRP_ZB_PERMIT_LEN == 5 && SRP_ZB_LEAVE_LEN == 5 && SRP_ZB_LQI_REQ_LEN == 5 && SRP_ZB_LQI_EV_HDR_LEN == 9 &&
          SRP_ZB_LQI_REC_LEN == 16 && SRP_ZB_DEV_HDR_LEN == 4 && SRP_ZB_DEV_LEN == 17 && SRP_ZB_DISCOVER_LEN == 8 &&
          SRP_ZB_DISC_SIMPLE_LEN == 9 && SRP_ZB_READ_FIXED_LEN == 10 && SRP_ZB_READ_REC_HDR_LEN == 6);
    CHECK(SRP_ZB_TARGET_SELF == 0xFFFE && SRP_ZB_TARGET_COORD == 0 && SRP_ERR_NO_NETWORK == 9 && SRP_ZB_RES_BDB == 5);
    CHECK(strcmp(srp_err_str(SRP_ERR_NO_NETWORK), "not on a network") == 0);
    CHECK(SRP_ZB_FORM_DEFAULT_MASK == 0x02108000u && srp_zb_mask_ok(SRP_ZB_FORM_DEFAULT_MASK));      /* channels 15, 20, 25 */
    /* the largest events and replies fit in one frame */
    CHECK(SRP_ZB_LQI_EV_HDR_LEN + SRP_ZB_LQI_MAX * SRP_ZB_LQI_REC_LEN <= SRP_MAX_PAYLOAD);
    CHECK(SRP_ZB_DEV_HDR_LEN + SRP_ZB_LIST_MAX * SRP_ZB_DEV_LEN <= SRP_MAX_PAYLOAD);
    CHECK(SRP_ZB_DISC_EV_HDR_LEN + SRP_ZB_DISC_SIMPLE_LEN + 4 * SRP_ZB_CLUSTER_MAX <= SRP_MAX_PAYLOAD);
    CHECK(SRP_ZB_READ_EV_HDR_LEN + SRP_ZB_READ_MAX * (SRP_ZB_READ_REC_HDR_LEN + SRP_ZB_VALUE_MAX) <= SRP_MAX_PAYLOAD);
}

static void test_permit_leave(void)
{
    uint8_t b[16];
    srp_zb_permit_t p = {.seconds = 60, .target = SRP_ZB_TARGET_SELF, .token = 0x1234}, q;
    CHECK(srp_zb_permit_put(b, sizeof(b), &p) == 5 && is(b, 5, "3cfeff3412"));
    CHECK(srp_zb_permit_get(b, 5, &q) && q.seconds == 60 && q.target == SRP_ZB_TARGET_SELF && q.token == 0x1234);
    p.target = SRP_ZB_TARGET_COORD;                         /* 0 is the coordinator, a target like any device */
    CHECK(srp_zb_permit_put(b, sizeof(b), &p) == 5 && srp_zb_permit_get(b, 5, &q) && q.target == 0);
    p = (srp_zb_permit_t){.seconds = SRP_ZB_PERMIT_OPEN, .target = SRP_ZB_TARGET_ROUTERS, .token = 1};
    CHECK(srp_zb_permit_put(b, sizeof(b), &p) == 5 && is(b, 5, "fffcff0100"));
    CHECK(srp_zb_permit_get(b, 5, &q) && q.target == 0xFFFC);
    CHECK(!srp_zb_permit_get(b, 4, &q) && srp_zb_permit_put(b, 4, &p) == 0);
    b[1] = 0xFD; b[2] = 0xFF;
    CHECK(!srp_zb_permit_get(b, 5, &q));                    /* a broadcast other than the routers one */
    b[1] = 0xFF;
    CHECK(!srp_zb_permit_get(b, 5, &q));
    b[1] = 0xFE; b[3] = 0; b[4] = 0;
    CHECK(!srp_zb_permit_get(b, 5, &q));                    /* token 0 is reserved */
    CHECK(srp_zb_permit_put(b, 1, &p) == 0 && srp_zb_permit_ev_put(b, 1, 254) == 1 && is(b, 1, "fe"));
    uint8_t secs = 0;
    CHECK(srp_zb_permit_ev_get(b, 1, &secs) && secs == 254 && !srp_zb_permit_ev_get(b, 0, &secs));

    srp_zb_leave_t l = {.target = SRP_ZB_TARGET_SELF, .flags = 0, .token = 0xBEEF}, m;
    CHECK(srp_zb_leave_put(b, sizeof(b), &l) == 5 && is(b, 5, "feff00efbe"));
    CHECK(srp_zb_leave_get(b, 5, &m) && m.target == SRP_ZB_TARGET_SELF && m.flags == 0 && m.token == 0xBEEF);
    l.target = 0x1234;
    srp_zb_leave_put(b, sizeof(b), &l);
    CHECK(srp_zb_leave_get(b, 5, &m) && m.target == 0x1234);    /* well formed: the image answers DENIED */
    l.target = 0xFFFF;
    srp_zb_leave_put(b, sizeof(b), &l);
    CHECK(srp_zb_leave_get(b, 5, &m) && m.target == 0xFFFF);    /* a broadcast too: DENIED by the image, not malformed */
    b[2] = 4;
    CHECK(!srp_zb_leave_get(b, 5, &m));                         /* an undefined flag bit */
    b[2] = 3;
    CHECK(srp_zb_leave_get(b, 5, &m) && m.flags == 3);          /* reserved flags parse; the image denies them */
    CHECK(!srp_zb_leave_get(b, 4, &m));
    b[3] = 0; b[4] = 0;
    CHECK(!srp_zb_leave_get(b, 5, &m));                         /* token 0 */
}

static void test_lqi(void)
{
    uint8_t b[128];
    srp_zb_lqi_req_t r = {.target = 0x1234, .start = 3, .token = 7}, q;
    CHECK(srp_zb_lqi_req_put(b, sizeof(b), &r) == 5 && is(b, 5, "3412030700"));
    CHECK(srp_zb_lqi_req_get(b, 5, &q) && q.target == 0x1234 && q.start == 3 && q.token == 7 && !srp_zb_lqi_req_get(b, 4, &q));
    b[3] = 0;
    CHECK(!srp_zb_lqi_req_get(b, 5, &q));                                   /* token 0 */
    /* raw Zigbee values: rx on 2 (unknown), relationship 4 (previous child), permit 2 (unknown) */
    srp_zb_lqi_rec_t rec = {.short_addr = 0x5678, .ieee = {1, 2, 3, 4, 5, 6, 7, 8}, .dev_type = 1, .rx_on = 2,
                            .relationship = 4, .permit = 2, .depth = 2, .lqi = 200};
    size_t n = srp_zb_lqi_ev_put(b, sizeof(b), 7, 0, 0x1234, 5, 3, &rec, 1);
    CHECK(n == 25 && is(b, n, "070000" "3412" "05" "03" "01" "10" "7856" "0102030405060708" "01" "02" "04" "02" "02" "c8"));
    srp_zb_lqi_ev_t e;
    srp_zb_lqi_rec_t o;
    CHECK(srp_zb_lqi_ev_get(b, n, &e) && e.token == 7 && e.status == 0 && e.target == 0x1234 && e.total == 5 && e.start == 3 &&
          e.count == 1 && e.rec_len == 16 && srp_zb_lqi_rec(&e, 0, &o) && o.short_addr == 0x5678 && o.ieee[7] == 8 &&
          o.rx_on == 2 && o.relationship == 4 && o.permit == 2 && o.depth == 2 && o.lqi == 200 && !srp_zb_lqi_rec(&e, 1, &o));
    CHECK(!srp_zb_lqi_ev_get(b, n - 1, &e));                                /* record cut short */
    CHECK(srp_zb_lqi_ev_put(b, 24, 7, 0, 0x1234, 5, 3, &rec, 1) == 0);     /* does not fit */
    /* a later image's longer records: stepped over by rec_len */
    uint8_t w[64];
    memcpy(w, b, 9);
    w[7] = 2;
    w[8] = 18;
    memcpy(w + 9, b + 9, 16);
    w[25] = 0xAA; w[26] = 0xBB;
    memcpy(w + 27, b + 9, 16);
    w[27] = 0x99;
    CHECK(srp_zb_lqi_ev_get(w, 9 + 36, &e) && srp_zb_lqi_rec(&e, 1, &o) && o.short_addr == 0x5699 && o.lqi == 200);
    CHECK(!srp_zb_lqi_ev_get(w, 9 + 35, &e));
    w[8] = 15;
    CHECK(!srp_zb_lqi_ev_get(w, 9 + 36, &e));                               /* shorter than the fields known */
    CHECK(srp_zb_lqi_ev_put(b, sizeof(b), 7, 0x85, 0x1234, 0, 0, NULL, 0) == 9 && is(b, 9, "0700" "85" "3412" "000000" "10"));
    b[7] = SRP_ZB_LQI_MAX + 1;
    CHECK(!srp_zb_lqi_ev_get(b, 9, &e));
}

static void test_devices(void)
{
    uint8_t b[96];
    srp_zb_dev_t d[2] = {{.short_addr = 1, .ieee = {1, 2, 3, 4, 5, 6, 7, 8}, .node_type = 2, .lqi = 0x50, .parent = 0,
                          .last_seen_s = SRP_ZB_LAST_SEEN_NA},
                         {.short_addr = 2, .flags = SRP_ZB_DEV_F_NOT_NBR, .parent = SRP_ZB_PARENT_NA, .last_seen_s = 90}};
    size_t n = srp_zb_dev_list_put(b, sizeof(b), 40, d, 2);
    CHECK(n == 4 + 34 && is(b, 21, "2800" "02" "11" "0100" "0102030405060708" "02" "00" "50" "0000" "ffff"));
    srp_zb_dev_t o[3];
    uint16_t total;
    uint8_t cnt;
    CHECK(srp_zb_dev_list_get(b, n, &total, o, 3, &cnt) && total == 40 && cnt == 2 && o[0].last_seen_s == 0xFFFF && o[1].last_seen_s == 90 &&
          o[0].ieee[0] == 1 && o[0].node_type == 2 && o[0].parent == 0 && o[0].flags == 0 && o[1].flags == SRP_ZB_DEV_F_NOT_NBR &&
          o[1].parent == SRP_ZB_PARENT_NA);
    CHECK(!srp_zb_dev_list_get(b, n, &total, o, 1, &cnt) && !srp_zb_dev_list_get(b, n - 1, &total, o, 3, &cnt));
    CHECK(srp_zb_dev_list_put(b, 20, 1, d, 1) == 0 && srp_zb_dev_list_put(b, sizeof(b), 0, NULL, 0) == 4);     /* empty list */
    CHECK(srp_zb_dev_list_get(b, 4, &total, o, 3, &cnt) && total == 0 && cnt == 0);
    /* a later image's 20-byte records */
    uint8_t w[64] = {0x01, 0x00, 0x02, 20};
    srp_zb_dev_list_put(b, sizeof(b), 1, d, 2);
    memcpy(w + 4, b + 4, 17);
    memcpy(w + 24, b + 21, 17);
    CHECK(srp_zb_dev_list_get(w, 44, &total, o, 3, &cnt) && cnt == 2 && o[1].short_addr == 2 && o[1].last_seen_s == 90);
    w[3] = 16;
    CHECK(!srp_zb_dev_list_get(w, 44, &total, o, 3, &cnt));
}

static void test_discover(void)
{
    uint8_t b[128];
    srp_zb_discover_t r = {.short_addr = 0x1234, .what = SRP_ZB_DISC_SIMPLE, .endpoint = 1, .cluster = 0, .token = 9}, q;
    CHECK(srp_zb_discover_put(b, sizeof(b), &r) == 8 && is(b, 8, "3412" "02" "01" "0000" "0900"));
    CHECK(srp_zb_discover_get(b, 8, &q) && q.what == 2 && q.endpoint == 1 && q.token == 9);
    b[3] = 0;
    CHECK(!srp_zb_discover_get(b, 8, &q));                  /* a simple descriptor needs an endpoint 1-240 */
    b[2] = 1;
    CHECK(srp_zb_discover_get(b, 8, &q));                   /* endpoints: the endpoint is ignored */
    b[6] = 0;
    CHECK(!srp_zb_discover_get(b, 8, &q));                  /* token 0 */
    b[6] = 9;
    b[2] = 3; b[3] = 5;
    CHECK(srp_zb_discover_get(b, 8, &q) && q.what == 3);    /* well formed; the image answers UNSUPPORTED */
    b[2] = 4;
    CHECK(!srp_zb_discover_get(b, 8, &q));
    b[2] = 0;
    CHECK(!srp_zb_discover_get(b, 8, &q) && !srp_zb_discover_get(b, 7, &q));

    srp_zb_disc_ev_t e = {.token = 9, .what = SRP_ZB_DISC_ENDPOINTS, .short_addr = 0x1234, .ep_count = 2, .eps = {1, 242}}, g;
    size_t n = srp_zb_disc_ev_put(b, sizeof(b), &e);
    CHECK(n == 9 && is(b, n, "0900" "01" "00" "3412" "02" "01f2"));
    CHECK(srp_zb_disc_ev_get(b, n, &g) && g.ep_count == 2 && g.eps[1] == 242 && g.short_addr == 0x1234 && !srp_zb_disc_ev_get(b, n - 1, &g));
    e = (srp_zb_disc_ev_t){.token = 9, .what = SRP_ZB_DISC_SIMPLE, .short_addr = 0x1234, .endpoint = 1, .profile = 0x0104,
                           .device_id = 8, .device_version = 1, .n_in = 2, .n_out = 1, .cut = SRP_ZB_DISC_F_IN_CUT,
                           .clusters = {0x0000, 0x0006, 0x0019}};
    n = srp_zb_disc_ev_put(b, sizeof(b), &e);
    CHECK(n == 6 + 9 + 6 && is(b, n, "0900" "02" "00" "3412" "01" "0401" "0800" "01" "02" "01" "01" "0000" "0600" "1900"));
    CHECK(srp_zb_disc_ev_get(b, n, &g) && g.endpoint == 1 && g.profile == 0x0104 && g.n_in == 2 && g.n_out == 1 && g.clusters[2] == 0x19 &&
          g.cut == SRP_ZB_DISC_F_IN_CUT);
    CHECK(!srp_zb_disc_ev_get(b, n - 1, &g));
    e.status = 0x84;                                        /* a failure carries no body */
    n = srp_zb_disc_ev_put(b, sizeof(b), &e);
    CHECK(n == 6 && is(b, n, "0900" "02" "84" "3412") && srp_zb_disc_ev_get(b, n, &g) && g.status == 0x84 && g.n_in == 0);
    e.status = 0;
    e.n_in = SRP_ZB_CLUSTER_MAX + 1;
    CHECK(srp_zb_disc_ev_put(b, sizeof(b), &e) == 0);
    e.what = 3;
    CHECK(srp_zb_disc_ev_put(b, sizeof(b), &e) == 0);
}

static void test_zcl_read(void)
{
    uint8_t b[256];
    srp_zb_read_t r = {.short_addr = 0x1234, .endpoint = 1, .cluster = 0, .n = 2, .attr = {4, 5}, .manuf = 0, .token = 0x0102}, q;
    size_t n = srp_zb_read_put(b, sizeof(b), &r);
    CHECK(n == 14 && is(b, n, "3412" "01" "0000" "02" "0400" "0500" "0000" "0201"));
    CHECK(srp_zb_read_get(b, n, &q) && q.n == 2 && q.attr[1] == 5 && q.token == 0x0102 && q.cluster == 0 && q.manuf == 0);
    CHECK(!srp_zb_read_get(b, n - 1, &q) && !srp_zb_read_get(b, 9, &q));
    b[12] = 0; b[13] = 0;
    CHECK(!srp_zb_read_get(b, n, &q));                      /* token 0 */
    b[12] = 2; b[13] = 1;
    b[5] = 0;
    CHECK(!srp_zb_read_get(b, n, &q));                      /* no attributes */
    b[5] = SRP_ZB_READ_MAX + 1;
    CHECK(!srp_zb_read_get(b, n, &q));
    b[5] = 2; b[2] = 0;
    CHECK(!srp_zb_read_get(b, n, &q));                      /* endpoint 0 */
    r.n = 0;
    CHECK(srp_zb_read_put(b, sizeof(b), &r) == 0);
    r.n = 2;
    CHECK(srp_zb_read_put(b, 13, &r) == 0);

    uint8_t ev[200];
    size_t len = 0;
    const uint8_t str[] = {3, 'S', 'e', 'n'};
    CHECK(srp_zb_read_ev_begin(ev, sizeof(ev), &len, 0x0102, 0x1234, 1, 0) && len == 8);
    CHECK(srp_zb_read_ev_add(ev, sizeof(ev), &len, 4, 0, 0x42, 0, str, sizeof(str)));
    CHECK(srp_zb_read_ev_add(ev, sizeof(ev), &len, 5, 0x86, 0x42, 0, str, sizeof(str)));    /* a failed attribute carries no value */
    CHECK(srp_zb_read_ev_add(ev, sizeof(ev), &len, 6, 0, 0x48, SRP_ZB_ATTR_F_LEFT_OUT, NULL, 0));     /* an array: left out */
    CHECK(len == 8 + 10 + 6 + 6 && is(ev, len, "0201" "3412" "01" "0000" "03" "0400" "00" "42" "00" "04" "03" "53656e"
                                               "0500" "86" "00" "00" "00" "0600" "00" "48" "02" "00"));
    srp_zb_read_ev_t e;
    srp_zb_attr_t a;
    size_t pos = 0;
    CHECK(srp_zb_read_ev_get(ev, len, &e) && e.token == 0x0102 && e.short_addr == 0x1234 && e.endpoint == 1 && e.count == 3);
    CHECK(srp_zb_read_ev_next(&e, &pos, &a) && a.id == 4 && a.status == 0 && a.type == 0x42 && a.flags == 0 && a.len == 4 && a.value[1] == 'S');
    CHECK(srp_zb_read_ev_next(&e, &pos, &a) && a.id == 5 && a.status == 0x86 && a.len == 0 && a.flags == 0);
    CHECK(srp_zb_read_ev_next(&e, &pos, &a) && a.id == 6 && a.type == 0x48 && a.flags == SRP_ZB_ATTR_F_LEFT_OUT && a.len == 0);
    CHECK(!srp_zb_read_ev_next(&e, &pos, &a));
    CHECK(!srp_zb_read_ev_get(ev, len - 1, &e));            /* last record cut short */
    /* a long value is cut and flagged, the buffer limit is honoured, the attribute count is capped */
    uint8_t big[100];
    memset(big, 7, sizeof(big));
    len = 0;
    srp_zb_read_ev_begin(ev, sizeof(ev), &len, 1, 2, 1, 0);
    CHECK(srp_zb_read_ev_add(ev, sizeof(ev), &len, 1, 0, 0x41, 0, big, sizeof(big)) && ev[len - SRP_ZB_VALUE_MAX - 1] == SRP_ZB_VALUE_MAX &&
          ev[len - SRP_ZB_VALUE_MAX - 2] == SRP_ZB_ATTR_F_CUT);
    CHECK(srp_zb_read_ev_add(ev, sizeof(ev), &len, 2, 0, 0x41, 0, big, sizeof(big)));
    CHECK(!srp_zb_read_ev_add(ev, sizeof(ev), &len, 3, 0, 0x41, 0, big, sizeof(big)) && ev[7] == 2);   /* 8 + 70 + 70: a third does not fit in 200 */
    for (unsigned i = 0; i < SRP_ZB_READ_MAX; i++) {
        srp_zb_read_ev_begin(ev, sizeof(ev), &len, 1, 2, 1, 0);
        for (unsigned j = 0; j < i; j++) {
            srp_zb_read_ev_add(ev, sizeof(ev), &len, (uint16_t)j, 0x86, 0, 0, NULL, 0);
        }
    }
    CHECK(ev[7] == SRP_ZB_READ_MAX - 1 && srp_zb_read_ev_add(ev, sizeof(ev), &len, 99, 0x86, 0, 0, NULL, 0) &&
          !srp_zb_read_ev_add(ev, sizeof(ev), &len, 100, 0x86, 0, 0, NULL, 0));

    /* value sizes in the ZCL wire form: the size a value declares, from at most its prefix */
    const uint8_t lng[] = {2, 0, 'a', 'b'};
    CHECK(srp_zb_zcl_value_len(0x20, str, 4) == 1 && srp_zb_zcl_value_len(0x21, str, 4) == 2 && srp_zb_zcl_value_len(0x39, str, 4) == 4 &&
          srp_zb_zcl_value_len(0xF0, str, 4) == 8 && srp_zb_zcl_value_len(0x10, str, 1) == 1 && srp_zb_zcl_value_len(0xF1, str, 0) == 16);
    CHECK(srp_zb_zcl_value_len(0x42, str, 4) == 4 && srp_zb_zcl_value_len(0x42, str, 1) == 4 && srp_zb_zcl_value_len(0x43, lng, 4) == 4 &&
          srp_zb_zcl_value_len(0x42, (const uint8_t *)"\xff", 1) == 1 && srp_zb_zcl_value_len(0x44, (const uint8_t *)"\xff\xff", 2) == 2 &&
          srp_zb_zcl_value_len(0xFE, str, 4) == 0 && srp_zb_zcl_value_len(0x42, str, 0) == 0 && srp_zb_zcl_value_len(0x43, lng, 1) == 0);
    /* types not sized: data40-64, array, structure, set, bag */
    const uint8_t not_sized[] = {0x0C, 0x0D, 0x0E, 0x0F, 0x48, 0x4C, 0x50, 0x51};
    for (unsigned i = 0; i < sizeof(not_sized); i++) {
        CHECK(srp_zb_zcl_value_len(not_sized[i], big, sizeof(big)) == 0);
    }
    /* a long string over 254 bytes is cut, not dropped */
    uint8_t *ls = malloc(2 + 300);
    ls[0] = 300 & 0xFF; ls[1] = 300 >> 8;
    memset(ls + 2, 'x', 300);
    size_t vl = srp_zb_zcl_value_len(0x44, ls, SRP_ZB_VALUE_MAX);
    CHECK(vl == 302);
    srp_zb_read_ev_begin(ev, sizeof(ev), &len, 1, 2, 1, 0);
    CHECK(srp_zb_read_ev_add(ev, sizeof(ev), &len, 7, 0, 0x44, 0, ls, vl) && ev[8 + 4] == SRP_ZB_ATTR_F_CUT && ev[8 + 5] == SRP_ZB_VALUE_MAX &&
          ev[8 + 6] == 0x2C && ev[8 + 7] == 0x01 && ev[8 + 8] == 'x');
    free(ls);
    /* a malformed length byte: a character string that says 200 bytes in a buffer of exactly the cut. Under ASan any
     * read past the 64 bytes fails the test: the length is believed for the cut flag, never for the copy. */
    uint8_t *bad = malloc(SRP_ZB_VALUE_MAX);
    memset(bad, 'y', SRP_ZB_VALUE_MAX);
    bad[0] = 200;
    vl = srp_zb_zcl_value_len(0x42, bad, SRP_ZB_VALUE_MAX);
    CHECK(vl == 201);
    srp_zb_read_ev_begin(ev, sizeof(ev), &len, 1, 2, 1, 0);
    CHECK(srp_zb_read_ev_add(ev, sizeof(ev), &len, 8, 0, 0x42, 0, bad, vl) && ev[8 + 4] == SRP_ZB_ATTR_F_CUT &&
          ev[8 + 5] == SRP_ZB_VALUE_MAX && ev[8 + 6] == 200 && ev[8 + 6 + 63] == 'y');
    free(bad);
}

static int g_permit, g_lqi, g_disc, g_read;
static void on_permit(void *ctx, uint8_t s)
{
    (void)ctx;
    g_permit = s;
}
static void on_lqi(void *ctx, const srp_zb_lqi_ev_t *e)
{
    (void)ctx;
    g_lqi = e->count;
}
static void on_disc(void *ctx, const srp_zb_disc_ev_t *e)
{
    (void)ctx;
    g_disc = e->ep_count;
}
static void on_read(void *ctx, const srp_zb_read_ev_t *e)
{
    (void)ctx;
    g_read = e->count;
}

static void test_write_calls(void)
{
    memset(&fake, 0, sizeof(fake));
    CHECK(radio_zb_permit(60, SRP_ZB_TARGET_SELF, 5) == SRP_OK && fake.type == 0x92 && is(fake.req, fake.req_len, "3cfeff0500"));
    CHECK(radio_zb_permit(0, 0xFFF9, 5) == SRP_ERR_BAD_PAYLOAD && radio_zb_permit(60, SRP_ZB_TARGET_SELF, 0) == SRP_ERR_BAD_PAYLOAD &&
          fake.calls == 1);
    CHECK(radio_zb_leave(0x42) == SRP_OK && fake.type == 0x93 && is(fake.req, fake.req_len, "feff004200"));
    CHECK(radio_zb_leave(0) == SRP_ERR_BAD_PAYLOAD && fake.calls == 2);
    CHECK(radio_zb_mgmt_lqi(0x1234, 0, 1) == SRP_OK && fake.type == 0x96 && is(fake.req, fake.req_len, "3412000100"));
    CHECK(radio_zb_mgmt_lqi(0xFFFF, 0, 1) == SRP_ERR_BAD_PAYLOAD && radio_zb_mgmt_lqi(0x1234, 0, 0) == SRP_ERR_BAD_PAYLOAD && fake.calls == 3);
    CHECK(radio_zb_discover(0x1234, SRP_ZB_DISC_ENDPOINTS, 0, 2) == SRP_OK && fake.type == 0x99 && is(fake.req, fake.req_len, "3412010000000200"));
    CHECK(radio_zb_discover(0x1234, SRP_ZB_DISC_SIMPLE, 0, 2) == SRP_ERR_BAD_PAYLOAD &&
          radio_zb_discover(0x1234, SRP_ZB_DISC_ENDPOINTS, 0, 0) == SRP_ERR_BAD_PAYLOAD && fake.calls == 4);
    /* A refusal on this side goes through radio_refused_here() once, and radio_call() is not reached. */
    g_refused = 0;
    int calls_before = fake.calls;
    CHECK(radio_zb_discover(0x1234, 2, 0, 2) == SRP_ERR_BAD_PAYLOAD && g_refused == 1 && fake.calls == calls_before);
    CHECK(radio_zb_discover(0x1234, SRP_ZB_DISC_ENDPOINTS, 0, 0) == SRP_ERR_BAD_PAYLOAD && g_refused == 2 &&
          fake.calls == calls_before);
    const uint16_t at[2] = {4, 5};
    CHECK(radio_zb_zcl_read(0x1234, 1, 0, at, 2, 0, 3) == SRP_OK && fake.type == 0x9A && fake.req_len == 14 &&
          is(fake.req, fake.req_len, "3412010000020400050000000300"));
    CHECK(radio_zb_zcl_read(0x1234, 1, 0, at, 0, 0, 3) == SRP_ERR_BAD_PAYLOAD && radio_zb_zcl_read(0x1234, 1, 0, NULL, 1, 0, 3) == SRP_ERR_BAD_PAYLOAD &&
          radio_zb_zcl_read(0x1234, 1, 0, at, 2, 0, 0) == SRP_ERR_BAD_PAYLOAD && fake.calls == 5);

    srp_zb_dev_t d[2] = {{.short_addr = 1}, {.short_addr = 2}};
    fake.rsp_len = srp_zb_dev_list_put(fake.rsp, sizeof(fake.rsp), 2, d, 2);
    srp_zb_dev_t out[4];
    uint16_t total = 0;
    uint8_t n = 0;
    CHECK(radio_zb_devices(0, out, 4, &total, &n) == SRP_OK && total == 2 && n == 2 && out[1].short_addr == 2 && fake.type == 0x98);
    CHECK(radio_zb_devices(0, out, 1, &total, &n) == SRP_E_REPLY && radio_zb_devices(0, out, SRP_ZB_LIST_MAX + 1, &total, &n) == SRP_ERR_BAD_PAYLOAD);

    uint8_t pl[128];
    srp_frame_t f = {.flags = SRP_F_EVENT, .payload = pl};
    f.type = SRP_T_ZB_PERMIT;
    f.len = (uint16_t)srp_zb_permit_ev_put(pl, sizeof(pl), 30);
    CHECK(radio_zb_handle_event(&f) && g_permit == 0);      /* no callback set: handled and dropped */
    radio_zb_on_permit(on_permit, NULL);
    radio_zb_on_lqi(on_lqi, NULL);
    radio_zb_on_discover(on_disc, NULL);
    radio_zb_on_read(on_read, NULL);
    CHECK(radio_zb_handle_event(&f) && g_permit == 30);
    srp_zb_lqi_rec_t rec = {.short_addr = 3};
    f.type = SRP_T_ZB_MGMT_LQI;
    f.len = (uint16_t)srp_zb_lqi_ev_put(pl, sizeof(pl), 1, 0, 2, 1, 0, &rec, 1);
    CHECK(radio_zb_handle_event(&f) && g_lqi == 1);
    srp_zb_disc_ev_t de = {.what = SRP_ZB_DISC_ENDPOINTS, .ep_count = 3, .eps = {1, 2, 3}};
    f.type = SRP_T_ZB_DISCOVER;
    f.len = (uint16_t)srp_zb_disc_ev_put(pl, sizeof(pl), &de);
    CHECK(radio_zb_handle_event(&f) && g_disc == 3);
    size_t len = 0;
    srp_zb_read_ev_begin(pl, sizeof(pl), &len, 1, 2, 1, 0);
    srp_zb_read_ev_add(pl, sizeof(pl), &len, 4, 0x86, 0, 0, NULL, 0);
    f.type = SRP_T_ZB_ZCL_READ;
    f.len = (uint16_t)len;
    CHECK(radio_zb_handle_event(&f) && g_read == 1);
    f.len = 3;
    g_read = 0;
    CHECK(radio_zb_handle_event(&f) && g_read == 0);        /* malformed: handled, callback not called */
}

/* #103: the scan request's optional token, the end event's tail (token, mask, generation) and the match helper, in
 * both layouts. */
static srp_zb_scan_ev_t g_tail_ev;
static int g_tail_scans;
static void on_scan_tail(void *ctx, const srp_zb_scan_ev_t *ev)
{
    (void)ctx;
    g_tail_scans++;
    g_tail_ev = *ev;
}

static void test_scan_echo(void)
{
    uint8_t b[SRP_ZB_SCAN_EV_HDR_LEN + 2 * SRP_ZB_BEACON_LEN + SRP_ZB_SCAN_EV_TAIL_LEN];
    srp_zb_scan_req_t r = {.kind = SRP_ZB_SCAN_BEACON, .channel_mask = SRP_ZB_CH_ALL, .dwell_ms = 250, .token = 0x1234}, q;

    /* the request: token 0 is the old 7 bytes, byte for byte; a token makes it 9 */
    CHECK(srp_zb_scan_req_put(b, sizeof(b), &r) == 9 && is(b, 9, "0200f8ff07" "fa00" "3412"));
    CHECK(srp_zb_scan_req_get(b, 9, &q) && q.token == 0x1234 && q.channel_mask == SRP_ZB_CH_ALL && q.dwell_ms == 250);
    CHECK(srp_zb_scan_req_get(b, 7, &q) && q.token == 0);       /* what an image before the token reads */
    CHECK(srp_zb_scan_req_get(b, 8, &q) && q.token == 0);       /* half a token: none */
    CHECK(srp_zb_scan_req_put(b, 8, &r) == 0);                  /* no room for the token */
    r.token = 0;
    CHECK(srp_zb_scan_req_put(b, 7, &r) == 7 && is(b, 7, "0200f8ff07" "fa00"));

    /* the old layout: no tail, and the helper cannot tell */
    uint8_t rec[2 * SRP_ZB_BEACON_LEN];
    srp_zb_beacon_t bc = {.channel = 15, .pan_id = 0x1234, .short_addr = 0x5678, .lqi = 90, .rssi = -50, .flags = 5};
    CHECK(srp_zb_beacon_put(rec, 16, &bc) == 16);
    bc.channel = 20;
    CHECK(srp_zb_beacon_put(rec + 16, 16, &bc) == 16);
    size_t len = srp_zb_scan_ev_put(b, sizeof(b), SRP_ZB_SCAN_BEACON, SRP_ZB_SCAN_DONE, 2, rec);
    srp_zb_scan_ev_t ev;
    srp_zb_beacon_t g;
    CHECK(len == 35 && srp_zb_scan_ev_get(b, len, &ev) && !ev.echo && ev.token == 0 && ev.channel_mask == 0 && ev.gen == 0);
    CHECK(srp_zb_scan_ev_match(&ev, 0x1234, SRP_ZB_CH_ALL) == SRP_ZB_SCAN_UNKNOWN);
    CHECK(srp_zb_scan_ev_match(&ev, 0, SRP_ZB_CH_ALL) == SRP_ZB_SCAN_UNKNOWN);

    /* the new layout: the tail after the records */
    CHECK(srp_zb_scan_ev_tail_put(b, sizeof(b), len, 0x1234, SRP_ZB_CH_ALL, 0x0102) == 43);
    CHECK(is(b + 35, 8, "3412" "00f8ff07" "0201"));
    CHECK(srp_zb_scan_ev_get(b, 43, &ev) && ev.echo && ev.token == 0x1234 && ev.channel_mask == SRP_ZB_CH_ALL &&
          ev.gen == 0x0102 && ev.kind == SRP_ZB_SCAN_BEACON && ev.status == SRP_ZB_SCAN_DONE && ev.count == 2);
    CHECK(srp_zb_scan_beacon(&ev, 1, &g) && g.channel == 20 && g.short_addr == 0x5678);     /* records as before */
    CHECK(srp_zb_scan_ev_match(&ev, 0x1234, SRP_ZB_CH_ALL) == SRP_ZB_SCAN_MINE);
    CHECK(srp_zb_scan_ev_match(&ev, 0x1235, SRP_ZB_CH_ALL) == SRP_ZB_SCAN_OTHER);  /* a scan given up on */
    CHECK(srp_zb_scan_ev_match(&ev, 0x1234, 1u << 15) == SRP_ZB_SCAN_OTHER);       /* same token, other channels */
    CHECK(srp_zb_scan_ev_match(&ev, 0, SRP_ZB_CH_ALL) == SRP_ZB_SCAN_OTHER);
    /* an old client's check, the record count against the length only: it reads the new layout as before */
    CHECK(43 >= SRP_ZB_SCAN_EV_HDR_LEN + b[2] * SRP_ZB_BEACON_LEN && b[1] <= SRP_ZB_SCAN_TRUNCATED);
    /* part of a tail is no tail */
    CHECK(srp_zb_scan_ev_get(b, 42, &ev) && !ev.echo && ev.count == 2);
    CHECK(srp_zb_scan_ev_tail_put(b, 42, len, 1, SRP_ZB_CH_ALL, 0) == 0);          /* no room */
    CHECK(srp_zb_scan_ev_tail_put(b, sizeof(b), 0, 1, SRP_ZB_CH_ALL, 0) == 0);     /* no event to append to */

    /* a failed scan with no token (an old client's request): the tail echoes token 0 */
    len = srp_zb_scan_ev_put(b, sizeof(b), SRP_ZB_SCAN_ENERGY, SRP_ZB_SCAN_FAILED, 0, NULL);
    CHECK(srp_zb_scan_ev_tail_put(b, sizeof(b), len, 0, 1u << 11, 7) == 11 && is(b, 11, "010100" "0000" "00080000" "0700"));
    CHECK(srp_zb_scan_ev_get(b, 11, &ev) && ev.echo && ev.status == SRP_ZB_SCAN_FAILED && ev.count == 0 && ev.gen == 7);
    CHECK(srp_zb_scan_ev_match(&ev, 0, 1u << 11) == SRP_ZB_SCAN_MINE);

    /* the client: radio_zb_scan_tok sends the 9 bytes; the callback gets the tail */
    memset(&fake, 0, sizeof(fake));
    CHECK(radio_zb_scan_tok(SRP_ZB_SCAN_ENERGY, 1u << 11, 0, 0xBEEF) == SRP_OK && fake.type == 0x9C && fake.req_len == 9 &&
          is(fake.req, 9, "0100080000" "0000" "efbe"));
    CHECK(radio_zb_scan_tok(SRP_ZB_SCAN_ENERGY, 1u << 11, 0, 0) == SRP_ERR_BAD_PAYLOAD && fake.calls == 1); /* token 0 */
    CHECK(radio_zb_scan_tok(SRP_ZB_SCAN_ENERGY, 0, 0, 1) == SRP_ERR_BAD_PAYLOAD && fake.calls == 1);       /* no channel */
    radio_zb_on_scan(on_scan_tail, NULL);
    srp_frame_t f = {.flags = SRP_F_EVENT, .type = SRP_T_ZB_SCAN, .payload = b, .len = 11};
    CHECK(radio_zb_handle_event(&f) && g_tail_scans == 1 && g_tail_ev.echo && g_tail_ev.gen == 7 &&
          srp_zb_scan_ev_match(&g_tail_ev, 0, 1u << 11) == SRP_ZB_SCAN_MINE);
    f.len = 3;                                              /* the old layout of the same event */
    CHECK(radio_zb_handle_event(&f) && g_tail_scans == 2 && !g_tail_ev.echo &&
          srp_zb_scan_ev_match(&g_tail_ev, 0, 1u << 11) == SRP_ZB_SCAN_UNKNOWN);
    radio_zb_on_scan(NULL, NULL);
}

int main(void)
{
    test_ids();
    test_sizes();
    test_net();
    test_state();
    test_lists();
    test_link();
    test_scan();
    test_scan_echo();
    test_stats_result();
    test_calls();
    test_events();
    test_write_ids();
    test_permit_leave();
    test_lqi();
    test_devices();
    test_discover();
    test_zcl_read();
    test_write_calls();
    return DONE();
}
