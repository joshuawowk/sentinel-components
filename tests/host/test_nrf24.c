/* nRF24 module: payload codecs, register values against the datasheet, transmit rules. */
#include <string.h>
#include "srp.h"
#include "srp_msg.h"
#include "srp_nrf24.h"
#include "t.h"

static srp_nrf_cfg_t cfg_default(void)
{
    srp_nrf_cfg_t c = {
        .channel = 76,
        .rate = SRP_NRF_2M,
        .tx_dbm = -18,
        .addr_width = 5,
        .addr = {0xE7, 0xE7, 0xE7, 0xE7, 0xE7},
        .crc = 2,
        .payload_len = 32,
        .flags = 0,
        .retries = 3,
        .retry_us = 1000,
        .addr1 = {0xC2, 0xC2, 0xC2, 0xC2, 0xC2},
    };
    return c;
}

static void test_codecs(void)
{
    uint8_t buf[SRP_MAX_PAYLOAD];
    srp_nrf_cfg_t c = cfg_default(), c2;
    c.flags = SRP_NRF_F_AUTOACK | SRP_NRF_F_PIPE1;
    c.addr[0] = 0x11;
    c.addr1[4] = 0x99;
    CHECK(srp_nrf_cfg_put(buf, sizeof(buf), &c) == SRP_NRF_CFG_LEN && SRP_NRF_CFG_LEN == 20);
    CHECK(srp_nrf_cfg_get(buf, SRP_NRF_CFG_LEN, &c2));
    CHECK(memcmp(&c, &c2, sizeof(c)) == 0);
    CHECK(!srp_nrf_cfg_get(buf, SRP_NRF_CFG_LEN - 1, &c2));
    CHECK(srp_nrf_cfg_put(buf, SRP_NRF_CFG_LEN - 1, &c) == 0);
    /* the layout on the wire */
    CHECK(buf[0] == 76 && buf[1] == 1 && buf[2] == (uint8_t)-18 && buf[3] == 5 && buf[4] == 0x11);
    CHECK(buf[9] == 2 && buf[10] == 32 && buf[11] == 0x05 && buf[12] == 3);
    CHECK(buf[13] == 0xE8 && buf[14] == 0x03 && buf[15] == 0xC2 && buf[19] == 0x99);

    srp_nrf_info_t i = {1, 0x0E, SRP_T_NRF_SCAN, 76, 0x0E, 0x0F, 7, 8, 9}, i2;
    CHECK(srp_nrf_info_put(buf, sizeof(buf), &i) == SRP_NRF_INFO_LEN && SRP_NRF_INFO_LEN == 18);
    CHECK(srp_nrf_info_get(buf, SRP_NRF_INFO_LEN, &i2) && memcmp(&i, &i2, sizeof(i)) == 0);
    CHECK(!srp_nrf_info_get(buf, SRP_NRF_INFO_LEN - 1, &i2));
    CHECK(srp_nrf_info_put(buf, SRP_NRF_INFO_LEN - 1, &i) == 0);
    CHECK(buf[2] == 0x5A && buf[6] == 7 && buf[10] == 8 && buf[14] == 9);

    srp_nrf_scan_t s = {0, 125, 300, 20, 5}, s2;
    CHECK(srp_nrf_scan_put(buf, sizeof(buf), &s) == SRP_NRF_SCAN_LEN && SRP_NRF_SCAN_LEN == 7);
    CHECK(srp_nrf_scan_get(buf, SRP_NRF_SCAN_LEN, &s2) && memcmp(&s, &s2, sizeof(s)) == 0);
    CHECK(!srp_nrf_scan_get(buf, SRP_NRF_SCAN_LEN - 1, &s2));
    CHECK(buf[1] == 125 && buf[2] == 0x2C && buf[3] == 0x01 && buf[4] == 20 && buf[5] == 5);

    srp_nrf_carrier_req_t cr = {40, 20, 100, 50}, cr2;
    CHECK(srp_nrf_carrier_req_put(buf, sizeof(buf), &cr) == SRP_NRF_CARRIER_REQ_LEN && SRP_NRF_CARRIER_REQ_LEN == 6);
    CHECK(srp_nrf_carrier_req_get(buf, SRP_NRF_CARRIER_REQ_LEN, &cr2) && memcmp(&cr, &cr2, sizeof(cr)) == 0);
    CHECK(!srp_nrf_carrier_req_get(buf, SRP_NRF_CARRIER_REQ_LEN - 1, &cr2));
    CHECK(buf[0] == 40 && buf[1] == 20 && buf[3] == 100 && buf[5] == 50);

    srp_nrf_txdone_t d = {5, 4, 9, 1}, d2;
    CHECK(srp_nrf_txdone_put(buf, sizeof(buf), &d) == SRP_NRF_TXDONE_LEN && SRP_NRF_TXDONE_LEN == 8);
    CHECK(srp_nrf_txdone_get(buf, SRP_NRF_TXDONE_LEN, &d2) && memcmp(&d, &d2, sizeof(d)) == 0);
    CHECK(!srp_nrf_txdone_get(buf, SRP_NRF_TXDONE_LEN - 1, &d2));
}

