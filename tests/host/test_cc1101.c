/* CC1101 module: payload codecs, register math against the datasheet's values, transmit rules. */
#include <string.h>
#include "srp.h"
#include "srp_msg.h"
#include "srp_cc1101.h"
#include "t.h"

static srp_cc_cfg_t cfg_433(void)
{
    srp_cc_cfg_t c = {
        .freq_hz = 433920000,
        .mod = SRP_CC_GFSK,
        .rate_bps = 4800,
        .dev_hz = 25400,
        .rxbw_hz = 58000,
        .sync_mode = SRP_CC_SYNC_16_16,
        .sync_word = 0xD391,
        .len_mode = SRP_CC_LEN_VARIABLE,
        .pkt_len = 61,
        .flags = SRP_CC_F_CRC,
        .preamble = 4,
        .tx_dbm = -30,
    };
    return c;
}

static void test_codecs(void)
{
    uint8_t buf[SRP_MAX_PAYLOAD];
    srp_cc_cfg_t c = cfg_433(), c2;
    CHECK(srp_cc_cfg_put(buf, sizeof(buf), &c) == SRP_CC_CFG_LEN);
    CHECK(srp_cc_cfg_get(buf, SRP_CC_CFG_LEN, &c2));
    CHECK(memcmp(&c, &c2, sizeof(c)) == 0);
    CHECK(!srp_cc_cfg_get(buf, SRP_CC_CFG_LEN - 1, &c2));
    CHECK(srp_cc_cfg_put(buf, SRP_CC_CFG_LEN - 1, &c) == 0);
    CHECK(buf[25] == (uint8_t)-30);

    srp_cc_info_t i = {0x00, 0x14, SRP_T_CC_PULSES, 13, 433920000, 425000000, 450500000, 7, 8, 9}, i2;
    CHECK(srp_cc_info_put(buf, sizeof(buf), &i) == SRP_CC_INFO_LEN);
    CHECK(srp_cc_info_get(buf, SRP_CC_INFO_LEN, &i2) && memcmp(&i, &i2, sizeof(i)) == 0);
    CHECK(!srp_cc_info_get(buf, SRP_CC_INFO_LEN - 1, &i2));

    srp_cc_sweep_t s = {425000000, 25000, 1001, 400, 58000, 0}, s2;
    CHECK(srp_cc_sweep_put(buf, sizeof(buf), &s) == SRP_CC_SWEEP_LEN);
    CHECK(srp_cc_sweep_get(buf, SRP_CC_SWEEP_LEN, &s2) && memcmp(&s, &s2, sizeof(s)) == 0);

    srp_cc_pulses_req_t pr = {433920000, 270000, -180, 40, 12000, 20}, pr2;
    CHECK(srp_cc_pulses_req_put(buf, sizeof(buf), &pr) == SRP_CC_PULSES_REQ_LEN);
    CHECK(srp_cc_pulses_req_get(buf, SRP_CC_PULSES_REQ_LEN, &pr2) && memcmp(&pr, &pr2, sizeof(pr)) == 0);

    srp_cc_rssi_req_t rr = {433920000, 0, 20, 10}, rr2;
    CHECK(srp_cc_rssi_req_put(buf, sizeof(buf), &rr) == SRP_CC_RSSI_REQ_LEN);
    CHECK(srp_cc_rssi_req_get(buf, SRP_CC_RSSI_REQ_LEN, &rr2) && memcmp(&rr, &rr2, sizeof(rr)) == 0);

    srp_cc_txdone_t d = {3, 20, 147}, d2;
    CHECK(srp_cc_txdone_put(buf, sizeof(buf), &d) == SRP_CC_TXDONE_LEN);
    CHECK(srp_cc_txdone_get(buf, SRP_CC_TXDONE_LEN, &d2) && memcmp(&d, &d2, sizeof(d)) == 0);
}

