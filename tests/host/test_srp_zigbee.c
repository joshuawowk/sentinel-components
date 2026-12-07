/* Sentinel radio protocol, Zigbee mode: payload codecs with byte vectors, the scan dwell rule, the
 * capability bit, and the Tab5's typed calls (sapp_radio/radio_zigbee.c) against a fake radio_call(). */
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
    CHECK(SRP_ZB_NET_LEN == 7 && SRP_ZB_STATE_LEN == 26 && SRP_ZB_NBR_LEN == 18 && SRP_ZB_ROUTE_LEN == 6);
    CHECK(SRP_ZB_LINK_EV_LEN == 9 && SRP_ZB_SCAN_REQ_LEN == 7 && SRP_ZB_STATS_LEN == 28 && SRP_ZB_BEACON_LEN == 16);
    /* the biggest replies and events fit in one frame */
    CHECK(SRP_ZB_LIST_HDR_LEN + SRP_ZB_LIST_MAX * SRP_ZB_NBR_LEN <= SRP_MAX_PAYLOAD);
    CHECK(SRP_ZB_SCAN_EV_HDR_LEN + SRP_ZB_BEACON_MAX * SRP_ZB_BEACON_LEN <= SRP_MAX_PAYLOAD);
}

static void test_net(void)
{
    uint8_t b[16];
    srp_zb_net_t n = {.op = SRP_ZB_NET_JOIN, .channel_mask = 0x07FFF800u, .flags = 3, .tx_dbm = -4};
    CHECK(srp_zb_net_put(b, sizeof(b), &n) == 7 && is(b, 7, "0100f8ff0703fc"));
    srp_zb_net_t q;
    CHECK(srp_zb_net_get(b, 7, &q) && q.op == 1 && q.channel_mask == 0x07FFF800u && q.flags == 3 && q.tx_dbm == -4);
    CHECK(!srp_zb_net_get(b, 6, &q));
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
    CHECK(srp_zb_net_get(b, 8, &q) && q.channel_mask == 0);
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
    CHECK(srp_zb_scan_exp(1) == 0 && srp_zb_scan_exp(30) == 0 && srp_zb_scan_exp(31) == 1 && srp_zb_scan_exp(77) == 2 &&
          srp_zb_scan_exp(78) == 3 && srp_zb_scan_exp(250) == 4 && srp_zb_scan_exp(0) == 4 && srp_zb_scan_exp(261) == 4 &&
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
    b[2] = 5;
    CHECK(!srp_zb_result_get(b, 4, &rq));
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
    CHECK(radio_zb_net(SRP_ZB_NET_STOP, 0, 0, 0) == SRP_OK && fake.type == 0x90);
    CHECK(radio_zb_net(9, 0, 0, 0) == SRP_ERR_BAD_PAYLOAD);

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

int main(void)
{
    test_ids();
    test_sizes();
    test_net();
    test_state();
    test_lists();
    test_link();
    test_scan();
    test_stats_result();
    test_calls();
    test_events();
    return DONE();
}
