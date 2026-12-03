/* Sentinel radio protocol, raw IEEE 802.15.4 mode: payload codecs and the FCS. */
#include <string.h>
#include "srp_154.h"
#include "t.h"

static void test_fcs(void)
{
    /* the CRC-16/KERMIT check value */
    CHECK(srp_154_fcs((const uint8_t *)"123456789", 9) == 0x2189);
    CHECK(srp_154_fcs(NULL, 0) == 0);

    /* a Zigbee beacon request (MAC command 0x07, broadcast), sequence number 0x5a */
    const uint8_t req[] = {0x03, 0x08, 0x5a, 0xff, 0xff, 0xff, 0xff, 0x07};
    uint16_t fcs = srp_154_fcs(req, sizeof(req));
    CHECK(fcs == 0x4057);

    /* on air the FCS follows low byte first; a receiver that runs the CRC over frame + FCS
     * gets zero, which is how a good frame is told from a damaged one */
    uint8_t onair[sizeof(req) + 2];
    memcpy(onair, req, sizeof(req));
    onair[sizeof(req)] = (uint8_t)fcs;
    onair[sizeof(req) + 1] = (uint8_t)(fcs >> 8);
    CHECK(onair[8] == 0x57 && onair[9] == 0x40);
    CHECK(srp_154_fcs(onair, sizeof(onair)) == 0);
    onair[3] ^= 0x01;
    CHECK(srp_154_fcs(onair, sizeof(onair)) != 0);

    /* an acknowledgment, sequence number 1 */
    const uint8_t ack[] = {0x02, 0x00, 0x01};
    CHECK(srp_154_fcs(ack, sizeof(ack)) == 0xa431);
    /* the longest frame the radio takes: 125 bytes plus the FCS */
    uint8_t big[125];
    for (size_t i = 0; i < sizeof(big); i++) {
        big[i] = (uint8_t)(i * 7u + 3u);
    }
    uint16_t f = srp_154_fcs(big, sizeof(big));
    uint8_t big2[127];
    memcpy(big2, big, sizeof(big));
    big2[125] = (uint8_t)f;
    big2[126] = (uint8_t)(f >> 8);
    CHECK(srp_154_fcs(big2, sizeof(big2)) == 0);
}

static void test_mask(void)
{
    CHECK(!srp_154_mask_ok(0));
    CHECK(srp_154_mask_ok(1u << 11));
    CHECK(srp_154_mask_ok(1u << 26));
    CHECK(srp_154_mask_ok(0x07FFF800u));            /* 11-26 */
    CHECK(!srp_154_mask_ok(1u << 10));
    CHECK(!srp_154_mask_ok(1u << 27));
    CHECK(!srp_154_mask_ok(1u << 0));
    CHECK(!srp_154_mask_ok(0x07FFF800u | 1u));
    CHECK(!srp_154_mask_ok(0x80000000u));
    CHECK(!srp_154_mask_ok(0xFFFFFFFFu));
}

static void test_config(void)
{
    srp_154_config_t c = {.channel = 25, .tx_dbm = -12, .flags = SRP_154_CFG_BAD_FCS, .reserved = 0,
                          .pan_id = 0xBEEF, .short_addr = 0x1234};
    uint8_t b[SRP_154_CONFIG_LEN + 4];
    CHECK(srp_154_config_put(b, sizeof(b), &c) == SRP_154_CONFIG_LEN);
    /* little-endian, in the order srp_msg.h lists */
    CHECK(b[0] == 25 && b[1] == 0xF4 && b[2] == 1 && b[3] == 0);
    CHECK(b[4] == 0xEF && b[5] == 0xBE && b[6] == 0x34 && b[7] == 0x12);

    srp_154_config_t q;
    memset(&q, 0xAA, sizeof(q));
    CHECK(srp_154_config_get(b, SRP_154_CONFIG_LEN, &q));
    CHECK(q.channel == 25 && q.tx_dbm == -12 && q.flags == 1 && q.pan_id == 0xBEEF && q.short_addr == 0x1234);
    /* a longer payload (a later minor version) is read the same */
    b[8] = 0x77;
    CHECK(srp_154_config_get(b, sizeof(b), &q) && q.pan_id == 0xBEEF);
    CHECK(!srp_154_config_get(b, SRP_154_CONFIG_LEN - 1, &q));
    CHECK(!srp_154_config_get(b, 0, &q));

    CHECK(srp_154_config_put(b, SRP_154_CONFIG_LEN - 1, &c) == 0);
}

