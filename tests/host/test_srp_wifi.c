/* Sentinel radio protocol, Wi-Fi mode: payload codecs and name helpers (srp_wifi.h). */
#include <stdlib.h>
#include <string.h>
#include "srp_wifi.h"
#include "t.h"

/* Every field gets a distinct value, so a swapped or shifted offset shows. */
static srp_wifi_ap_t sample_ap(void)
{
    srp_wifi_ap_t a;
    memset(&a, 0, sizeof(a));
    memcpy(a.bssid, "\x02\x11\x22\x33\x44\x55", 6);
    a.ssid_len = 7;
    memcpy(a.ssid, "Sentnl5", 7);
    a.channel = 149;
    a.second = 1;
    a.rssi = -67;
    a.authmode = 6;
    a.pairwise = 4;
    a.group = 4;
    a.phy = SRP_WIFI_PHY_11A | SRP_WIFI_PHY_11AC | SRP_WIFI_PHY_11AX;
    a.bandwidth = 3;
    a.caps = SRP_WIFI_AP_CAP_WPS | SRP_WIFI_AP_CAP_FTM_RSP;
    a.country[0] = 'U';
    a.country[1] = 'S';
    a.bss_color = 0x85;
    a.center1 = 155;
    return a;
}

static void test_scan(void)
{
    uint8_t b[16];
    srp_wifi_scan_req_t r = {.bands = SRP_WIFI_BAND_5G, .flags = SRP_WIFI_SCAN_PASSIVE | SRP_WIFI_SCAN_HIDDEN,
                             .dwell_ms = 0x0132, .channel = 36};
    CHECK(srp_wifi_scan_req_put(b, sizeof(b), &r) == SRP_WIFI_SCAN_REQ_LEN);
    CHECK(b[0] == 2 && b[1] == 3 && b[2] == 0x32 && b[3] == 0x01 && b[4] == 36);
    srp_wifi_scan_req_t q;
    memset(&q, 0xEE, sizeof(q));
    CHECK(srp_wifi_scan_req_get(b, SRP_WIFI_SCAN_REQ_LEN, &q));
    CHECK(q.bands == 2 && q.flags == 3 && q.dwell_ms == 0x0132 && q.channel == 36);
    CHECK(!srp_wifi_scan_req_get(b, SRP_WIFI_SCAN_REQ_LEN - 1, &q));
    CHECK(!srp_wifi_scan_req_get(b, 0, &q));
    CHECK(srp_wifi_scan_req_get(b, sizeof(b), &q));                   /* longer: the rest is ignored */
    CHECK(srp_wifi_scan_req_put(b, SRP_WIFI_SCAN_REQ_LEN - 1, &r) == 0);

    srp_wifi_scan_done_t d = {.count = 0x0203, .status = 1};
    CHECK(srp_wifi_scan_done_put(b, sizeof(b), &d) == SRP_WIFI_SCAN_DONE_LEN);
    CHECK(b[0] == 3 && b[1] == 2 && b[2] == 1);
    srp_wifi_scan_done_t e;
    CHECK(srp_wifi_scan_done_get(b, SRP_WIFI_SCAN_DONE_LEN, &e) && e.count == 0x0203 && e.status == 1);
    CHECK(!srp_wifi_scan_done_get(b, SRP_WIFI_SCAN_DONE_LEN - 1, &e));
    CHECK(srp_wifi_scan_done_put(b, 2, &d) == 0);

    srp_wifi_scan_get_req_t g = {.offset = 0x0A0B, .max = 9};
    CHECK(srp_wifi_scan_get_req_put(b, sizeof(b), &g) == SRP_WIFI_SCAN_GET_REQ_LEN);
    CHECK(b[0] == 0x0B && b[1] == 0x0A && b[2] == 9);
    srp_wifi_scan_get_req_t h;
    CHECK(srp_wifi_scan_get_req_get(b, SRP_WIFI_SCAN_GET_REQ_LEN, &h) && h.offset == 0x0A0B && h.max == 9);
    CHECK(!srp_wifi_scan_get_req_get(b, 2, &h));
    CHECK(srp_wifi_scan_get_req_put(b, 2, &g) == 0);
}