static void test_events(void)
{
    uint8_t buf[SRP_MAX_PAYLOAD];
    uint8_t hits[SRP_NRF_CHANNELS];
    for (unsigned k = 0; k < sizeof(hits); k++) {
        hits[k] = (uint8_t)(k * 2);
    }
    srp_nrf_row_t r = {.sweep = 300, .first = 0, .n = SRP_NRF_CHANNELS, .samples = 250}, rg;
    size_t n = srp_nrf_row_put(buf, sizeof(buf), &r, hits);
    CHECK(n == SRP_NRF_ROW_HDR + SRP_NRF_CHANNELS && SRP_NRF_ROW_HDR == 5);
    CHECK(srp_nrf_row_get(buf, n, &rg) && rg.sweep == 300 && rg.first == 0 && rg.n == 126 && rg.samples == 250);
    CHECK(rg.hits == buf + SRP_NRF_ROW_HDR && rg.hits[125] == 250);
    CHECK(!srp_nrf_row_get(buf, n - 1, &rg));
    CHECK(!srp_nrf_row_get(buf, SRP_NRF_ROW_HDR - 1, &rg));
    r.first = 40;
    r.n = 10;
    n = srp_nrf_row_put(buf, sizeof(buf), &r, hits);
    CHECK(n == SRP_NRF_ROW_HDR + 10 && srp_nrf_row_get(buf, n, &rg) && rg.first == 40 && rg.hits[9] == 18);
    r.first = 120;                  /* runs past channel 125 */
    CHECK(srp_nrf_row_put(buf, sizeof(buf), &r, hits) == 0);
    CHECK(srp_nrf_row_put(buf, SRP_NRF_ROW_HDR + 9, &(srp_nrf_row_t){.first = 0, .n = 10}, hits) == 0);

    uint8_t data[SRP_NRF_PAYLOAD_MAX];
    for (unsigned k = 0; k < sizeof(data); k++) {
        data[k] = (uint8_t)(k * 7 + 1);
    }
    srp_nrf_packet_t p = {123456, 1, 1, SRP_NRF_PAYLOAD_MAX, data}, pg;
    n = srp_nrf_packet_put(buf, sizeof(buf), &p);
    CHECK(n == SRP_NRF_PACKET_HDR + SRP_NRF_PAYLOAD_MAX && SRP_NRF_PACKET_HDR == 7);
    CHECK(srp_nrf_packet_get(buf, n, &pg) && pg.t_ms == 123456 && pg.pipe == 1 && pg.rpd == 1 && pg.len == 32);
    CHECK(pg.data == buf + SRP_NRF_PACKET_HDR && memcmp(pg.data, data, 32) == 0);
    CHECK(!srp_nrf_packet_get(buf, n - 1, &pg));
    CHECK(!srp_nrf_packet_get(buf, SRP_NRF_PACKET_HDR - 1, &pg));
    buf[6] = 33;                    /* longer than the chip's FIFO */
    CHECK(!srp_nrf_packet_get(buf, sizeof(buf), &pg));
    p.len = 33;
    CHECK(srp_nrf_packet_put(buf, sizeof(buf), &p) == 0);

    uint8_t ch[SRP_NRF_CARRIER_MAX];
    for (unsigned k = 0; k < sizeof(ch); k++) {
        ch[k] = (uint8_t)k;
    }
    srp_nrf_carrier_t cr = {777, 40, 50, SRP_NRF_CARRIER_MAX, NULL}, cg;
    n = srp_nrf_carrier_put(buf, sizeof(buf), &cr, ch);
    CHECK(n == SRP_NRF_CARRIER_HDR + SRP_NRF_CARRIER_MAX && SRP_NRF_CARRIER_HDR == 8);
    CHECK(srp_nrf_carrier_get(buf, n, &cg) && cg.t_ms == 777 && cg.channel == 40 && cg.samples == 50 && cg.n == 500);
    CHECK(cg.hits == buf + SRP_NRF_CARRIER_HDR && cg.hits[255] == 255 && cg.hits[499] == (uint8_t)499);
    CHECK(!srp_nrf_carrier_get(buf, n - 1, &cg));
    CHECK(!srp_nrf_carrier_get(buf, SRP_NRF_CARRIER_HDR - 1, &cg));
    cr.n = SRP_NRF_CARRIER_MAX + 1;
    CHECK(srp_nrf_carrier_put(buf, sizeof(buf), &cr, ch) == 0);

    srp_nrf_tx_t t = {3, 100, SRP_NRF_TXF_NOACK, 5, (const uint8_t *)"hello"}, tg;
    n = srp_nrf_tx_put(buf, sizeof(buf), &t);
    CHECK(n == SRP_NRF_TX_HDR + 5 && SRP_NRF_TX_HDR == 6);
    CHECK(srp_nrf_tx_get(buf, n, &tg) && tg.repeat == 3 && tg.gap_ms == 100 && tg.flags == 1 && tg.len == 5);
    CHECK(memcmp(tg.data, "hello", 5) == 0 && tg.data == buf + SRP_NRF_TX_HDR);
    CHECK(!srp_nrf_tx_get(buf, n - 1, &tg));
    CHECK(!srp_nrf_tx_get(buf, SRP_NRF_TX_HDR - 1, &tg));
    buf[5] = 33;
    CHECK(!srp_nrf_tx_get(buf, sizeof(buf), &tg));
    t.len = 33;
    CHECK(srp_nrf_tx_put(buf, sizeof(buf), &t) == 0);
}