static void test_events(void)
{
    uint8_t buf[SRP_MAX_PAYLOAD];
    int16_t pts[SRP_CC_ROW_MAX];
    for (int k = 0; k < (int)SRP_CC_ROW_MAX; k++) {
        pts[k] = (int16_t)(-260 + k % 200);
    }
    srp_cc_row_t r = {.sweep = 5, .start_hz = 425000000, .step_hz = 25000, .total = 1001, .first = 1000, .n = 1};
    CHECK(srp_cc_row_put(buf, sizeof(buf), &r, pts) == SRP_CC_ROW_HDR + 2);
    r.first = 0;
    r.n = SRP_CC_ROW_MAX;
    size_t n = srp_cc_row_put(buf, sizeof(buf), &r, pts);
    CHECK(n == SRP_CC_ROW_HDR + 2 * SRP_CC_ROW_MAX && n <= SRP_MAX_PAYLOAD);
    srp_cc_row_t g;
    CHECK(srp_cc_row_get(buf, n, &g) && g.n == SRP_CC_ROW_MAX && g.total == 1001 && g.sweep == 5);
    CHECK(srp_cc_row_dbm_x2(&g, 0) == -260 && srp_cc_row_dbm_x2(&g, 999) == pts[999]);
    CHECK(!srp_cc_row_get(buf, n - 1, &g));
    buf[10] = 10;               /* total below first + n */
    buf[11] = 0;
    CHECK(!srp_cc_row_get(buf, n, &g));
    r.n = SRP_CC_ROW_MAX + 1;
    CHECK(srp_cc_row_put(buf, sizeof(buf), &r, pts) == 0);

    uint8_t data[SRP_CC_PKT_MAX];
    for (int k = 0; k < (int)sizeof(data); k++) {
        data[k] = (uint8_t)(k * 7);
    }
    srp_cc_packet_t p = {123456, -150, 3, 1, SRP_CC_PKT_MAX, data}, pg;
    n = srp_cc_packet_put(buf, sizeof(buf), &p);
    CHECK(n == SRP_CC_PACKET_HDR + SRP_CC_PKT_MAX);
    CHECK(srp_cc_packet_get(buf, n, &pg) && pg.len == SRP_CC_PKT_MAX && pg.rssi_x2 == -150 && pg.crc_ok == 1);
    CHECK(memcmp(pg.data, data, SRP_CC_PKT_MAX) == 0);
    CHECK(!srp_cc_packet_get(buf, n - 1, &pg));

    uint16_t us[SRP_CC_PULSES_MAX];
    for (int k = 0; k < (int)SRP_CC_PULSES_MAX; k++) {
        us[k] = (uint16_t)(k & 1 ? 1500 : 500);
    }
    srp_cc_pulses_t pu = {9, 433920000, -120, SRP_CC_PULSES_MAX, NULL}, pug;
    n = srp_cc_pulses_put(buf, sizeof(buf), &pu, us);
    CHECK(n == SRP_CC_PULSES_HDR + 2 * SRP_CC_PULSES_MAX && n <= SRP_MAX_PAYLOAD);
    CHECK(srp_cc_pulses_get(buf, n, &pug) && pug.n == SRP_CC_PULSES_MAX && srp_cc_pulse_us(&pug, 1) == 1500);
    CHECK(!srp_cc_pulses_get(buf, n - 2, &pug));

    srp_cc_rssi_t rs = {1, 433920000, 20, 3, NULL}, rsg;
    int16_t lv[3] = {-200, -199, -50};
    n = srp_cc_rssi_put(buf, sizeof(buf), &rs, lv);
    CHECK(n == SRP_CC_RSSI_HDR + 6);
    CHECK(srp_cc_rssi_get(buf, n, &rsg) && rsg.n == 3 && srp_cc_rssi_dbm_x2(&rsg, 2) == -50);
    rs.n = SRP_CC_RSSI_MAX + 1;
    CHECK(srp_cc_rssi_put(buf, sizeof(buf), &rs, lv) == 0);

    srp_cc_tx_t t = {3, 100, 5, (const uint8_t *)"hello"}, tg;
    n = srp_cc_tx_put(buf, sizeof(buf), &t);
    CHECK(n == SRP_CC_TX_HDR + 5);
    CHECK(srp_cc_tx_get(buf, n, &tg) && tg.repeat == 3 && tg.gap_ms == 100 && tg.len == 5 && !memcmp(tg.data, "hello", 5));
    CHECK(!srp_cc_tx_get(buf, n - 1, &tg));
    srp_put16(buf + 4, SRP_CC_PKT_MAX + 1);
    CHECK(!srp_cc_tx_get(buf, sizeof(buf), &tg));
}

