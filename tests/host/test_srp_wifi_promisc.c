/* Sentinel radio protocol, Wi-Fi promiscuous mode: payload codecs and the Tab5's typed calls
 * (sapp_radio/radio_wifi_promisc.c) against a fake radio_call(). */
#include <string.h>
#include "sapp_radio_wifi_promisc.h"
#include "srp_wifi_promisc.h"
#include "t.h"

static void test_sizes(void)
{
    CHECK(SRP_T_WIFI_PROMISC_CONFIG == 0x2A && SRP_T_WIFI_PROMISC_RX == 0x2B &&
          SRP_T_WIFI_PROMISC_STATS == 0x2C);
    CHECK(SRP_WIFI_PROMISC_CONFIG_LEN == 10 && SRP_WIFI_PROMISC_RX_HDR_LEN == 18 &&
          SRP_WIFI_PROMISC_STATS_LEN == 14);
    CHECK(SRP_WIFI_PROMISC_MCS_UNKNOWN == 0xFF && SRP_WIFI_PROMISC_CF_OFF == 0x02 &&
          SRP_WIFI_PROMISC_RX_F_BAD_FCS == 0x01);
    /* the biggest event fits in one frame */
    CHECK(SRP_WIFI_PROMISC_RX_HDR_LEN + SRP_WIFI_PROMISC_SNAP_MAX <= SRP_MAX_PAYLOAD);
}

static void test_config(void)
{
    srp_wifi_promisc_config_t c = {.channel = 149, .secondary = SRP_WIFI_PROMISC_SEC_ABOVE,
                                   .band = SRP_WIFI_PROMISC_BAND_5G,
                                   .filter_mask = SRP_WIFI_PROMISC_F_MGMT | SRP_WIFI_PROMISC_F_DATA,
                                   .snaplen = 512, .flags = SRP_WIFI_PROMISC_CF_HOP, .hop_dwell_ms = 300};
    uint8_t b[SRP_WIFI_PROMISC_CONFIG_LEN + 4];
    CHECK(srp_wifi_promisc_config_put(b, sizeof(b), &c) == SRP_WIFI_PROMISC_CONFIG_LEN);
    /* little-endian, in the order srp_msg.h lists */
    CHECK(b[0] == 149 && b[1] == 1 && b[2] == 2);
    CHECK(b[3] == 0x05 && b[4] == 0x00);        /* filter_mask = MGMT|DATA = 0x0005 */
    CHECK(b[5] == 0x00 && b[6] == 0x02);        /* snaplen 512 */
    CHECK(b[7] == 1);                           /* flags */
    CHECK(b[8] == 0x2C && b[9] == 0x01);        /* hop_dwell_ms 300 */

    srp_wifi_promisc_config_t q;
    memset(&q, 0xAA, sizeof(q));
    CHECK(srp_wifi_promisc_config_get(b, SRP_WIFI_PROMISC_CONFIG_LEN, &q));
    CHECK(q.channel == 149 && q.secondary == 1 && q.band == 2 && q.filter_mask == 0x0005);
    CHECK(q.snaplen == 512 && q.flags == 1 && q.hop_dwell_ms == 300);
    /* a longer payload (a later minor version) is read the same, extra bytes ignored */
    b[10] = 0x77;
    CHECK(srp_wifi_promisc_config_get(b, sizeof(b), &q) && q.channel == 149 && q.snaplen == 512);
    /* too short, either end */
    CHECK(!srp_wifi_promisc_config_get(b, SRP_WIFI_PROMISC_CONFIG_LEN - 1, &q));
    CHECK(!srp_wifi_promisc_config_get(b, 0, &q));
    CHECK(srp_wifi_promisc_config_put(b, SRP_WIFI_PROMISC_CONFIG_LEN - 1, &c) == 0);

    /* the shortest meaningful config: channel only, defaults elsewhere */
    srp_wifi_promisc_config_t z = {.channel = 1};
    CHECK(srp_wifi_promisc_config_put(b, sizeof(b), &z) == SRP_WIFI_PROMISC_CONFIG_LEN);
    CHECK(srp_wifi_promisc_config_get(b, SRP_WIFI_PROMISC_CONFIG_LEN, &q) && q.channel == 1 &&
          q.filter_mask == 0 && q.snaplen == 0 && q.flags == 0 && q.hop_dwell_ms == 0);
    /* every filter bit this protocol names survives the round trip */
    srp_wifi_promisc_config_t all = {.channel = 6, .filter_mask = SRP_WIFI_PROMISC_F_ALL};
    CHECK(srp_wifi_promisc_config_put(b, sizeof(b), &all) == SRP_WIFI_PROMISC_CONFIG_LEN);
    CHECK(srp_wifi_promisc_config_get(b, SRP_WIFI_PROMISC_CONFIG_LEN, &q) && q.filter_mask == 0x7F);
    /* the off switch and hop bit coexist in the flags byte */
    srp_wifi_promisc_config_t off = {.channel = 6, .flags = SRP_WIFI_PROMISC_CF_OFF | SRP_WIFI_PROMISC_CF_HOP};
    CHECK(srp_wifi_promisc_config_put(b, sizeof(b), &off) == SRP_WIFI_PROMISC_CONFIG_LEN && b[7] == 0x03);
    CHECK(srp_wifi_promisc_config_get(b, SRP_WIFI_PROMISC_CONFIG_LEN, &q) && q.flags == 0x03);
}

