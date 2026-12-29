/* Sentinel radio protocol, ESP-NOW mode: payload codecs, the channel rule, the receive filter, and
 * the Tab5's typed calls (sapp_radio/radio_espnow.c) against a fake radio_call(). */
#include <string.h>
#include "sapp_radio_espnow.h"
#include "srp_espnow.h"
#include "t.h"

static void test_sizes(void)
{
    CHECK(SRP_ESPNOW_STAT_LEN == 27 && SRP_ESPNOW_RX_HDR_LEN == 12 && SRP_ESPNOW_SENT_LEN == 3);
    CHECK(SRP_T_ESPNOW_CONFIG == 0x40 && SRP_T_ESPNOW_SEND == 0x41 && SRP_T_ESPNOW_RX == 0x42 &&
          SRP_T_ESPNOW_STAT == 0x43);
    /* the biggest events fit in one frame */
    CHECK(SRP_ESPNOW_RX_HDR_LEN + SRP_ESPNOW_DATA_MAX <= SRP_MAX_PAYLOAD);
    CHECK(SRP_ESPNOW_SEND_HDR_LEN + SRP_ESPNOW_DATA_MAX <= SRP_MAX_PAYLOAD);
}

static void test_config(void)
{
    srp_espnow_config_t c = {.channel = 149, .flags = SRP_ESPNOW_CFG_FILTER, .filter_len = 3,
                             .filter = {0xA5, 0x00, 0x7F}};
    uint8_t b[SRP_ESPNOW_CONFIG_HDR_LEN + SRP_ESPNOW_FILTER_MAX + 2];
    CHECK(srp_espnow_config_put(b, sizeof(b), &c) == 6);
    /* the layout on the wire */
    CHECK(b[0] == 149 && b[1] == 1 && b[2] == 3 && b[3] == 0xA5 && b[4] == 0x00 && b[5] == 0x7F);

    srp_espnow_config_t q;
    memset(&q, 0xAA, sizeof(q));
    CHECK(srp_espnow_config_get(b, 6, &q));
    CHECK(q.channel == 149 && q.flags == 1 && q.filter_len == 3 && memcmp(q.filter, c.filter, 3) == 0);
    CHECK(q.filter[3] == 0 && q.filter[7] == 0);        /* the rest is zeroed */
    /* a longer payload (a later minor version) is read the same */
    b[6] = 0x77;
    CHECK(srp_espnow_config_get(b, 7, &q) && q.filter_len == 3);

    /* no filter: the shortest request */
    srp_espnow_config_t n0 = {.channel = 1};
    CHECK(srp_espnow_config_put(b, sizeof(b), &n0) == 3 && b[0] == 1 && b[1] == 0 && b[2] == 0);
    CHECK(srp_espnow_config_get(b, 3, &q) && q.channel == 1 && q.filter_len == 0);
    /* a filter that is stored but not switched on is allowed */
    srp_espnow_config_t off = {.channel = 6, .flags = 0, .filter_len = 2, .filter = {1, 2}};
    CHECK(srp_espnow_config_put(b, sizeof(b), &off) == 5);

    /* filter of 8 is the longest */
    srp_espnow_config_t f8 = {.channel = 11, .flags = 1, .filter_len = 8, .filter = {1, 2, 3, 4, 5, 6, 7, 8}};
    CHECK(srp_espnow_config_put(b, sizeof(b), &f8) == 11);
    CHECK(srp_espnow_config_get(b, 11, &q) && q.filter_len == 8 && q.filter[7] == 8);
    /* filter_len 9 */
    b[2] = 9;
    CHECK(!srp_espnow_config_get(b, 12, &q));
    srp_espnow_config_t f9 = f8;
    f9.filter_len = 9;
    CHECK(srp_espnow_config_put(b, sizeof(b), &f9) == 0);
    /* the filter is cut short */
    CHECK(srp_espnow_config_put(b, sizeof(b), &f8) == 11);
    CHECK(!srp_espnow_config_get(b, 10, &q));
    CHECK(!srp_espnow_config_get(b, 2, &q));
    CHECK(!srp_espnow_config_get(b, 0, &q));
    CHECK(srp_espnow_config_put(b, 10, &f8) == 0);
    CHECK(srp_espnow_config_put(b, 2, &n0) == 0);
    /* every reserved flag bit is refused, on both ends */
    for (int bit = 1; bit < 8; bit++) {
        srp_espnow_config_t r = {.channel = 1, .flags = (uint8_t)(1u << bit)};
        CHECK(srp_espnow_config_put(b, sizeof(b), &r) == 0);
        uint8_t raw[3] = {1, (uint8_t)(1u << bit), 0};
        CHECK(!srp_espnow_config_get(raw, 3, &q));
        raw[1] |= 1;
        CHECK(!srp_espnow_config_get(raw, 3, &q));
    }
}