static void test_frame(void)
{
    uint8_t psdu[SRP_154_PSDU_MAX];
    for (size_t i = 0; i < sizeof(psdu); i++) {
        psdu[i] = (uint8_t)(i * 5u + 1u);
    }
    srp_154_frame_t f = {.timestamp_us = 0xFEDCBA98u, .rssi = -73, .lqi = 200, .channel = 15,
                         .flags = SRP_154_FRAME_BAD_FCS, .len = 10, .psdu = psdu};
    uint8_t b[SRP_154_FRAME_HDR_LEN + SRP_154_PSDU_MAX + 3];
    CHECK(srp_154_frame_put(b, sizeof(b), &f) == SRP_154_FRAME_HDR_LEN + 10);
    CHECK(b[0] == 0x98 && b[1] == 0xBA && b[2] == 0xDC && b[3] == 0xFE);
    CHECK(b[4] == (uint8_t)-73 && b[5] == 200 && b[6] == 15 && b[7] == 1 && b[8] == 10);
    CHECK(memcmp(b + 9, psdu, 10) == 0);

    srp_154_frame_t g;
    memset(&g, 0, sizeof(g));
    CHECK(srp_154_frame_get(b, SRP_154_FRAME_HDR_LEN + 10, &g));
    CHECK(g.timestamp_us == 0xFEDCBA98u && g.rssi == -73 && g.lqi == 200 && g.channel == 15);
    CHECK(g.flags == 1 && g.len == 10 && g.psdu == b + 9 && memcmp(g.psdu, psdu, 10) == 0);
    /* extra bytes at the end are ignored */
    CHECK(srp_154_frame_get(b, SRP_154_FRAME_HDR_LEN + 10 + 3, &g) && g.len == 10);
    /* too short: the header, or the PSDU it announces */
    CHECK(!srp_154_frame_get(b, SRP_154_FRAME_HDR_LEN - 1, &g));
    CHECK(!srp_154_frame_get(b, SRP_154_FRAME_HDR_LEN + 9, &g));
    CHECK(!srp_154_frame_get(b, 0, &g));

    /* the longest PSDU */
    f.len = SRP_154_PSDU_MAX;
    CHECK(srp_154_frame_put(b, sizeof(b), &f) == SRP_154_FRAME_HDR_LEN + SRP_154_PSDU_MAX);
    CHECK(srp_154_frame_get(b, SRP_154_FRAME_HDR_LEN + SRP_154_PSDU_MAX, &g) && g.len == SRP_154_PSDU_MAX);
    CHECK(g.psdu[126] == psdu[126]);
    CHECK(!srp_154_frame_get(b, SRP_154_FRAME_HDR_LEN + SRP_154_PSDU_MAX - 1, &g));
    /* the shortest */
    f.len = 1;
    CHECK(srp_154_frame_put(b, sizeof(b), &f) == SRP_154_FRAME_HDR_LEN + 1);
    CHECK(srp_154_frame_get(b, SRP_154_FRAME_HDR_LEN + 1, &g) && g.len == 1 && g.psdu[0] == psdu[0]);

    /* put refuses 0 bytes, more than 127, no PSDU, and no room */
    f.len = 0;
    CHECK(srp_154_frame_put(b, sizeof(b), &f) == 0);
    f.len = 128;
    CHECK(srp_154_frame_put(b, sizeof(b), &f) == 0);
    f.len = 10;
    CHECK(srp_154_frame_put(b, SRP_154_FRAME_HDR_LEN + 9, &f) == 0);
    f.psdu = NULL;
    CHECK(srp_154_frame_put(b, sizeof(b), &f) == 0);

    /* get refuses a length of 0 or over 127 even when the bytes are there */
    f.psdu = psdu;
    f.len = 10;
    srp_154_frame_put(b, sizeof(b), &f);
    b[8] = 0;
    CHECK(!srp_154_frame_get(b, sizeof(b), &g));
    b[8] = 128;
    CHECK(!srp_154_frame_get(b, sizeof(b), &g));
    b[8] = 127;
    CHECK(srp_154_frame_get(b, sizeof(b), &g) && g.len == 127);
}