static void test_ap(void)
{
    srp_wifi_ap_t a = sample_ap();
    uint8_t b[SRP_WIFI_AP_LEN + 4];
    memset(b, 0xCC, sizeof(b));
    CHECK(srp_wifi_ap_put(b, sizeof(b), &a) == SRP_WIFI_AP_LEN);
    CHECK(b[SRP_WIFI_AP_LEN] == 0xCC);                                /* nothing past the record */
    CHECK(memcmp(b, a.bssid, 6) == 0 && b[6] == 7 && memcmp(b + 7, "Sentnl5", 7) == 0);
    CHECK(b[14] == 0 && b[38] == 0);                                  /* the unused SSID bytes are zero */
    CHECK(b[39] == 149 && b[40] == 1 && b[41] == (uint8_t)-67 && b[42] == 6);
    CHECK(b[43] == 4 && b[44] == 4 && b[45] == 0x38 && b[46] == 3 && b[47] == 3);
    CHECK(b[48] == 'U' && b[49] == 'S' && b[50] == 0x85 && b[51] == 155);

    srp_wifi_ap_t r;
    memset(&r, 0xEE, sizeof(r));
    CHECK(srp_wifi_ap_get(b, SRP_WIFI_AP_LEN, &r));
    CHECK(memcmp(r.bssid, a.bssid, 6) == 0 && r.ssid_len == 7 && memcmp(r.ssid, "Sentnl5", 7) == 0);
    CHECK(r.ssid[7] == 0);
    CHECK(r.channel == 149 && r.second == 1 && r.rssi == -67 && r.authmode == 6);
    CHECK(r.pairwise == 4 && r.group == 4 && r.phy == a.phy && r.bandwidth == 3 && r.caps == 3);
    CHECK(r.country[0] == 'U' && r.country[1] == 'S' && r.bss_color == 0x85 && r.center1 == 155);

    CHECK(!srp_wifi_ap_get(b, SRP_WIFI_AP_LEN - 1, &r));
    CHECK(srp_wifi_ap_put(b, SRP_WIFI_AP_LEN - 1, &a) == 0);
    CHECK(srp_wifi_ap_get(b, SRP_WIFI_AP_LEN + 5, &r));
    b[6] = 33;                                                        /* an SSID length that cannot be */
    CHECK(!srp_wifi_ap_get(b, SRP_WIFI_AP_LEN, &r));

    /* a 32-byte SSID fills its field exactly; a longer length in the struct is cut to 32 */
    memset(a.ssid, 'x', sizeof(a.ssid));
    a.ssid_len = 32;
    CHECK(srp_wifi_ap_put(b, sizeof(b), &a) == SRP_WIFI_AP_LEN && b[6] == 32 && b[38] == 'x' && b[39] == 149);
    a.ssid_len = 200;
    CHECK(srp_wifi_ap_put(b, sizeof(b), &a) == SRP_WIFI_AP_LEN && b[6] == 32);
    CHECK(srp_wifi_ap_get(b, SRP_WIFI_AP_LEN, &r) && r.ssid_len == 32);
    a.ssid_len = 0;                                                   /* a hidden network */
    CHECK(srp_wifi_ap_put(b, sizeof(b), &a) == SRP_WIFI_AP_LEN && b[6] == 0 && b[7] == 0);
    CHECK(srp_wifi_ap_get(b, SRP_WIFI_AP_LEN, &r) && r.ssid_len == 0);
}