static void test_send(void)
{
    uint8_t data[SRP_ESPNOW_DATA_MAX + 1];
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)(i * 3u + 1u);
    }
    uint8_t b[SRP_ESPNOW_SEND_HDR_LEN + SRP_ESPNOW_DATA_MAX + 4];
    srp_espnow_send_t m = {.dest = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55}, .len = 4, .data = data};
    CHECK(srp_espnow_send_put(b, sizeof(b), &m) == 10);
    CHECK(b[0] == 0x02 && b[5] == 0x55 && b[6] == 1 && b[9] == 10);

    srp_espnow_send_t q;
    CHECK(srp_espnow_send_get(b, 10, &q));
    CHECK(q.len == 4 && memcmp(q.dest, m.dest, 6) == 0 && q.data == b + 6 && memcmp(q.data, data, 4) == 0);

    /* 1 byte and 250 bytes are the limits */
    m.len = 1;
    CHECK(srp_espnow_send_put(b, sizeof(b), &m) == 7 && srp_espnow_send_get(b, 7, &q) && q.len == 1);
    m.len = 250;
    CHECK(srp_espnow_send_put(b, sizeof(b), &m) == 256 && srp_espnow_send_get(b, 256, &q) && q.len == 250);
    CHECK(memcmp(q.data, data, 250) == 0);
    /* 0 and 251 are not */
    m.len = 0;
    CHECK(srp_espnow_send_put(b, sizeof(b), &m) == 0);
    m.len = 251;
    CHECK(srp_espnow_send_put(b, sizeof(b), &m) == 0);
    CHECK(!srp_espnow_send_get(b, 6, &q));          /* the MAC address alone */
    CHECK(!srp_espnow_send_get(b, 257, &q));
    CHECK(!srp_espnow_send_get(b, 5, &q) && !srp_espnow_send_get(b, 0, &q));
    /* short buffers, and no data pointer */
    m.len = 250;
    CHECK(srp_espnow_send_put(b, 255, &m) == 0);
    m.len = 1;
    CHECK(srp_espnow_send_put(b, 6, &m) == 0);
    m.data = NULL;
    CHECK(srp_espnow_send_put(b, sizeof(b), &m) == 0);

    /* the reply: a u16 send ID, little-endian */
    uint8_t r[SRP_ESPNOW_SEND_REPLY_LEN + 1];
    uint16_t id = 0;
    CHECK(srp_espnow_send_id_put(r, sizeof(r), 0xBEEF) == 2 && r[0] == 0xEF && r[1] == 0xBE);
    CHECK(srp_espnow_send_id_get(r, 2, &id) && id == 0xBEEF);
    CHECK(srp_espnow_send_id_get(r, 3, &id) && id == 0xBEEF);
    CHECK(!srp_espnow_send_id_get(r, 1, &id) && !srp_espnow_send_id_get(r, 0, &id));
    CHECK(srp_espnow_send_id_put(r, 1, 1) == 0);
}