static void test_rx(void)
{
    uint8_t frame[SRP_WIFI_PROMISC_SNAP_MAX + 4];
    for (size_t i = 0; i < sizeof(frame); i++) {
        frame[i] = (uint8_t)(i * 7u + 3u);
    }
    srp_wifi_promisc_rx_t r = {.timestamp_us = 0xFEDCBA98u, .rssi = -73, .noise_floor = -96,
                               .channel = 36, .secondary = SRP_WIFI_PROMISC_SEC_BELOW, .rate = 11,
                               .sig_mode = 4, .mcs = SRP_WIFI_PROMISC_MCS_UNKNOWN, .bandwidth = 1,
                               .pkt_type = SRP_WIFI_PROMISC_PKT_DATA,
                               .flags = SRP_WIFI_PROMISC_RX_F_BAD_FCS, .orig_len = 1200, .cap_len = 128,
                               .bytes = frame};
    uint8_t b[SRP_WIFI_PROMISC_RX_HDR_LEN + SRP_WIFI_PROMISC_SNAP_MAX + 4];
    CHECK(srp_wifi_promisc_rx_put(b, sizeof(b), &r) == SRP_WIFI_PROMISC_RX_HDR_LEN + 128);
    CHECK(b[0] == 0x98 && b[1] == 0xBA && b[2] == 0xDC && b[3] == 0xFE);
    CHECK(b[4] == (uint8_t)-73 && b[5] == (uint8_t)-96 && b[6] == 36 && b[7] == 2);
    CHECK(b[8] == 11 && b[9] == 4 && b[10] == 0xFF && b[11] == 1 && b[12] == 2 && b[13] == 1);
    CHECK(b[14] == 0xB0 && b[15] == 0x04);      /* orig_len 1200 */
    CHECK(b[16] == 128 && b[17] == 0);          /* cap_len 128 */
    CHECK(memcmp(b + SRP_WIFI_PROMISC_RX_HDR_LEN, frame, 128) == 0);

    srp_wifi_promisc_rx_t g;
    memset(&g, 0, sizeof(g));
    CHECK(srp_wifi_promisc_rx_get(b, SRP_WIFI_PROMISC_RX_HDR_LEN + 128, &g));
    CHECK(g.timestamp_us == 0xFEDCBA98u && g.rssi == -73 && g.noise_floor == -96 && g.channel == 36);
    CHECK(g.secondary == 2 && g.rate == 11 && g.sig_mode == 4 && g.mcs == 0xFF && g.bandwidth == 1);
    CHECK(g.pkt_type == 2 && g.flags == SRP_WIFI_PROMISC_RX_F_BAD_FCS && g.orig_len == 1200 && g.cap_len == 128);
    CHECK(g.bytes == b + SRP_WIFI_PROMISC_RX_HDR_LEN && memcmp(g.bytes, frame, 128) == 0);
    /* extra bytes at the end are ignored */
    CHECK(srp_wifi_promisc_rx_get(b, SRP_WIFI_PROMISC_RX_HDR_LEN + 128 + 3, &g) && g.cap_len == 128);

    /* the shortest frame, and the hard cap */
    r.cap_len = 1;
    CHECK(srp_wifi_promisc_rx_put(b, sizeof(b), &r) == SRP_WIFI_PROMISC_RX_HDR_LEN + 1);
    CHECK(srp_wifi_promisc_rx_get(b, SRP_WIFI_PROMISC_RX_HDR_LEN + 1, &g) && g.cap_len == 1 &&
          g.bytes[0] == frame[0]);
    r.orig_len = SRP_WIFI_PROMISC_SNAP_MAX;     /* a full-length frame, all of it kept */
    r.cap_len = SRP_WIFI_PROMISC_SNAP_MAX;
    CHECK(srp_wifi_promisc_rx_put(b, sizeof(b), &r) == SRP_WIFI_PROMISC_RX_HDR_LEN + SRP_WIFI_PROMISC_SNAP_MAX);
    CHECK(srp_wifi_promisc_rx_get(b, SRP_WIFI_PROMISC_RX_HDR_LEN + SRP_WIFI_PROMISC_SNAP_MAX, &g) &&
          g.cap_len == SRP_WIFI_PROMISC_SNAP_MAX);
    CHECK(g.bytes[SRP_WIFI_PROMISC_SNAP_MAX - 1] == frame[SRP_WIFI_PROMISC_SNAP_MAX - 1]);

    /* put refuses 0 bytes, over the hard cap, cap_len past orig_len, no pointer, and no room */
    r.cap_len = 0;
    CHECK(srp_wifi_promisc_rx_put(b, sizeof(b), &r) == 0);
    r.cap_len = SRP_WIFI_PROMISC_SNAP_MAX + 1;
    CHECK(srp_wifi_promisc_rx_put(b, sizeof(b), &r) == 0);
    r.orig_len = 100;
    r.cap_len = 101;                            /* more captured than the frame is long */
    CHECK(srp_wifi_promisc_rx_put(b, sizeof(b), &r) == 0);
    r.orig_len = 1200;
    r.cap_len = 128;
    CHECK(srp_wifi_promisc_rx_put(b, SRP_WIFI_PROMISC_RX_HDR_LEN + 127, &r) == 0);
    r.bytes = NULL;
    CHECK(srp_wifi_promisc_rx_put(b, sizeof(b), &r) == 0);

    /* get refuses the header alone, a truncated frame, 0 cap_len and an over-cap cap_len */
    r.bytes = frame;
    r.cap_len = 128;
    srp_wifi_promisc_rx_put(b, sizeof(b), &r);
    CHECK(!srp_wifi_promisc_rx_get(b, SRP_WIFI_PROMISC_RX_HDR_LEN - 1, &g));
    CHECK(!srp_wifi_promisc_rx_get(b, SRP_WIFI_PROMISC_RX_HDR_LEN + 127, &g));
    CHECK(!srp_wifi_promisc_rx_get(b, 0, &g));
    b[16] = 0; b[17] = 0;                       /* cap_len 0 */
    CHECK(!srp_wifi_promisc_rx_get(b, sizeof(b), &g));
    srp_put16(b + 16, SRP_WIFI_PROMISC_SNAP_MAX + 1);
    CHECK(!srp_wifi_promisc_rx_get(b, sizeof(b), &g));
    srp_put16(b + 14, 1200);                    /* orig_len 1200 */
    srp_put16(b + 16, 1300);                    /* cap_len 1300 > orig_len: refused */
    CHECK(!srp_wifi_promisc_rx_get(b, sizeof(b), &g));
}