/* SCAN_GET reply: the page maths the C5 and the Tab5 both rely on. */
static void test_scan_page(void)
{
    CHECK(SRP_WIFI_AP_LEN == 52 && SRP_WIFI_SCAN_GET_HDR_LEN == 3);
    CHECK(SRP_WIFI_SCAN_GET_MAX == 39);
    CHECK(SRP_WIFI_SCAN_GET_HDR_LEN + SRP_WIFI_SCAN_GET_MAX * SRP_WIFI_AP_LEN <= SRP_MAX_PAYLOAD);
    CHECK(SRP_WIFI_SCAN_GET_HDR_LEN + (SRP_WIFI_SCAN_GET_MAX + 1) * SRP_WIFI_AP_LEN > SRP_MAX_PAYLOAD);

    /* 100 networks paged by SRP_WIFI_SCAN_GET_MAX, built the way mode_wifi.c builds a page */
    const unsigned TOTAL = 100;
    static uint8_t page[SRP_MAX_PAYLOAD];
    srp_wifi_ap_t a = sample_ap();
    int seen = 0;
    for (uint16_t off = 0; off < TOTAL;) {
        size_t n = TOTAL - off < SRP_WIFI_SCAN_GET_MAX ? (size_t)(TOTAL - off) : (size_t)SRP_WIFI_SCAN_GET_MAX;
        srp_put16(page, TOTAL);
        page[2] = (uint8_t)n;
        size_t len = SRP_WIFI_SCAN_GET_HDR_LEN;
        for (size_t i = 0; i < n; i++) {
            a.channel = (uint8_t)(off + i + 1);
            CHECK(srp_wifi_ap_put(page + len, sizeof(page) - len, &a) == SRP_WIFI_AP_LEN);
            len += SRP_WIFI_AP_LEN;
        }
        CHECK(len <= SRP_MAX_PAYLOAD);
        CHECK(srp_get16(page) == TOTAL && page[2] == n);
        for (size_t i = 0; i < n; i++) {
            srp_wifi_ap_t r;
            CHECK(srp_wifi_ap_get(page + SRP_WIFI_SCAN_GET_HDR_LEN + i * SRP_WIFI_AP_LEN, SRP_WIFI_AP_LEN, &r));
            CHECK(r.channel == (uint8_t)(off + i + 1));
            seen++;
        }
        off = (uint16_t)(off + n);
    }
    CHECK((unsigned)seen == TOTAL);
    /* a full page is 2031 bytes, which the 2048-byte frame limit accepts */
    uint8_t frame[SRP_MAX_FRAME];
    CHECK(srp_encode(frame, sizeof(frame), SRP_F_REPLY, SRP_T_WIFI_SCAN_GET, 1, page,
                     SRP_WIFI_SCAN_GET_HDR_LEN + SRP_WIFI_SCAN_GET_MAX * SRP_WIFI_AP_LEN) > 0);
}

static void test_connect(void)
{
    srp_wifi_connect_t c;
    memset(&c, 0, sizeof(c));
    c.flags = SRP_WIFI_CONN_BSSID | SRP_WIFI_CONN_BRIDGE | SRP_WIFI_CONN_FT;
    c.channel = 6;
    memcpy(c.bssid, "\xA0\xB1\xC2\xD3\xE4\xF5", 6);
    c.ssid_len = 4;
    memcpy(c.ssid, "lab1", 4);
    c.pass_len = 11;
    memcpy(c.pass, "hunter2hunt", 11);
    uint8_t b[SRP_WIFI_CONNECT_LEN + 2];
    memset(b, 0xCC, sizeof(b));
    CHECK(srp_wifi_connect_put(b, sizeof(b), &c) == SRP_WIFI_CONNECT_LEN);
    CHECK(b[SRP_WIFI_CONNECT_LEN] == 0xCC);
    CHECK(b[0] == 0x23 && b[1] == 6 && memcmp(b + 2, c.bssid, 6) == 0 && b[8] == 4);
    CHECK(memcmp(b + 9, "lab1", 4) == 0 && b[13] == 0 && b[40] == 0);
    CHECK(b[41] == 11 && memcmp(b + 42, "hunter2hunt", 11) == 0 && b[53] == 0 && b[105] == 0);

    srp_wifi_connect_t r;
    memset(&r, 0xEE, sizeof(r));
    CHECK(srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r));
    CHECK(r.flags == c.flags && r.channel == 6 && memcmp(r.bssid, c.bssid, 6) == 0);
    CHECK(r.ssid_len == 4 && memcmp(r.ssid, "lab1", 4) == 0 && r.ssid[4] == 0);
    CHECK(r.pass_len == 11 && memcmp(r.pass, "hunter2hunt", 11) == 0 && r.pass[11] == 0);
    CHECK(!srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN - 1, &r));
    CHECK(srp_wifi_connect_get(b, sizeof(b), &r));
    CHECK(srp_wifi_connect_put(b, SRP_WIFI_CONNECT_LEN - 1, &c) == 0);

    /* ssid_len: 1-32 */
    srp_wifi_connect_put(b, sizeof(b), &c);
    b[8] = 0;
    CHECK(!srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r));
    b[8] = 33;
    CHECK(!srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r));
    b[8] = 255;
    CHECK(!srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r));
    b[8] = 32;
    CHECK(srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r) && r.ssid_len == 32);
    b[8] = 1;
    CHECK(srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r) && r.ssid_len == 1);

    /* pass_len: 0, or 8-64 */
    for (unsigned n = 0; n < 256; n++) {
        b[41] = (uint8_t)n;
        bool ok = n == 0 || (n >= 8 && n <= 64);
        CHECK(srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r) == ok);
    }
    b[41] = 64;
    CHECK(srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r) && r.pass_len == 64);
    b[41] = 0;                                                        /* an open network */
    CHECK(srp_wifi_connect_get(b, SRP_WIFI_CONNECT_LEN, &r) && r.pass_len == 0 && r.pass[0] == 0);

    /* put cuts lengths that are too long and never reads past the arrays */
    c.ssid_len = 99;
    c.pass_len = 200;
    CHECK(srp_wifi_connect_put(b, sizeof(b), &c) == SRP_WIFI_CONNECT_LEN && b[8] == 32 && b[41] == 64);
}