static void test_sent(void)
{
    srp_espnow_sent_t s = {.send_id = 0x0102, .status = SRP_ESPNOW_SENT_FAILED};
    uint8_t b[SRP_ESPNOW_SENT_LEN + 1];
    CHECK(srp_espnow_sent_put(b, sizeof(b), &s) == 3);
    CHECK(b[0] == 0x02 && b[1] == 0x01 && b[2] == 1);
    srp_espnow_sent_t q;
    CHECK(srp_espnow_sent_get(b, 3, &q) && q.send_id == 0x0102 && q.status == 1);
    s.status = SRP_ESPNOW_SENT_OK;
    s.send_id = 0xFFFF;
    CHECK(srp_espnow_sent_put(b, sizeof(b), &s) == 3 && srp_espnow_sent_get(b, 4, &q) && q.send_id == 0xFFFF &&
          q.status == 0);
    CHECK(!srp_espnow_sent_get(b, 2, &q));
    CHECK(srp_espnow_sent_put(b, 2, &s) == 0);
    b[2] = 2;                                       /* a status nobody defined */
    CHECK(!srp_espnow_sent_get(b, 3, &q));
    s.status = 2;
    CHECK(srp_espnow_sent_put(b, sizeof(b), &s) == 0);
}

static void test_rx(void)
{
    uint8_t data[SRP_ESPNOW_DATA_MAX];
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)(255u - i);
    }
    uint8_t b[SRP_ESPNOW_RX_HDR_LEN + SRP_ESPNOW_DATA_MAX + 2];
    srp_espnow_rx_t r = {.src = {0xA0, 0xB1, 0xC2, 0xD3, 0xE4, 0xF5}, .rssi = -67, .channel = 11,
                         .t_ms = 0x01020304u, .len = 3, .data = data};
    CHECK(srp_espnow_rx_put(b, sizeof(b), &r) == 15);
    /* src, rssi, channel, u32 t_ms little-endian, then the payload */
    CHECK(b[0] == 0xA0 && b[5] == 0xF5 && b[6] == 0xBD && b[7] == 11);
    CHECK(b[8] == 4 && b[9] == 3 && b[10] == 2 && b[11] == 1 && b[12] == 255 && b[14] == 253);

    srp_espnow_rx_t q;
    memset(&q, 0, sizeof(q));
    CHECK(srp_espnow_rx_get(b, 15, &q));
    CHECK(memcmp(q.src, r.src, 6) == 0 && q.rssi == -67 && q.channel == 11 && q.t_ms == 0x01020304u);
    CHECK(q.len == 3 && q.data == b + 12 && memcmp(q.data, data, 3) == 0);

    r.len = 1;
    r.rssi = 127;
    r.t_ms = 0xFFFFFFFFu;
    CHECK(srp_espnow_rx_put(b, sizeof(b), &r) == 13 && srp_espnow_rx_get(b, 13, &q) && q.len == 1 &&
          q.rssi == 127 && q.t_ms == 0xFFFFFFFFu);
    r.len = 250;
    CHECK(srp_espnow_rx_put(b, sizeof(b), &r) == 262 && srp_espnow_rx_get(b, 262, &q) && q.len == 250);
    CHECK(memcmp(q.data, data, 250) == 0);
    r.len = 0;
    CHECK(srp_espnow_rx_put(b, sizeof(b), &r) == 0);
    r.len = 251;
    CHECK(srp_espnow_rx_put(b, sizeof(b), &r) == 0);
    CHECK(!srp_espnow_rx_get(b, 12, &q) && !srp_espnow_rx_get(b, 263, &q) && !srp_espnow_rx_get(b, 0, &q));
    r.len = 250;
    CHECK(srp_espnow_rx_put(b, 261, &r) == 0);
    r.len = 1;
    CHECK(srp_espnow_rx_put(b, 12, &r) == 0);
    r.data = NULL;
    CHECK(srp_espnow_rx_put(b, sizeof(b), &r) == 0);
}