static void test_registers(void)
{
    /* The datasheet's 433.92 MHz example word, and back */
    CHECK(srp_cc_freq_word(433920000) == 0x10B071u);
    uint32_t f = srp_cc_freq_hz(0x10B071u);
    CHECK(f > 433919000 && f < 433921000);
    CHECK(srp_cc_freq_word(315000000) == 0x0C1D8Au);

    uint32_t bw;
    CHECK(srp_cc_rxbw_bits(58000, &bw) == 0xF0 && bw == 58035);
    CHECK(srp_cc_rxbw_bits(100000, &bw) == 0xC0 && bw == 101562);
    CHECK(srp_cc_rxbw_bits(203125, &bw) == 0x80 && bw == 203125);
    CHECK(srp_cc_rxbw_bits(812500, &bw) == 0x00 && bw == 812500);
    CHECK(srp_cc_rxbw_bits(10, &bw) == 0xF0);       /* narrower than offered: the narrowest */

    CHECK(srp_cc_rssi_x2(0x80) == -276);            /* -138 dBm */
    CHECK(srp_cc_rssi_x2(0x00) == -148);            /* -74 dBm */
    CHECK(srp_cc_rssi_x2(0x7F) == -21);

    srp_cc_cfg_t c = cfg_433(), a;
    srp_cc_regs_t r;
    CHECK(srp_cc_build(&c, SRP_CC_JOB_PACKETS, &r, &a) == NULL);
    CHECK(r.r[0x0D] == 0x10 && r.r[0x0E] == 0xB0 && r.r[0x0F] == 0x71);
    CHECK(r.r[0x10] == 0xF7 && r.r[0x11] == 0x83);  /* 58 kHz, 4.8 kBaud (SmartRF's values) */
    CHECK(a.rate_bps >= 4795 && a.rate_bps <= 4800);
    CHECK(r.r[0x15] == 0x40 && a.dev_hz == 25391);  /* 25.4 kHz */
    CHECK(r.r[0x12] == 0x12);                       /* GFSK, 16/16 sync */
    CHECK(r.r[0x13] == 0x22);                       /* 4 preamble bytes */
    CHECK(r.r[0x08] == 0x05);                       /* CRC, variable length */
    CHECK(r.r[0x06] == 61 && r.r[0x04] == 0xD3 && r.r[0x05] == 0x91);
    CHECK(r.r[0x02] == 0x06 && r.patable[0] == 0x12 && r.r[0x22] == 0x10);

    c.rate_bps = 38400;
    CHECK(srp_cc_build(&c, SRP_CC_JOB_PACKETS, &r, &a) == NULL);
    CHECK((r.r[0x10] & 0x0F) == 0x0A && r.r[0x11] == 0x83);
    c.rate_bps = 250000;
    c.rxbw_hz = 541000;
    CHECK(srp_cc_build(&c, SRP_CC_JOB_PACKETS, &r, &a) == NULL);
    CHECK((r.r[0x10] & 0x0F) == 0x0D && r.r[0x11] == 0x3B && r.r[0x0B] == 0x0C && r.r[0x2C] == 0x88);

    /* OOK pulse capture: async serial on GDO0, PA index 1 */
    c = cfg_433();
    c.mod = SRP_CC_OOK;
    c.tx_dbm = 10;
    CHECK(srp_cc_build(&c, SRP_CC_JOB_PULSES, &r, &a) == NULL);
    CHECK(r.r[0x02] == 0x0D && (r.r[0x08] & 0x30) == 0x30 && r.r[0x15] == 0 && a.dev_hz == 0);
    CHECK(r.patable[0] == 0x00 && r.patable[1] == 0xC0 && r.r[0x22] == 0x11 && r.r[0x1B] == 0x03);

    /* long packets: infinite length, PKTLEN = length mod 256 */
    c = cfg_433();
    c.len_mode = SRP_CC_LEN_FIXED;
    c.pkt_len = 320;
    CHECK(srp_cc_build(&c, SRP_CC_JOB_PACKETS, &r, NULL) == NULL);
    CHECK((r.r[0x08] & 3) == 2 && r.r[0x06] == 64);

    /* refusals */
    c = cfg_433();
    c.freq_hz = 500000000;
    CHECK(srp_cc_build(&c, SRP_CC_JOB_PACKETS, &r, NULL) != NULL);
    c = cfg_433();
    c.preamble = 5;
    CHECK(srp_cc_cfg_check(&c) != NULL);
    c = cfg_433();
    c.tx_dbm = 3;
    CHECK(srp_cc_cfg_check(&c) != NULL);
    c = cfg_433();
    c.pkt_len = 300;            /* variable length stops at 255 */
    CHECK(srp_cc_cfg_check(&c) != NULL);
    c = cfg_433();
    c.mod = SRP_CC_OOK;
    c.rate_bps = 300000;
    CHECK(srp_cc_cfg_check(&c) != NULL);
    c = cfg_433();
    c.flags |= SRP_CC_F_FEC;    /* FEC needs fixed length */
    CHECK(srp_cc_cfg_check(&c) != NULL);
    CHECK(srp_cc_freq_ok(403000000) && !srp_cc_freq_ok(380000000) && srp_cc_freq_ok(915000000));
}