static void test_status(void)
{
    srp_wifi_status_t s;
    memset(&s, 0, sizeof(s));
    s.state = SRP_WIFI_ST_GOT_IP;
    s.reason = 15;
    s.flags = SRP_WIFI_STF_BRIDGE | SRP_WIFI_STF_BTM | SRP_WIFI_STF_PMF;
    s.channel = 44;
    s.second = 2;
    s.rssi = -52;
    s.phy = 0x38;
    s.bandwidth = 4;
    s.authmode = 7;
    memcpy(s.bssid, "\x10\x20\x30\x40\x50\x60", 6);
    s.ssid_len = 9;
    memcpy(s.ssid, "Sentinel5", 9);
    memcpy(s.ip, "\xC0\xA8\x01\x2A", 4);
    memcpy(s.netmask, "\xFF\xFF\xFF\x00", 4);
    memcpy(s.gateway, "\xC0\xA8\x01\x01", 4);
    memcpy(s.dns, "\x01\x01\x01\x01", 4);
    s.since_ms = 0xA1B2C3D4u;
    memcpy(s.mac, "\xAA\xBB\xCC\xDD\xEE\xFF", 6);
    uint8_t b[SRP_WIFI_STATUS_LEN + 1];
    memset(b, 0xCC, sizeof(b));
    CHECK(srp_wifi_status_put(b, sizeof(b), &s) == SRP_WIFI_STATUS_LEN);
    CHECK(b[SRP_WIFI_STATUS_LEN] == 0xCC);
    CHECK(b[0] == 3 && b[1] == 15 && b[2] == 0x15 && b[3] == 44 && b[4] == 2 && b[5] == (uint8_t)-52);
    CHECK(b[6] == 0x38 && b[7] == 4 && b[8] == 7 && memcmp(b + 9, s.bssid, 6) == 0 && b[15] == 9);
    CHECK(memcmp(b + 16, "Sentinel5", 9) == 0 && b[25] == 0 && b[47] == 0);
    CHECK(memcmp(b + 48, s.ip, 4) == 0 && memcmp(b + 52, s.netmask, 4) == 0);
    CHECK(memcmp(b + 56, s.gateway, 4) == 0 && memcmp(b + 60, s.dns, 4) == 0);
    CHECK(b[64] == 0xD4 && b[65] == 0xC3 && b[66] == 0xB2 && b[67] == 0xA1);
    CHECK(memcmp(b + 68, s.mac, 6) == 0);

    srp_wifi_status_t r;
    memset(&r, 0xEE, sizeof(r));
    CHECK(srp_wifi_status_get(b, SRP_WIFI_STATUS_LEN, &r));
    CHECK(r.state == 3 && r.reason == 15 && r.flags == 0x15 && r.channel == 44 && r.second == 2 && r.rssi == -52);
    CHECK(r.phy == 0x38 && r.bandwidth == 4 && r.authmode == 7 && memcmp(r.bssid, s.bssid, 6) == 0);
    CHECK(r.ssid_len == 9 && memcmp(r.ssid, "Sentinel5", 9) == 0 && r.ssid[9] == 0);
    CHECK(memcmp(r.ip, s.ip, 4) == 0 && memcmp(r.netmask, s.netmask, 4) == 0);
    CHECK(memcmp(r.gateway, s.gateway, 4) == 0 && memcmp(r.dns, s.dns, 4) == 0);
    CHECK(r.since_ms == 0xA1B2C3D4u && memcmp(r.mac, s.mac, 6) == 0);
    CHECK(!srp_wifi_status_get(b, SRP_WIFI_STATUS_LEN - 1, &r));
    CHECK(srp_wifi_status_put(b, SRP_WIFI_STATUS_LEN - 1, &s) == 0);
    CHECK(srp_wifi_status_get(b, SRP_WIFI_STATUS_LEN, &r));
    b[15] = 40;
    CHECK(!srp_wifi_status_get(b, SRP_WIFI_STATUS_LEN, &r));
    uint8_t longer[SRP_WIFI_STATUS_LEN + 9];
    memset(longer, 0, sizeof(longer));
    CHECK(srp_wifi_status_put(longer, sizeof(longer), &s) == SRP_WIFI_STATUS_LEN);
    CHECK(srp_wifi_status_get(longer, sizeof(longer), &r) && r.since_ms == 0xA1B2C3D4u);
}