static void test_stats(void)
{
    srp_wifi_promisc_stats_t s = {.rx_frames = 0x01020304u, .rx_dropped = 5, .filtered = 6,
                                  .channel = 11, .receiving = 1};
    uint8_t b[SRP_WIFI_PROMISC_STATS_LEN + 2];
    CHECK(srp_wifi_promisc_stats_put(b, sizeof(b), &s) == SRP_WIFI_PROMISC_STATS_LEN);
    CHECK(b[0] == 4 && b[1] == 3 && b[2] == 2 && b[3] == 1 && b[4] == 5 && b[8] == 6);
    CHECK(b[12] == 11 && b[13] == 1);
    srp_wifi_promisc_stats_t q;
    CHECK(srp_wifi_promisc_stats_get(b, sizeof(b), &q));
    CHECK(q.rx_frames == 0x01020304u && q.rx_dropped == 5 && q.filtered == 6 && q.channel == 11 &&
          q.receiving == 1);
    CHECK(!srp_wifi_promisc_stats_get(b, SRP_WIFI_PROMISC_STATS_LEN - 1, &q));
    CHECK(srp_wifi_promisc_stats_put(b, SRP_WIFI_PROMISC_STATS_LEN - 1, &s) == 0);
}

static void test_channels(void)
{
    static const uint8_t us5[] = {36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120,
                                  124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165, 173, 177};
    for (unsigned ch = 0; ch < 256; ch++) {
        bool want = (ch >= 1 && ch <= 11);
        for (size_t i = 0; i < sizeof(us5); i++) {
            want = want || ch == us5[i];
        }
        CHECK(srp_wifi_promisc_channel_ok((uint8_t)ch) == want);
    }
    /* 2.4 GHz 12-14 and 5 GHz 169 are refused (the US country); non-Wi-Fi numbers too */
    CHECK(!srp_wifi_promisc_channel_ok(0) && !srp_wifi_promisc_channel_ok(12) &&
          !srp_wifi_promisc_channel_ok(13) && !srp_wifi_promisc_channel_ok(14) &&
          !srp_wifi_promisc_channel_ok(35) && !srp_wifi_promisc_channel_ok(37) &&
          !srp_wifi_promisc_channel_ok(169) && !srp_wifi_promisc_channel_ok(178));
    CHECK(srp_wifi_promisc_channel_ok(1) && srp_wifi_promisc_channel_ok(11) &&
          srp_wifi_promisc_channel_ok(36) && srp_wifi_promisc_channel_ok(100) &&
          srp_wifi_promisc_channel_ok(165) && srp_wifi_promisc_channel_ok(177));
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
    int frames;
    void *ctx;
    srp_wifi_promisc_rx_t last;
    uint8_t copy[SRP_WIFI_PROMISC_SNAP_MAX];
} got;