static void test_stat(void)
{
    srp_espnow_stat_t s = {.rx = 0x01020304u, .rx_dropped = 5, .rx_filtered = 6, .tx = 7, .tx_fail = 0xFFFFFFFFu,
                           .channel = 165, .own_mac = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60}};
    uint8_t b[SRP_ESPNOW_STAT_LEN + 2];
    CHECK(srp_espnow_stat_put(b, sizeof(b), &s) == 27);
    CHECK(b[0] == 4 && b[3] == 1 && b[4] == 5 && b[8] == 6 && b[12] == 7 && b[16] == 0xFF && b[19] == 0xFF);
    CHECK(b[20] == 165 && b[21] == 0x10 && b[26] == 0x60);
    srp_espnow_stat_t q;
    CHECK(srp_espnow_stat_get(b, sizeof(b), &q));
    CHECK(q.rx == 0x01020304u && q.rx_dropped == 5 && q.rx_filtered == 6 && q.tx == 7 && q.tx_fail == 0xFFFFFFFFu);
    CHECK(q.channel == 165 && memcmp(q.own_mac, s.own_mac, 6) == 0);
    CHECK(!srp_espnow_stat_get(b, 26, &q) && !srp_espnow_stat_get(b, 0, &q));
    CHECK(srp_espnow_stat_put(b, 26, &s) == 0);
}

static void test_channels(void)
{
    static const uint8_t us5[] = {36, 40, 44, 48, 149, 153, 157, 161, 165};
    for (unsigned ch = 0; ch < 256; ch++) {
        bool want = (ch >= 1 && ch <= 11);
        for (size_t i = 0; i < sizeof(us5); i++) {
            want = want || ch == us5[i];
        }
        CHECK(srp_espnow_channel_ok(SRP_REGION_US_CA, (uint8_t)ch) == want);
        /* a unit with no region is held to the same limits */
        CHECK(srp_espnow_channel_ok(SRP_REGION_NONE, (uint8_t)ch) == want);
        bool lab = (ch >= 1 && ch <= 14) || (ch >= 36 && ch <= 177);
        CHECK(srp_espnow_channel_ok(SRP_REGION_LAB, (uint8_t)ch) == lab);
    }
    CHECK(!srp_espnow_channel_ok(SRP_REGION_US_CA, 0) && !srp_espnow_channel_ok(SRP_REGION_US_CA, 12));
    CHECK(!srp_espnow_channel_ok(SRP_REGION_US_CA, 52) && !srp_espnow_channel_ok(SRP_REGION_US_CA, 100));
    CHECK(srp_espnow_channel_ok(SRP_REGION_LAB, 14) && srp_espnow_channel_ok(SRP_REGION_LAB, 52));
    CHECK(!srp_espnow_channel_ok(SRP_REGION_LAB, 0) && !srp_espnow_channel_ok(SRP_REGION_LAB, 15));
}

static void test_filter(void)
{
    const uint8_t d[] = {0xA5, 0x01, 0x02, 0x03};
    srp_espnow_config_t c = {.channel = 1};
    CHECK(srp_espnow_filter_match(&c, d, sizeof(d)));                   /* off: everything passes */
    c.filter_len = 2;
    c.filter[0] = 0x11;
    c.filter[1] = 0x22;
    CHECK(srp_espnow_filter_match(&c, d, sizeof(d)));                   /* a stored filter, not switched on */
    c.flags = SRP_ESPNOW_CFG_FILTER;
    CHECK(!srp_espnow_filter_match(&c, d, sizeof(d)));
    c.filter[0] = 0xA5;
    c.filter[1] = 0x01;
    CHECK(srp_espnow_filter_match(&c, d, sizeof(d)));
    CHECK(srp_espnow_filter_match(&c, d, 2));                           /* exactly the filter */
    CHECK(!srp_espnow_filter_match(&c, d, 1));                          /* shorter than the filter */
    c.filter[1] = 0x02;
    CHECK(!srp_espnow_filter_match(&c, d, sizeof(d)));
    c.filter_len = 0;                                                   /* an empty prefix matches all */
    CHECK(srp_espnow_filter_match(&c, d, 1));
    CHECK(srp_espnow_filter_match(&c, NULL, 0));
}