static void test_ftm(void)
{
    srp_wifi_ftm_req_t q = {.channel = 11, .frames = 24, .burst_period = 3};
    memcpy(q.bssid, "\x01\x02\x03\x04\x05\x06", 6);
    uint8_t b[SRP_WIFI_FTM_LEN + 3];
    CHECK(srp_wifi_ftm_req_put(b, sizeof(b), &q) == SRP_WIFI_FTM_REQ_LEN);
    CHECK(memcmp(b, q.bssid, 6) == 0 && b[6] == 11 && b[7] == 24 && b[8] == 3);
    srp_wifi_ftm_req_t r;
    CHECK(srp_wifi_ftm_req_get(b, SRP_WIFI_FTM_REQ_LEN, &r));
    CHECK(memcmp(r.bssid, q.bssid, 6) == 0 && r.channel == 11 && r.frames == 24 && r.burst_period == 3);
    CHECK(!srp_wifi_ftm_req_get(b, SRP_WIFI_FTM_REQ_LEN - 1, &r));
    CHECK(srp_wifi_ftm_req_get(b, sizeof(b), &r));
    CHECK(srp_wifi_ftm_req_put(b, SRP_WIFI_FTM_REQ_LEN - 1, &q) == 0);

    srp_wifi_ftm_t f = {.status = SRP_WIFI_FTM_REJECTED, .entries = 7, .rtt_raw_ns = 0x01020304u,
                        .rtt_est_ns = 0x11121314u, .dist_cm = 0xFFFFFFFEu};
    memcpy(f.bssid, q.bssid, 6);
    CHECK(srp_wifi_ftm_put(b, sizeof(b), &f) == SRP_WIFI_FTM_LEN);
    CHECK(memcmp(b, f.bssid, 6) == 0 && b[6] == 2 && b[7] == 7);
    CHECK(b[8] == 4 && b[11] == 1 && b[12] == 0x14 && b[15] == 0x11 && b[16] == 0xFE && b[19] == 0xFF);
    srp_wifi_ftm_t g;
    CHECK(srp_wifi_ftm_get(b, SRP_WIFI_FTM_LEN, &g));
    CHECK(memcmp(g.bssid, f.bssid, 6) == 0 && g.status == 2 && g.entries == 7);
    CHECK(g.rtt_raw_ns == 0x01020304u && g.rtt_est_ns == 0x11121314u && g.dist_cm == 0xFFFFFFFEu);
    CHECK(!srp_wifi_ftm_get(b, SRP_WIFI_FTM_LEN - 1, &g));
    CHECK(srp_wifi_ftm_put(b, SRP_WIFI_FTM_LEN - 1, &f) == 0);
}