static void test_ranges(void)
{
    srp_nrf_cfg_t c = cfg_default();
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c.channel = 125;
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c.channel = 126;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c = cfg_default();
    c.rate = 3;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c = cfg_default();
    c.tx_dbm = -17;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c = cfg_default();
    c.tx_dbm = -12;
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c.tx_dbm = -6;
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c.tx_dbm = 0;
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c.tx_dbm = 3;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c = cfg_default();
    c.addr_width = 2;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c.addr_width = 6;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c.addr_width = 3;
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c = cfg_default();
    c.crc = 3;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c = cfg_default();
    c.payload_len = 33;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c.payload_len = 0;
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c = cfg_default();
    c.crc = 0;
    c.flags = SRP_NRF_F_AUTOACK;            /* auto-acknowledge needs CRC */
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c.crc = 1;
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c = cfg_default();
    c.retries = 16;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c = cfg_default();
    c.retry_us = 125;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c.retry_us = 4250;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c.retry_us = 1100;
    CHECK(srp_nrf_cfg_check(&c) != NULL);
    c.retry_us = 250;
    CHECK(srp_nrf_cfg_check(&c) == NULL);
    c.retry_us = 4000;
    CHECK(srp_nrf_cfg_check(&c) == NULL);

    srp_nrf_scan_t s = {0, 125, 0, 1, 0};
    CHECK(srp_nrf_scan_check(&s) == NULL);
    s.last = 126;
    CHECK(srp_nrf_scan_check(&s) != NULL);
    s.first = 50;
    s.last = 49;
    CHECK(srp_nrf_scan_check(&s) != NULL);
    s.last = 50;
    CHECK(srp_nrf_scan_check(&s) == NULL);
    s.samples = 0;
    CHECK(srp_nrf_scan_check(&s) != NULL);

    srp_nrf_carrier_req_t r = {40, 20, 100, 50};
    CHECK(srp_nrf_carrier_check(&r) == NULL);
    r.channel = 126;
    CHECK(srp_nrf_carrier_check(&r) != NULL);
    r = (srp_nrf_carrier_req_t){40, 0, 100, 50};
    CHECK(srp_nrf_carrier_check(&r) != NULL);
    r.interval_ms = 1001;
    CHECK(srp_nrf_carrier_check(&r) != NULL);
    r.interval_ms = 1000;
    CHECK(srp_nrf_carrier_check(&r) == NULL);
    r.batch = 0;
    CHECK(srp_nrf_carrier_check(&r) != NULL);
    r.batch = SRP_NRF_CARRIER_MAX + 1;
    CHECK(srp_nrf_carrier_check(&r) != NULL);
    r.batch = SRP_NRF_CARRIER_MAX;
    CHECK(srp_nrf_carrier_check(&r) == NULL);
    r.samples = 0;
    CHECK(srp_nrf_carrier_check(&r) != NULL);

    srp_nrf_tx_t t = {1, 0, 0, 32, NULL};
    CHECK(srp_nrf_txreq_check(&t) == NULL);
    t.len = 0;
    CHECK(srp_nrf_txreq_check(&t) != NULL);
    t.len = 33;
    CHECK(srp_nrf_txreq_check(&t) != NULL);
}