/* --- the Tab5's typed calls, against a fake radio_call() --- */
static struct {
    uint8_t type;
    uint8_t req[SRP_MAX_PAYLOAD];
    size_t req_len;
    int calls;
    int rc;
    uint8_t rsp[64];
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

static struct {
    int rx, sent;
    void *rx_ctx, *sent_ctx;
    srp_espnow_rx_t last_rx;
    uint8_t rx_copy[SRP_ESPNOW_DATA_MAX];
    srp_espnow_sent_t last_sent;
} got;

static void on_rx(void *ctx, const srp_espnow_rx_t *rx)
{
    got.rx++;
    got.rx_ctx = ctx;
    got.last_rx = *rx;
    memcpy(got.rx_copy, rx->data, rx->len);
}

static void on_sent(void *ctx, const srp_espnow_sent_t *s)
{
    got.sent++;
    got.sent_ctx = ctx;
    got.last_sent = *s;
}

static void test_calls(void)
{
    const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};
    const uint8_t data[3] = {9, 8, 7};
    int ctx_rx, ctx_sent;
    memset(&fake, 0, sizeof(fake));

    /* config */
    CHECK(radio_espnow_config(6, SRP_ESPNOW_CFG_FILTER, data, 3) == SRP_OK);
    CHECK(fake.type == 0x40 && fake.req_len == 6 && fake.req[0] == 6 && fake.req[1] == 1 && fake.req[2] == 3 &&
          fake.req[3] == 9);
    CHECK(radio_espnow_config(1, 0, NULL, 0) == SRP_OK && fake.req_len == 3);
    int calls = fake.calls;
    g_refused = 0;
    CHECK(radio_espnow_config(1, 0x02, NULL, 0) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_espnow_config(1, 0, data, 9) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_espnow_config(1, 1, NULL, 2) == SRP_ERR_BAD_PAYLOAD);
    CHECK(fake.calls == calls);                     /* nothing went out */
    CHECK(g_refused == 3);                          /* each refusal went through radio_refused_here() */
    g_refused = 0;
    CHECK(radio_espnow_send(NULL, data, 3, NULL) == SRP_ERR_BAD_PAYLOAD && g_refused == 1 && fake.calls == calls);
    fake.rc = SRP_ERR_DENIED;
    CHECK(radio_espnow_config(13, 0, NULL, 0) == SRP_ERR_DENIED);
    fake.rc = SRP_OK;

    /* send */
    uint16_t id = 0;
    fake.rsp[0] = 0x34;
    fake.rsp[1] = 0x12;
    fake.rsp_len = 2;
    CHECK(radio_espnow_send(mac, data, 3, &id) == SRP_OK && id == 0x1234);
    CHECK(fake.type == 0x41 && fake.req_len == 9 && fake.req[0] == 1 && fake.req[5] == 6 && fake.req[6] == 9);
    CHECK(radio_espnow_send(mac, data, 3, NULL) == SRP_OK);
    uint8_t big[251] = {0};
    calls = fake.calls;
    CHECK(radio_espnow_send(mac, big, 250, &id) == SRP_OK && fake.req_len == 256);
    calls = fake.calls;
    CHECK(radio_espnow_send(mac, big, 251, &id) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_espnow_send(mac, big, 0, &id) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_espnow_send(NULL, big, 1, &id) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_espnow_send(mac, NULL, 1, &id) == SRP_ERR_BAD_PAYLOAD);
    CHECK(fake.calls == calls);
    fake.rsp_len = 1;                               /* a reply too short to decode */
    CHECK(radio_espnow_send(mac, data, 3, &id) == SRP_E_REPLY);
    fake.rsp_len = 2;
    fake.rc = SRP_ERR_BUSY;
    id = 0x77;
    CHECK(radio_espnow_send(mac, data, 3, &id) == SRP_ERR_BUSY && id == 0x77);
    fake.rc = SRP_ERR_MODE;
    CHECK(radio_espnow_send(mac, data, 3, &id) == SRP_ERR_MODE);
    fake.rc = SRP_OK;