static void test_csi(void)
{
    srp_wifi_csi_req_t q = {.on = 1, .ltf = SRP_WIFI_CSI_LLTF | SRP_WIFI_CSI_HE, .rate_hz = 0x0102};
    uint8_t b[8];
    CHECK(srp_wifi_csi_req_put(b, sizeof(b), &q) == SRP_WIFI_CSI_REQ_LEN);
    CHECK(b[0] == 1 && b[1] == 5 && b[2] == 2 && b[3] == 1);
    srp_wifi_csi_req_t r;
    CHECK(srp_wifi_csi_req_get(b, SRP_WIFI_CSI_REQ_LEN, &r) && r.on == 1 && r.ltf == 5 && r.rate_hz == 0x0102);
    CHECK(!srp_wifi_csi_req_get(b, SRP_WIFI_CSI_REQ_LEN - 1, &r));
    CHECK(srp_wifi_csi_req_put(b, 3, &q) == 0);

    int8_t data[128];
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (int8_t)(i * 3 - 100);
    }
    srp_wifi_csi_t c = {.timestamp_us = 0xCAFEBABEu, .rssi = -71, .noise_floor = -95, .channel = 6, .second = 1,
                        .rate = 11, .flags = 1, .len = sizeof(data), .data = data};
    uint8_t out[SRP_WIFI_CSI_HDR_LEN + sizeof(data) + 4];
    memset(out, 0xCC, sizeof(out));
    CHECK(srp_wifi_csi_put(out, sizeof(out), &c) == SRP_WIFI_CSI_HDR_LEN + sizeof(data));
    CHECK(out[SRP_WIFI_CSI_HDR_LEN + sizeof(data)] == 0xCC);
    CHECK(out[0] == 0xBE && out[3] == 0xCA && out[4] == (uint8_t)-71 && out[5] == (uint8_t)-95);
    CHECK(out[6] == 6 && out[7] == 1 && out[8] == 11 && out[9] == 1 && out[10] == 128 && out[11] == 0);
    CHECK(memcmp(out + SRP_WIFI_CSI_HDR_LEN, data, sizeof(data)) == 0);

    srp_wifi_csi_t g;
    memset(&g, 0, sizeof(g));
    CHECK(srp_wifi_csi_get(out, SRP_WIFI_CSI_HDR_LEN + sizeof(data), &g));
    CHECK(g.timestamp_us == 0xCAFEBABEu && g.rssi == -71 && g.noise_floor == -95 && g.channel == 6);
    CHECK(g.second == 1 && g.rate == 11 && g.flags == 1 && g.len == 128);
    CHECK(g.data == (const int8_t *)(out + SRP_WIFI_CSI_HDR_LEN));    /* points into the payload */
    CHECK(memcmp(g.data, data, sizeof(data)) == 0);

    /* bounds: shorter than the header, or than header + len */
    CHECK(!srp_wifi_csi_get(out, SRP_WIFI_CSI_HDR_LEN - 1, &g));
    CHECK(!srp_wifi_csi_get(out, 0, &g));
    CHECK(!srp_wifi_csi_get(out, SRP_WIFI_CSI_HDR_LEN + sizeof(data) - 1, &g));
    CHECK(srp_wifi_csi_get(out, sizeof(out), &g) && g.len == 128);    /* longer: extra bytes ignored */
    CHECK(srp_wifi_csi_put(out, SRP_WIFI_CSI_HDR_LEN + sizeof(data) - 1, &c) == 0);
    CHECK(srp_wifi_csi_put(out, SRP_WIFI_CSI_HDR_LEN - 1, &c) == 0);

    /* no CSI bytes: a header alone is a whole record */
    c.len = 0;
    c.data = NULL;
    CHECK(srp_wifi_csi_put(out, sizeof(out), &c) == SRP_WIFI_CSI_HDR_LEN);
    CHECK(srp_wifi_csi_get(out, SRP_WIFI_CSI_HDR_LEN, &g) && g.len == 0);
    c.len = 4;                                                        /* length without data: refused */
    CHECK(srp_wifi_csi_put(out, sizeof(out), &c) == 0);

    /* the largest record the C5 sends (600 bytes of CSI) fits one frame with room to spare */
    CHECK(SRP_WIFI_CSI_HDR_LEN + 600 < SRP_MAX_PAYLOAD);
    uint8_t *big = malloc(SRP_WIFI_CSI_HDR_LEN + 600);
    int8_t *bd = calloc(600, 1);
    CHECK(big && bd);
    if (big && bd) {
        c.len = 600;
        c.data = bd;
        CHECK(srp_wifi_csi_put(big, SRP_WIFI_CSI_HDR_LEN + 600, &c) == SRP_WIFI_CSI_HDR_LEN + 600);
        CHECK(srp_wifi_csi_get(big, SRP_WIFI_CSI_HDR_LEN + 600, &g) && g.len == 600);
    }
    free(big);
    free(bd);
}