static void test_ed(void)
{
    srp_154_ed_req_t r = {.channel_mask = 0x07FFF800u, .dwell_ms = 1000};
    uint8_t b[SRP_154_ED_REQ_LEN + 2];
    CHECK(srp_154_ed_req_put(b, sizeof(b), &r) == SRP_154_ED_REQ_LEN);
    CHECK(b[0] == 0x00 && b[1] == 0xF8 && b[2] == 0xFF && b[3] == 0x07 && b[4] == 0xE8 && b[5] == 0x03);
    srp_154_ed_req_t q;
    CHECK(srp_154_ed_req_get(b, sizeof(b), &q) && q.channel_mask == r.channel_mask && q.dwell_ms == 1000);
    CHECK(!srp_154_ed_req_get(b, SRP_154_ED_REQ_LEN - 1, &q));
    CHECK(srp_154_ed_req_put(b, SRP_154_ED_REQ_LEN - 1, &r) == 0);

    srp_154_ed_t e;
    memset(&e, 0, sizeof(e));
    e.count = 16;
    for (int i = 0; i < 16; i++) {
        e.channel[i] = (uint8_t)(11 + i);
        e.dbm[i] = (int8_t)(-100 + i * 3);
    }
    uint8_t eb[1 + 2 * 16 + 1];
    CHECK(srp_154_ed_put(eb, sizeof(eb), &e) == 33);
    CHECK(eb[0] == 16 && eb[1] == 11 && eb[2] == (uint8_t)-100 && eb[31] == 26 && eb[32] == (uint8_t)-55);
    srp_154_ed_t g;
    CHECK(srp_154_ed_get(eb, sizeof(eb), &g) && g.count == 16);
    for (int i = 0; i < 16; i++) {
        CHECK(g.channel[i] == 11 + i && g.dbm[i] == -100 + i * 3);
    }
    /* fewer pairs; a read leaves the unused entries zero */
    e.count = 2;
    CHECK(srp_154_ed_put(eb, sizeof(eb), &e) == 5);
    memset(&g, 0x55, sizeof(g));
    CHECK(srp_154_ed_get(eb, 5, &g) && g.count == 2 && g.channel[1] == 12 && g.channel[2] == 0 && g.dbm[2] == 0);
    /* none at all */
    e.count = 0;
    CHECK(srp_154_ed_put(eb, sizeof(eb), &e) == 1);
    CHECK(srp_154_ed_get(eb, 1, &g) && g.count == 0);
    /* limits */
    e.count = 17;
    CHECK(srp_154_ed_put(eb, sizeof(eb), &e) == 0);
    e.count = 16;
    CHECK(srp_154_ed_put(eb, 32, &e) == 0);
    CHECK(!srp_154_ed_get(eb, 0, &g));
    eb[0] = 17;
    CHECK(!srp_154_ed_get(eb, sizeof(eb), &g));
    eb[0] = 16;
    CHECK(!srp_154_ed_get(eb, 32, &g));             /* one byte short of 16 pairs */
    eb[1] = 10;
    CHECK(!srp_154_ed_get(eb, sizeof(eb), &g));     /* channel below 11 */
    eb[1] = 27;
    CHECK(!srp_154_ed_get(eb, sizeof(eb), &g));     /* channel above 26 */
    eb[1] = 26;
    eb[32] = 0;
    CHECK(srp_154_ed_get(eb, sizeof(eb), &g));
    eb[31] = 0;
    CHECK(!srp_154_ed_get(eb, sizeof(eb), &g));     /* a bad channel at the end */
}

static void test_stats(void)
{
    srp_154_stats_t s = {.rx_frames = 0x01020304u, .rx_dropped = 5, .rx_bad_fcs = 6, .tx_frames = 7,
                         .tx_failed = 0xFFFFFFFFu, .channel = 26, .receiving = 1};
    uint8_t b[SRP_154_STATS_LEN + 2];
    CHECK(SRP_154_STATS_LEN == 22);
    CHECK(srp_154_stats_put(b, sizeof(b), &s) == SRP_154_STATS_LEN);
    CHECK(b[0] == 4 && b[1] == 3 && b[2] == 2 && b[3] == 1 && b[4] == 5 && b[8] == 6 && b[12] == 7);
    CHECK(b[16] == 0xFF && b[19] == 0xFF && b[20] == 26 && b[21] == 1);
    srp_154_stats_t q;
    CHECK(srp_154_stats_get(b, sizeof(b), &q));
    CHECK(q.rx_frames == 0x01020304u && q.rx_dropped == 5 && q.rx_bad_fcs == 6 && q.tx_frames == 7);
    CHECK(q.tx_failed == 0xFFFFFFFFu && q.channel == 26 && q.receiving == 1);
    CHECK(!srp_154_stats_get(b, SRP_154_STATS_LEN - 1, &q));
    CHECK(srp_154_stats_put(b, SRP_154_STATS_LEN - 1, &s) == 0);
}

int main(void)
{
    test_fcs();
    test_mask();
    test_config();
    test_frame();
    test_ed();
    test_stats();
    return DONE();
}