static void test_registers(void)
{
    srp_nrf_cfg_t c = cfg_default();
    srp_nrf_regs_t r;

    /* RF_SETUP: rate and power */
    c.rate = SRP_NRF_2M;
    c.tx_dbm = 0;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.rf_setup == 0x0E);
    c.rate = SRP_NRF_1M;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.rf_setup == 0x06);
    c.rate = SRP_NRF_250K;
    c.tx_dbm = -18;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.rf_setup == 0x20);
    c.tx_dbm = -12;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.rf_setup == 0x22);
    c.tx_dbm = -6;
    c.rate = SRP_NRF_1M;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.rf_setup == 0x04);
    c.rate = SRP_NRF_2M;
    c.tx_dbm = -18;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.rf_setup == 0x08);

    /* CONFIG: CRC bits, PWR_UP, PRIM_RX */
    c = cfg_default();
    CHECK(c.crc == 2);
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.config == 0x0F);
    CHECK(srp_nrf_build(&c, false, &r) == NULL && r.config == 0x0E);
    c.crc = 1;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.config == 0x0B);
    c.crc = 0;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.config == 0x03);

    /* SETUP_RETR: (retry_us / 250 - 1) << 4 | retries */
    c = cfg_default();
    c.retry_us = 500;
    c.retries = 15;
    CHECK(srp_nrf_build(&c, false, &r) == NULL && r.setup_retr == 0x1F);
    c.retry_us = 250;
    c.retries = 0;
    CHECK(srp_nrf_build(&c, false, &r) == NULL && r.setup_retr == 0x00);
    c.retry_us = 4000;
    c.retries = 3;
    CHECK(srp_nrf_build(&c, false, &r) == NULL && r.setup_retr == 0xF3);

    /* SETUP_AW, RF_CH, address registers */
    c = cfg_default();
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.setup_aw == 0x03 && r.addr_len == 5 && r.rf_ch == 76);
    c.addr_width = 3;
    c.channel = 125;
    c.addr[0] = 0x01;
    c.addr[1] = 0x02;
    c.addr[2] = 0x03;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.setup_aw == 0x01 && r.addr_len == 3 && r.rf_ch == 125);
    CHECK(r.tx_addr[0] == 0x01 && r.tx_addr[2] == 0x03 && memcmp(r.tx_addr, r.rx_addr_p0, 5) == 0);
    CHECK(r.rx_addr_p1[0] == 0xC2);
    c.addr_width = 4;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.setup_aw == 0x02);

    /* pipes, auto-acknowledge, payload width, dynamic payloads, FEATURE */
    c = cfg_default();
    CHECK(srp_nrf_build(&c, true, &r) == NULL);
    CHECK(r.en_aa == 0x00 && r.en_rxaddr == 0x01 && r.rx_pw_p0 == 32 && r.rx_pw_p1 == 32);
    CHECK(r.dynpd == 0x00 && r.feature == 0x01);            /* EN_DYN_ACK only */
    c.flags = SRP_NRF_F_AUTOACK;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.en_aa == 0x01 && r.en_rxaddr == 0x01);
    c.flags = SRP_NRF_F_AUTOACK | SRP_NRF_F_PIPE1;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.en_aa == 0x03 && r.en_rxaddr == 0x03);
    c.flags = SRP_NRF_F_DYNPD;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.dynpd == 0x01 && r.feature == 0x05);
    c.flags = SRP_NRF_F_DYNPD | SRP_NRF_F_PIPE1;
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.dynpd == 0x03 && r.feature == 0x05);
    c.flags = 0;
    c.payload_len = 0;                      /* 0 means dynamic, with or without the flag */
    CHECK(srp_nrf_dynamic(&c));
    CHECK(srp_nrf_build(&c, true, &r) == NULL && r.dynpd == 0x01 && r.feature == 0x05 && r.rx_pw_p0 == 0);
    c.payload_len = 12;
    CHECK(!srp_nrf_dynamic(&c));
    CHECK(srp_nrf_build(&c, false, &r) == NULL && r.rx_pw_p0 == 12 && r.dynpd == 0);

    /* a bad configuration builds nothing */
    c = cfg_default();
    c.channel = 200;
    memset(&r, 0xAA, sizeof(r));
    CHECK(srp_nrf_build(&c, true, &r) != NULL && r.config == 0xAA);
}