static void test_ping_config(void)
{
    srp_wifi_ping_req_t q = {.interval_ms = 0x0102, .size = 56, .count = 10, .timeout_ms = 0x0304};
    memcpy(q.target, "\x08\x08\x04\x04", 4);
    uint8_t b[16];
    CHECK(srp_wifi_ping_req_put(b, sizeof(b), &q) == SRP_WIFI_PING_REQ_LEN);
    CHECK(memcmp(b, q.target, 4) == 0 && b[4] == 2 && b[5] == 1 && b[6] == 56 && b[7] == 0);
    CHECK(b[8] == 10 && b[9] == 0 && b[10] == 4 && b[11] == 3);
    srp_wifi_ping_req_t r;
    CHECK(srp_wifi_ping_req_get(b, SRP_WIFI_PING_REQ_LEN, &r));
    CHECK(memcmp(r.target, q.target, 4) == 0 && r.interval_ms == 0x0102 && r.size == 56 && r.count == 10);
    CHECK(r.timeout_ms == 0x0304);
    CHECK(!srp_wifi_ping_req_get(b, SRP_WIFI_PING_REQ_LEN - 1, &r));
    CHECK(srp_wifi_ping_req_put(b, SRP_WIFI_PING_REQ_LEN - 1, &q) == 0);

    srp_wifi_ping_t p = {.seq = 0x0A0B, .status = 1, .ttl = 64, .rtt_us = 123456, .rssi = -48, .channel = 161};
    CHECK(srp_wifi_ping_put(b, sizeof(b), &p) == SRP_WIFI_PING_LEN);
    CHECK(b[0] == 0x0B && b[1] == 0x0A && b[2] == 1 && b[3] == 64);
    CHECK(srp_get32(b + 4) == 123456 && b[8] == (uint8_t)-48 && b[9] == 161);
    srp_wifi_ping_t g;
    CHECK(srp_wifi_ping_get(b, SRP_WIFI_PING_LEN, &g));
    CHECK(g.seq == 0x0A0B && g.status == 1 && g.ttl == 64 && g.rtt_us == 123456 && g.rssi == -48 && g.channel == 161);
    CHECK(!srp_wifi_ping_get(b, SRP_WIFI_PING_LEN - 1, &g));
    CHECK(srp_wifi_ping_put(b, SRP_WIFI_PING_LEN - 1, &p) == 0);

    srp_wifi_config_t c = {.max_tx_dbm = -3, .flags = SRP_WIFI_CFG_PS, .country = {'U', 'S'}};
    CHECK(srp_wifi_config_put(b, sizeof(b), &c) == SRP_WIFI_CONFIG_LEN);
    CHECK(b[0] == (uint8_t)-3 && b[1] == 1 && b[2] == 'U' && b[3] == 'S');
    srp_wifi_config_t d;
    CHECK(srp_wifi_config_get(b, SRP_WIFI_CONFIG_LEN, &d));
    CHECK(d.max_tx_dbm == -3 && d.flags == 1 && d.country[0] == 'U' && d.country[1] == 'S');
    CHECK(!srp_wifi_config_get(b, SRP_WIFI_CONFIG_LEN - 1, &d));
    CHECK(srp_wifi_config_get(b, sizeof(b), &d));
    CHECK(srp_wifi_config_put(b, SRP_WIFI_CONFIG_LEN - 1, &c) == 0);
}