static void on_frame(void *ctx, const srp_wifi_promisc_rx_t *f)
{
    got.frames++;
    got.ctx = ctx;
    got.last = *f;
    memcpy(got.copy, f->bytes, f->cap_len);
}

static void test_calls(void)
{
    int ctx;
    memset(&fake, 0, sizeof(fake));
    g_refused = 0;

    /* config: a good request goes out, the reply is decoded */
    srp_wifi_promisc_config_t want = {.channel = 6, .filter_mask = SRP_WIFI_PROMISC_F_MGMT,
                                      .snaplen = 512};
    srp_wifi_promisc_config_t applied = {.channel = 6, .filter_mask = SRP_WIFI_PROMISC_F_MGMT,
                                         .snaplen = 512};
    fake.rsp_len = srp_wifi_promisc_config_put(fake.rsp, sizeof(fake.rsp), &applied);
    srp_wifi_promisc_config_t out;
    CHECK(radio_wifi_promisc_config(&want, &out) == SRP_OK);
    CHECK(fake.type == 0x2A && fake.req_len == SRP_WIFI_PROMISC_CONFIG_LEN && fake.req[0] == 6);
    CHECK(out.channel == 6 && out.filter_mask == SRP_WIFI_PROMISC_F_MGMT && out.snaplen == 512);
    CHECK(radio_wifi_promisc_config(&want, NULL) == SRP_OK);

    /* refused on this side: bad channel, bad band, bad secondary, NULL — nothing goes out */
    int calls = fake.calls;
    g_refused = 0;
    srp_wifi_promisc_config_t bad_ch = want;
    bad_ch.channel = 15;
    CHECK(radio_wifi_promisc_config(&bad_ch, NULL) == SRP_ERR_BAD_PAYLOAD);
    srp_wifi_promisc_config_t bad_band = want;
    bad_band.band = 3;
    CHECK(radio_wifi_promisc_config(&bad_band, NULL) == SRP_ERR_BAD_PAYLOAD);
    srp_wifi_promisc_config_t bad_sec = want;
    bad_sec.secondary = 3;
    CHECK(radio_wifi_promisc_config(&bad_sec, NULL) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_wifi_promisc_config(NULL, NULL) == SRP_ERR_BAD_PAYLOAD);
    CHECK(fake.calls == calls && g_refused == 4);

    /* the C5's own error is passed through */
    fake.rc = SRP_ERR_MODE;
    CHECK(radio_wifi_promisc_config(&want, NULL) == SRP_ERR_MODE);
    fake.rc = SRP_OK;
    /* a reply too short to decode */
    fake.rsp_len = SRP_WIFI_PROMISC_CONFIG_LEN - 1;
    CHECK(radio_wifi_promisc_config(&want, &out) == SRP_E_REPLY);

    /* stats */
    srp_wifi_promisc_stats_t st = {.rx_frames = 9, .rx_dropped = 2, .channel = 6, .receiving = 1};
    fake.rsp_len = srp_wifi_promisc_stats_put(fake.rsp, sizeof(fake.rsp), &st);
    srp_wifi_promisc_stats_t sout;
    CHECK(radio_wifi_promisc_stats(&sout) == SRP_OK && fake.type == 0x2C && fake.req_len == 0);
    CHECK(sout.rx_frames == 9 && sout.rx_dropped == 2 && sout.channel == 6 && sout.receiving == 1);
    CHECK(radio_wifi_promisc_stats(NULL) == SRP_ERR_BAD_PAYLOAD);
    fake.rsp_len = 4;
    CHECK(radio_wifi_promisc_stats(&sout) == SRP_E_REPLY);

    /* events */
    uint8_t frame[64];
    for (size_t i = 0; i < sizeof(frame); i++) {
        frame[i] = (uint8_t)(0x80 + i);
    }
    uint8_t pl[SRP_WIFI_PROMISC_RX_HDR_LEN + 64];
    srp_wifi_promisc_rx_t rx = {.timestamp_us = 42, .rssi = -40, .noise_floor = -95, .channel = 6,
                                .rate = 4, .sig_mode = 1, .pkt_type = SRP_WIFI_PROMISC_PKT_MGMT,
                                .orig_len = 64, .cap_len = 64, .bytes = frame};
    size_t pl_len = srp_wifi_promisc_rx_put(pl, sizeof(pl), &rx);
    srp_frame_t ev = {.flags = SRP_F_EVENT, .type = SRP_T_WIFI_PROMISC_RX, .len = (uint16_t)pl_len,
                      .payload = pl};
    memset(&got, 0, sizeof(got));
    CHECK(radio_wifi_promisc_handle_event(&ev));        /* ours, no callback set: swallowed */
    CHECK(got.frames == 0);
    radio_wifi_promisc_on_frame(on_frame, &ctx);
    CHECK(radio_wifi_promisc_handle_event(&ev) && got.frames == 1 && got.ctx == &ctx);
    CHECK(got.last.channel == 6 && got.last.rssi == -40 && got.last.cap_len == 64);
    CHECK(got.copy[0] == 0x80 && got.copy[63] == (uint8_t)(0x80 + 63));
    /* a damaged event (header only) is dropped, still ours */
    ev.len = SRP_WIFI_PROMISC_RX_HDR_LEN;
    CHECK(radio_wifi_promisc_handle_event(&ev) && got.frames == 1);
    /* not ours: another type, or a reply and not an event */
    srp_frame_t other = {.flags = SRP_F_EVENT, .type = 0x2A, .len = (uint16_t)pl_len, .payload = pl};
    CHECK(!radio_wifi_promisc_handle_event(&other));
    srp_frame_t rep = {.flags = SRP_F_REPLY, .type = SRP_T_WIFI_PROMISC_RX, .len = (uint16_t)pl_len,
                       .payload = pl};
    CHECK(!radio_wifi_promisc_handle_event(&rep));
    /* dropping the callback again */
    radio_wifi_promisc_on_frame(NULL, NULL);
    ev.len = (uint16_t)pl_len;
    CHECK(radio_wifi_promisc_handle_event(&ev) && got.frames == 1);
}

int main(void)
{
    test_sizes();
    test_config();
    test_rx();
    test_stats();
    test_channels();
    test_calls();
    return DONE();
}