static void test_tx_rules(void)
{
    srp_nrf_cfg_t c = cfg_default();
    c.tx_dbm = -18;

    /* US/Canada: 1 Mbit/s on channel 4 to 76, 2 Mbit/s on 6 to 70; 250 kbit/s never */
    c.rate = SRP_NRF_1M;
    for (unsigned ch = 0; ch <= SRP_NRF_CH_MAX; ch++) {
        c.channel = (uint8_t)ch;
        bool ok = srp_nrf_tx_check(SRP_REGION_US_CA, &c) == NULL;
        CHECK(ok == (ch >= 4 && ch <= 76));
    }
    c.rate = SRP_NRF_2M;
    for (unsigned ch = 0; ch <= SRP_NRF_CH_MAX; ch++) {
        c.channel = (uint8_t)ch;
        bool ok = srp_nrf_tx_check(SRP_REGION_US_CA, &c) == NULL;
        CHECK(ok == (ch >= 6 && ch <= 70));
    }
    /* the edges by name, and the reasons fit the C5's error text */
    c.rate = SRP_NRF_1M;
    c.channel = 3;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) != NULL && strlen(srp_nrf_tx_check(SRP_REGION_US_CA, &c)) <= 47);
    c.channel = 77;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) != NULL);
    c.channel = 76;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) == NULL);
    c.rate = SRP_NRF_2M;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) != NULL && strlen(srp_nrf_tx_check(SRP_REGION_US_CA, &c)) <= 47);
    c.channel = 70;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) == NULL);
    c.channel = 5;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) != NULL);
    c.rate = SRP_NRF_250K;
    for (unsigned ch = 0; ch <= SRP_NRF_CH_MAX; ch++) {
        c.channel = (uint8_t)ch;
        CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) != NULL);
    }
    c.channel = 40;
    CHECK(strlen(srp_nrf_tx_check(SRP_REGION_US_CA, &c)) <= 47);

    /* US/Canada: only the lowest power */
    c = cfg_default();
    c.channel = 40;
    c.tx_dbm = -18;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) == NULL);
    c.tx_dbm = -12;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) != NULL);
    c.tx_dbm = -6;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) != NULL);
    c.tx_dbm = 0;
    CHECK(srp_nrf_tx_check(SRP_REGION_US_CA, &c) != NULL);

    /* the reasons fit the C5's 47-character error text */
    c.channel = 90;
    c.tx_dbm = -18;
    const char *why = srp_nrf_tx_check(SRP_REGION_US_CA, &c);
    CHECK(why != NULL && strlen(why) <= 47);
    c.channel = 40;
    c.tx_dbm = 0;
    why = srp_nrf_tx_check(SRP_REGION_US_CA, &c);
    CHECK(why != NULL && strlen(why) <= 47);
    c.rate = SRP_NRF_2M;
    c.channel = 90;
    c.tx_dbm = -18;
    why = srp_nrf_tx_check(SRP_REGION_US_CA, &c);
    CHECK(why != NULL && strlen(why) <= 47);

    /* a region that is not set, and an unusable configuration */
    c = cfg_default();
    c.channel = 40;
    CHECK(srp_nrf_tx_check(SRP_REGION_NONE, &c) != NULL);
    CHECK(strcmp(srp_nrf_tx_check(SRP_REGION_NONE, &c), "no radio region set") == 0);
    CHECK(srp_nrf_tx_check(77, &c) != NULL);
    c.channel = 126;
    CHECK(srp_nrf_tx_check(SRP_REGION_LAB, &c) != NULL);

    /* Licensed Laboratory: any channel, any power */
    c = cfg_default();
    for (unsigned ch = 0; ch <= SRP_NRF_CH_MAX; ch++) {
        c.channel = (uint8_t)ch;
        c.tx_dbm = 0;
        c.rate = (uint8_t)(ch % 3);
        CHECK(srp_nrf_tx_check(SRP_REGION_LAB, &c) == NULL);
    }
}