    /* stat */
    srp_espnow_stat_t st = {.rx = 3, .tx = 4, .channel = 36, .own_mac = {6, 5, 4, 3, 2, 1}};
    fake.rsp_len = srp_espnow_stat_put(fake.rsp, sizeof(fake.rsp), &st);
    srp_espnow_stat_t out;
    CHECK(radio_espnow_stat(&out) == SRP_OK && fake.type == 0x43 && fake.req_len == 0);
    CHECK(out.rx == 3 && out.tx == 4 && out.channel == 36 && out.own_mac[0] == 6);
    CHECK(radio_espnow_stat(NULL) == SRP_ERR_BAD_PAYLOAD);
    fake.rsp_len = 10;
    CHECK(radio_espnow_stat(&out) == SRP_E_REPLY);

    /* events */
    uint8_t pl[SRP_ESPNOW_RX_HDR_LEN + 4];
    srp_espnow_rx_t rx = {.src = {1, 1, 1, 1, 1, 1}, .rssi = -50, .channel = 6, .t_ms = 99, .len = 4, .data = big};
    big[0] = 0xDE;
    big[3] = 0xAD;
    size_t pl_len = srp_espnow_rx_put(pl, sizeof(pl), &rx);
    srp_frame_t ev = {.flags = SRP_F_EVENT, .type = SRP_T_ESPNOW_RX, .len = (uint16_t)pl_len, .payload = pl};
    memset(&got, 0, sizeof(got));
    CHECK(radio_espnow_handle_event(&ev));          /* ours, with no callback set: swallowed */
    CHECK(got.rx == 0);
    radio_espnow_on_rx(on_rx, &ctx_rx);
    radio_espnow_on_sent(on_sent, &ctx_sent);
    CHECK(radio_espnow_handle_event(&ev) && got.rx == 1 && got.rx_ctx == &ctx_rx);
    CHECK(got.last_rx.rssi == -50 && got.last_rx.channel == 6 && got.last_rx.t_ms == 99 && got.last_rx.len == 4);
    CHECK(got.rx_copy[0] == 0xDE && got.rx_copy[3] == 0xAD);
    ev.len = SRP_ESPNOW_RX_HDR_LEN;                 /* no payload: a damaged event is dropped, still ours */
    CHECK(radio_espnow_handle_event(&ev) && got.rx == 1);

    uint8_t sp[SRP_ESPNOW_SENT_LEN];
    srp_espnow_sent_t se = {.send_id = 0x1234, .status = SRP_ESPNOW_SENT_FAILED};
    srp_espnow_sent_put(sp, sizeof(sp), &se);
    srp_frame_t ev2 = {.flags = SRP_F_EVENT, .type = SRP_T_ESPNOW_SEND, .len = 3, .payload = sp};
    CHECK(radio_espnow_handle_event(&ev2) && got.sent == 1 && got.sent_ctx == &ctx_sent);
    CHECK(got.last_sent.send_id == 0x1234 && got.last_sent.status == 1);

    /* not ours: another type, or a reply and not an event */
    srp_frame_t other = {.flags = SRP_F_EVENT, .type = 0x11, .len = 3, .payload = sp};
    CHECK(!radio_espnow_handle_event(&other));
    srp_frame_t rep = {.flags = SRP_F_REPLY, .type = SRP_T_ESPNOW_SEND, .len = 3, .payload = sp};
    CHECK(!radio_espnow_handle_event(&rep) && got.sent == 1);
    radio_espnow_on_rx(NULL, NULL);
    ev.len = (uint16_t)pl_len;
    CHECK(radio_espnow_handle_event(&ev) && got.rx == 1);
}

int main(void)
{
    test_sizes();
    test_config();
    test_send();
    test_sent();
    test_rx();
    test_stat();
    test_channels();
    test_filter();
    test_calls();
    return DONE();
}