static void test_strings(void)
{
    CHECK(strcmp(srp_wifi_band_str(1), "2.4 GHz") == 0);
    CHECK(strcmp(srp_wifi_band_str(14), "2.4 GHz") == 0);
    CHECK(strcmp(srp_wifi_band_str(15), "5 GHz") == 0);
    CHECK(strcmp(srp_wifi_band_str(36), "5 GHz") == 0);
    CHECK(strcmp(srp_wifi_band_str(177), "5 GHz") == 0);

    /* ESP-IDF v6.1's wifi_auth_mode_t values */
    CHECK(strcmp(srp_wifi_auth_str(0), "open") == 0);
    CHECK(strcmp(srp_wifi_auth_str(1), "WEP") == 0);
    CHECK(strcmp(srp_wifi_auth_str(2), "WPA-PSK") == 0);
    CHECK(strcmp(srp_wifi_auth_str(3), "WPA2-PSK") == 0);
    CHECK(strcmp(srp_wifi_auth_str(4), "WPA/WPA2-PSK") == 0);
    CHECK(strcmp(srp_wifi_auth_str(5), "WPA2-Enterprise") == 0);
    CHECK(strcmp(srp_wifi_auth_str(6), "WPA3-SAE") == 0);
    CHECK(strcmp(srp_wifi_auth_str(7), "WPA2/WPA3") == 0);
    CHECK(strcmp(srp_wifi_auth_str(8), "WAPI") == 0);
    CHECK(strcmp(srp_wifi_auth_str(9), "OWE") == 0);
    CHECK(strcmp(srp_wifi_auth_str(10), "WPA3-Ent-192") == 0);
    CHECK(strcmp(srp_wifi_auth_str(11), "?") == 0);                   /* placeholders in v6.1 */
    CHECK(strcmp(srp_wifi_auth_str(12), "?") == 0);
    CHECK(strcmp(srp_wifi_auth_str(13), "DPP") == 0);
    CHECK(strcmp(srp_wifi_auth_str(14), "WPA3-Enterprise") == 0);
    CHECK(strcmp(srp_wifi_auth_str(15), "WPA2/WPA3-Enterprise") == 0);
    CHECK(strcmp(srp_wifi_auth_str(16), "WPA-Enterprise") == 0);
    CHECK(strcmp(srp_wifi_auth_str(17), "unknown") == 0);
    CHECK(strcmp(srp_wifi_auth_str(18), "?") == 0);
    CHECK(strcmp(srp_wifi_auth_str(255), "?") == 0);
    for (unsigned i = 0; i < 256; i++) {                              /* never NULL, never empty */
        const char *s = srp_wifi_auth_str((uint8_t)i);
        CHECK(s && s[0]);
    }

    CHECK(strcmp(srp_wifi_phy_str(SRP_WIFI_PHY_11B), "802.11b") == 0);
    CHECK(strcmp(srp_wifi_phy_str(SRP_WIFI_PHY_11B | SRP_WIFI_PHY_11G), "802.11g") == 0);
    CHECK(strcmp(srp_wifi_phy_str(SRP_WIFI_PHY_11A), "802.11a") == 0);
    CHECK(strcmp(srp_wifi_phy_str(SRP_WIFI_PHY_11B | SRP_WIFI_PHY_11G | SRP_WIFI_PHY_11N), "802.11n") == 0);
    CHECK(strcmp(srp_wifi_phy_str(SRP_WIFI_PHY_11A | SRP_WIFI_PHY_11N | SRP_WIFI_PHY_11AC), "802.11ac") == 0);
    CHECK(strcmp(srp_wifi_phy_str(SRP_WIFI_PHY_11G | SRP_WIFI_PHY_11N | SRP_WIFI_PHY_11AX), "802.11ax") == 0);
    CHECK(strcmp(srp_wifi_phy_str(0x3F), "802.11ax") == 0);
    CHECK(strcmp(srp_wifi_phy_str(SRP_WIFI_PHY_LR), "LR") == 0);
    CHECK(strcmp(srp_wifi_phy_str(SRP_WIFI_PHY_LR | SRP_WIFI_PHY_11B), "802.11b") == 0);
    CHECK(strcmp(srp_wifi_phy_str(0), "?") == 0);
    CHECK(strcmp(srp_wifi_phy_str(0x80), "?") == 0);
}

/* The fixed lengths and the type numbers are the wire format: a change here breaks the Tab5. */
static void test_constants(void)
{
    CHECK(SRP_WIFI_SCAN_REQ_LEN == 5 && SRP_WIFI_SCAN_DONE_LEN == 3 && SRP_WIFI_SCAN_GET_REQ_LEN == 3);
    CHECK(SRP_WIFI_AP_LEN == 52 && SRP_WIFI_CONNECT_LEN == 106 && SRP_WIFI_STATUS_LEN == 74);
    CHECK(SRP_WIFI_FTM_REQ_LEN == 9 && SRP_WIFI_FTM_LEN == 20 && SRP_WIFI_CSI_REQ_LEN == 4);
    CHECK(SRP_WIFI_CSI_HDR_LEN == 12 && SRP_WIFI_PING_REQ_LEN == 12 && SRP_WIFI_PING_LEN == 10);
    CHECK(SRP_WIFI_CONFIG_LEN == 4);
    CHECK(SRP_T_WIFI_SCAN == 0x20 && SRP_T_WIFI_SCAN_GET == 0x21 && SRP_T_WIFI_CONNECT == 0x22);
    CHECK(SRP_T_WIFI_DISCONNECT == 0x23 && SRP_T_WIFI_STATE == 0x24 && SRP_T_WIFI_DATA == 0x25);
    CHECK(SRP_T_WIFI_FTM == 0x26 && SRP_T_WIFI_CSI == 0x27 && SRP_T_WIFI_PING == 0x28);
    CHECK(SRP_T_WIFI_CONFIG == 0x29);
    CHECK(SRP_WIFI_ETH_MIN == 14 && SRP_WIFI_ETH_MAX == 1514);
    /* a full Ethernet frame is one DATA payload */
    CHECK(SRP_WIFI_ETH_MAX <= SRP_MAX_PAYLOAD);
}

int main(void)
{
    test_constants();
    test_scan();
    test_ap();
    test_scan_page();
    test_connect();
    test_status();
    test_ftm();
    test_csi();
    test_ping_config();
    test_strings();
    return DONE();
}