static void test_rx_rules(void)
{
    /* receiving without auto-acknowledge sends nothing: any usable configuration */
    srp_nrf_cfg_t c = cfg_default();
    c.flags &= (uint8_t)~SRP_NRF_F_AUTOACK;
    c.channel = 110;
    c.rate = SRP_NRF_250K;
    c.tx_dbm = 0;
    CHECK(srp_nrf_rx_check(SRP_REGION_US_CA, &c) == NULL);
    CHECK(srp_nrf_rx_check(SRP_REGION_NONE, &c) == NULL);
    /* with auto-acknowledge it answers on the same channel, rate and power: the transmit rules */
    c.flags |= SRP_NRF_F_AUTOACK;
    CHECK(srp_nrf_rx_check(SRP_REGION_US_CA, &c) != NULL);
    CHECK(srp_nrf_rx_check(SRP_REGION_LAB, &c) == NULL);
    c.channel = 40;
    c.rate = SRP_NRF_1M;
    CHECK(srp_nrf_rx_check(SRP_REGION_US_CA, &c) != NULL);     /* 0 dBm */
    c.tx_dbm = -18;
    CHECK(srp_nrf_rx_check(SRP_REGION_US_CA, &c) == NULL);
    CHECK(srp_nrf_rx_check(SRP_REGION_NONE, &c) != NULL);
    c.channel = 126;                                            /* unusable either way */
    c.flags &= (uint8_t)~SRP_NRF_F_AUTOACK;
    CHECK(srp_nrf_rx_check(SRP_REGION_LAB, &c) != NULL);
}

/* The second review: which jobs end when the region changes (srp_nrf_job_gated), and a
 * region change during a transmitting job, as the job task's superseded() sees it. This tests
 * the rule, not the task loop on the C5. */
static bool job_ends(uint8_t type, const srp_nrf_cfg_t *c, uint8_t checked, uint8_t region)
{
    return srp_nrf_job_gated(type, c) && region != checked;
}