static void test_air_and_rules(void)
{
    srp_cc_cfg_t c = cfg_433();
    /* (4 preamble + 2 sync + 1 length + 20 + 2 CRC) * 8 = 232 bits at 4800 */
    CHECK(srp_cc_air_ms(&c, 20) == 49);
    c.flags |= SRP_CC_F_MANCHESTER;
    CHECK(srp_cc_air_ms(&c, 20) == 97);

    char why[64];
    srp_cc_duty_t d = {0};
    c = cfg_433();
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 0, why, sizeof(why)) == NULL);
    c.freq_hz = 434900000;
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 0, why, sizeof(why)) != NULL);
    c = cfg_433();
    c.tx_dbm = -20;
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 0, why, sizeof(why)) != NULL);
    c = cfg_433();
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 1001, &d, 0, why, sizeof(why)) != NULL);
    CHECK(srp_cc_tx_check(SRP_REGION_NONE, &c, 100, &d, 0, why, sizeof(why)) != NULL);

    srp_cc_duty_note(&d, 100, 100);
    const char *w = srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 5000, why, sizeof(why));
    CHECK(w == why && strstr(why, "wait 6 s") != NULL);
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 10100, why, sizeof(why)) == NULL);
    srp_cc_duty_note(&d, 20000, 500);           /* 500 ms: 15 s of quiet */
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 34000, why, sizeof(why)) != NULL);
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 35000, why, sizeof(why)) == NULL);
    /* the C5's clock wraps after 49 days */
    srp_cc_duty_note(&d, 0xFFFFFF00u, 100);
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 0x00000100u, why, sizeof(why)) != NULL);
    CHECK(srp_cc_tx_check(SRP_REGION_US_CA, &c, 100, &d, 0xFFFFFF00u + 10000u, why, sizeof(why)) == NULL);

    /* Licensed Laboratory: any band of the chip, any power, no timing */
    c.freq_hz = 315000000;
    c.tx_dbm = 10;
    CHECK(srp_cc_tx_check(SRP_REGION_LAB, &c, 5000, &d, 0, why, sizeof(why)) == NULL);
    c.freq_hz = 500000000;
    CHECK(srp_cc_tx_check(SRP_REGION_LAB, &c, 100, &d, 0, why, sizeof(why)) != NULL);
}

int main(void)
{
    test_codecs();
    test_events();
    test_registers();
    test_air_and_rules();
    return DONE();
}