static void test_job_gating(void)
{
    srp_nrf_cfg_t c = cfg_default();
    c.flags |= SRP_NRF_F_AUTOACK;
    CHECK(srp_nrf_job_gated(SRP_T_NRF_TX, &c));
    CHECK(srp_nrf_job_gated(SRP_T_NRF_CARRIER, &c));
    CHECK(srp_nrf_job_gated(SRP_T_NRF_LINK, &c));
    CHECK(srp_nrf_job_gated(SRP_T_NRF_PACKETS, &c));       /* auto-acknowledge transmits */
    CHECK(!srp_nrf_job_gated(SRP_T_NRF_SCAN, &c));
    c.flags &= (uint8_t)~SRP_NRF_F_AUTOACK;
    CHECK(!srp_nrf_job_gated(SRP_T_NRF_PACKETS, &c));      /* listening only: runs on */
    CHECK(srp_nrf_job_gated(SRP_T_NRF_TX, &c));

    /* a packets job with auto-acknowledge at 250 kbit/s, accepted under Licensed Laboratory:
     * US/Canada forbids it, and the change to US/Canada ends it */
    c = cfg_default();
    c.flags |= SRP_NRF_F_AUTOACK;
    c.rate = SRP_NRF_250K;
    CHECK(srp_nrf_rx_check(SRP_REGION_LAB, &c) == NULL);
    CHECK(srp_nrf_rx_check(SRP_REGION_US_CA, &c) != NULL);
    CHECK(!job_ends(SRP_T_NRF_PACKETS, &c, SRP_REGION_LAB, SRP_REGION_LAB));
    CHECK(job_ends(SRP_T_NRF_PACKETS, &c, SRP_REGION_LAB, SRP_REGION_US_CA));
    CHECK(job_ends(SRP_T_NRF_TX, &c, SRP_REGION_LAB, SRP_REGION_US_CA));
    /* the same job without auto-acknowledge is legal in every region and is not ended */
    c.flags &= (uint8_t)~SRP_NRF_F_AUTOACK;
    CHECK(srp_nrf_rx_check(SRP_REGION_US_CA, &c) == NULL);
    CHECK(!job_ends(SRP_T_NRF_PACKETS, &c, SRP_REGION_LAB, SRP_REGION_US_CA));
}

/* ESB link: request codec, checks, event codec and records, register image. */
static void test_link(void)
{
    uint8_t buf[SRP_MAX_PAYLOAD];
    srp_nrf_link_t l = {5, 2, 1, {0xFF, 0, 0, 0}}, l2;
    CHECK(srp_nrf_link_put(buf, sizeof(buf), &l) == SRP_NRF_LINK_LEN && SRP_NRF_LINK_LEN == 8);
    CHECK(buf[0] == 5 && buf[1] == 0 && buf[2] == 2 && buf[3] == 1 && buf[4] == 0xFF);
    CHECK(srp_nrf_link_get(buf, SRP_NRF_LINK_LEN, &l2) && memcmp(&l, &l2, sizeof(l)) == 0);
    CHECK(!srp_nrf_link_get(buf, SRP_NRF_LINK_LEN - 1, &l2));
    CHECK(srp_nrf_link_put(buf, SRP_NRF_LINK_LEN - 1, &l) == 0);
    CHECK(srp_nrf_link_check(&l) == NULL);
    l.poll_len = 0;
    CHECK(srp_nrf_link_check(&l) != NULL);
    l.poll_len = 5;
    CHECK(srp_nrf_link_check(&l) != NULL);
    l.poll_len = 1;
    l.idle_ms = 1001;
    CHECK(srp_nrf_link_check(&l) != NULL);
    l.idle_ms = 1000;
    l.resend = 16;
    CHECK(srp_nrf_link_check(&l) != NULL);

    /* an event with two records */
    srp_nrf_link_ev_t ev = {0x01020304, 10, 9, 3, 1, 14, 2, SRP_NRF_LINKE_STOPPED, NULL, 0}, ev2;
    CHECK(srp_nrf_link_ev_put(buf, sizeof(buf), &ev) == SRP_NRF_LINK_EV_HDR && SRP_NRF_LINK_EV_HDR == 16);
    CHECK(buf[0] == 0x04 && buf[3] == 0x01 && buf[4] == 10 && buf[6] == 9 && buf[8] == 3 && buf[10] == 1);
    CHECK(buf[12] == 14 && buf[13] == 2 && buf[14] == SRP_NRF_LINKE_STOPPED && buf[15] == 0);
    size_t off = 0;
    const uint8_t a[3] = {0x5C, 1, 2}, b[32] = {0xF3};
    srp_nrf_link_rec_t ra = {SRP_NRF_LINKR_POLL, 3, a}, rb = {0, 32, b}, r;
    uint8_t *recs = buf + SRP_NRF_LINK_EV_HDR;
    CHECK(srp_nrf_link_rec_put(recs, 100, &off, &ra) && off == 5);
    CHECK(srp_nrf_link_rec_put(recs, 100, &off, &rb) && off == 39);
    CHECK(!srp_nrf_link_rec_put(recs, 72, &off, &rb) && off == 39);       /* does not fit */
    srp_nrf_link_rec_t bad = {0, 0, a};
    CHECK(!srp_nrf_link_rec_put(recs, 100, &off, &bad));
    bad.len = 33;
    CHECK(!srp_nrf_link_rec_put(recs, 100, &off, &bad));
    CHECK(srp_nrf_link_ev_get(buf, SRP_NRF_LINK_EV_HDR + off, &ev2));
    CHECK(ev2.t_ms == 0x01020304 && ev2.sent == 10 && ev2.acked == 9 && ev2.retries == 3 && ev2.lost == 1);
    CHECK(ev2.queue_free == 14 && ev2.n == 2 && ev2.flags == SRP_NRF_LINKE_STOPPED && ev2.recs_len == 39);
    size_t it = 0;
    CHECK(srp_nrf_link_rec_next(&ev2, &it, &r) && r.flags == SRP_NRF_LINKR_POLL && r.len == 3 && r.data[0] == 0x5C);
    CHECK(srp_nrf_link_rec_next(&ev2, &it, &r) && r.flags == 0 && r.len == 32 && r.data[0] == 0xF3);
    CHECK(!srp_nrf_link_rec_next(&ev2, &it, &r));
    /* n must match the records exactly */
    CHECK(!srp_nrf_link_ev_get(buf, SRP_NRF_LINK_EV_HDR + off - 1, &ev2));
    CHECK(!srp_nrf_link_ev_get(buf, SRP_NRF_LINK_EV_HDR + off + 1, &ev2));
    buf[13] = 1;
    CHECK(!srp_nrf_link_ev_get(buf, SRP_NRF_LINK_EV_HDR + off, &ev2));
    buf[13] = 0;
    CHECK(srp_nrf_link_ev_get(buf, SRP_NRF_LINK_EV_HDR, &ev2) && ev2.n == 0 && ev2.recs_len == 0);
    CHECK(!srp_nrf_link_ev_get(buf, SRP_NRF_LINK_EV_HDR - 1, &ev2));
    buf[13] = 1;
    recs[0] = 0;
    recs[1] = 0;                                                        /* a zero-length record */
    CHECK(!srp_nrf_link_ev_get(buf, SRP_NRF_LINK_EV_HDR + 2, &ev2));

    /* register image: transmit, auto-ack and dynamic payload on pipe 0, ack payloads on */
    srp_nrf_cfg_t c = cfg_default();
    c.retry_us = 500;
    c.flags = SRP_NRF_F_PIPE1;                 /* the link drops pipe 1 */
    srp_nrf_regs_t rg;
    CHECK(srp_nrf_build_link(&c, &rg) == NULL);
    CHECK(rg.config == 0x0E && rg.en_aa == 0x01 && rg.en_rxaddr == 0x01 && rg.dynpd == 0x01);
    CHECK(rg.feature == 0x07 && rg.rx_pw_p0 == 0 && rg.setup_retr == 0x13);
    c.retry_us = 250;
    CHECK(srp_nrf_build_link(&c, &rg) != NULL);          /* too short for a 32-byte ack payload */
    c.retry_us = 1000;
    c.rate = SRP_NRF_250K;
    CHECK(srp_nrf_build_link(&c, &rg) != NULL);
    c.retry_us = 1500;
    CHECK(srp_nrf_build_link(&c, &rg) == NULL && rg.rf_setup == 0x20);
    c.crc = 0;
    CHECK(srp_nrf_build_link(&c, &rg) != NULL);
}

int main(void)
{
    test_codecs();
    test_events();
    test_ranges();
    test_registers();
    test_tx_rules();
    test_rx_rules();
    test_job_gating();
    test_link();
    return DONE();
}
