/* sapp_thread's plain-C layers: HDLC-lite and its FCS, the Spinel start check, the dataset TLV codec
 * and the table-entry decodings. The HDLC and Spinel vectors are sentinel-bootloader's (test_c5img.c,
 * PR 165: computed apart from that code, with OpenThread's hdlc.cpp FCS table) and the RCP version
 * string is the one the thread-rcp usb image answered on a XIAO ESP32-C5 (firmware/c5_thread_rcp). */
#include <string.h>
#include "spinel_link.h"
#include "thread_codec.h"
#include "t.h"

static uint8_t got[8][64];
static size_t got_len[8];
static int got_n;

static void on_frame(void *arg, const uint8_t *f, size_t len)
{
    (void)arg;
    if (got_n < 8 && len <= sizeof(got[0])) {
        memcpy(got[got_n], f, len);
        got_len[got_n++] = len;
    }
}

static int feed(const uint8_t *in, size_t n)
{
    static uint8_t buf[64];
    stl_hdlc_dec_t d;
    got_n = 0;
    stl_hdlc_dec_init(&d, buf, sizeof(buf));
    return stl_hdlc_dec_feed(&d, in, n, on_frame, NULL);
}

static void test_hdlc(void)
{
    /* PROP_VALUE_GET PROTOCOL_VERSION, tid 1: the launcher's request bytes. */
    const uint8_t msg[] = {0x81, 0x02, 0x01}, req1[] = {0x7e, 0x81, 0x02, 0x01, 0xc5, 0xb2, 0x7e};
    uint8_t out[64], m[8];
    CHECK(stl_hdlc_encode(msg, 3, out, sizeof(out)) == sizeof(req1) && !memcmp(out, req1, sizeof(req1)));
    CHECK(stl_msg_prop_get(m, sizeof(m), 1, STL_PROP_PROTOCOL_VERSION) == 3 && !memcmp(m, msg, 3));
    CHECK(stl_hdlc_encode(msg, 3, out, 6) == 0);                        /* no room */
    CHECK(stl_fcs(STL_FCS_INIT, req1 + 1, 5) == STL_FCS_GOOD);           /* frame + FCS gives the good residue */

    /* An answer: protocol 4.3. */
    const uint8_t ans[] = {0x7e, 0x81, 0x06, 0x01, 0x04, 0x03, 0xdb, 0x0a, 0x7e};
    CHECK(feed(ans, sizeof(ans)) == 1 && got_len[0] == 5 && !memcmp(got[0], ans + 1, 5));
    CHECK(feed(ans, sizeof(ans) - 1) == 0);                             /* no closing flag yet */
    uint8_t bad[sizeof(ans)];
    memcpy(bad, ans, sizeof(ans));
    bad[6] ^= 1;
    CHECK(feed(bad, sizeof(bad)) == 0);                                 /* FCS wrong */

    /* The ROM banner, the reset notification, an answer to tid 2 and one to tid 1, back to back. */
    const uint8_t noisy[] = "ESP-ROM:esp32c5-eco2-20250121\r\nrst:0x1 (POWERON)\r\n"
                            "\x7e\x80\x06\x00\x72\xfc\x57\x7e"
                            "\x7e\x82\x06\x01\x04\x03\x17\x17\x7e"
                            "\x7e\x81\x06\x01\x04\x03\xdb\x0a\x7e";
    CHECK(feed(noisy, sizeof(noisy) - 1) == 3);
    stl_msg_t sm;
    uint32_t st = 0;
    CHECK(stl_msg_parse(got[0], got_len[0], &sm) && stl_msg_is_reset(&sm, &st) && st == 114 && sm.tid == 0);
    CHECK(stl_msg_parse(got[1], got_len[1], &sm) && sm.tid == 2 && !stl_msg_is_reset(&sm, NULL));

    /* Escapes: major 0x7e, minor 0x13. Round trip of every byte value, split across feeds. */
    const uint8_t esc[] = {0x7e, 0x81, 0x06, 0x01, 0x7d, 0x5e, 0x7d, 0x33, 0xee, 0x17, 0x7e};
    CHECK(feed(esc, sizeof(esc)) == 1 && got[0][3] == 0x7e && got[0][4] == 0x13);
    uint8_t all[256], enc[STL_HDLC_MAX(256)], dbuf[300];
    for (int i = 0; i < 256; i++) {
        all[i] = (uint8_t)i;
    }
    size_t en = stl_hdlc_encode(all, 256, enc, sizeof(enc));
    CHECK(en > 258 && en <= STL_HDLC_MAX(256));
    stl_hdlc_dec_t d;
    stl_hdlc_dec_init(&d, dbuf, sizeof(dbuf));
    int frames = 0;
    for (size_t i = 0; i < en; i += 7) {
        frames += stl_hdlc_dec_feed(&d, enc + i, en - i < 7 ? en - i : 7, NULL, NULL);
    }
    CHECK(frames == 1 && d.frames == 1 && d.bad == 0 && !memcmp(dbuf, all, 256));
    stl_hdlc_dec_init(&d, dbuf, 100);                                    /* too long for the buffer */
    CHECK(stl_hdlc_dec_feed(&d, enc, en, NULL, NULL) == 0 && d.too_long == 1);
    const uint8_t flags[] = {0x7e, 0x7e, 0x7e};
    stl_hdlc_dec_init(&d, dbuf, sizeof(dbuf));
    CHECK(stl_hdlc_dec_feed(&d, flags, 3, NULL, NULL) == 0 && d.bad == 0);  /* empty frames are not errors */

    /* The reset command OpenThread sends: header 0x80 (tid 0), CMD_RESET, RESET_STACK. */
    CHECK(stl_msg_reset(m, sizeof(m), 0, STL_RESET_STACK) == 3 && m[0] == 0x80 && m[1] == 1 && m[2] == 2);
    CHECK(stl_msg_prop_get(m, sizeof(m), 0, 1) == 0 && stl_msg_prop_get(m, sizeof(m), 16, 1) == 0);
    CHECK(stl_msg_prop_get(m, sizeof(m), 6, STL_PROP_RADIO_CAPS) == 4 && m[2] == 0x8b && m[3] == 0x24);
}

/* A PROP_VALUE_IS frame (no HDLC) for the start check. */
static size_t is_frame(uint8_t *f, uint8_t tid, uint32_t prop, const uint8_t *val, size_t n)
{
    f[0] = (uint8_t)(0x80 | tid);
    f[1] = STL_CMD_PROP_VALUE_IS;
    size_t k = 2 + stl_pack_uint(f + 2, 4, prop);
    memcpy(f + k, val, n);
    return k + n;
}

static void take(stl_rcp_info_t *info, uint8_t tid, uint32_t prop, const uint8_t *val, size_t n)
{
    uint8_t f[128];
    stl_msg_t m;
    size_t len = is_frame(f, tid, prop, val, n);
    CHECK(stl_msg_parse(f, len, &m) && stl_rcp_take(info, &m));
}

#define ALL_CAPS 0x1FFu

static void good_rcp(stl_rcp_info_t *i)
{
    static const char ver[] = "openthread-esp32/fff9895c-b678a4f; esp32c5;  2026-12-07 23:51:27 UTC";
    const uint8_t proto[] = {4, 3}, caps[] = {34, 0x40, 0x41, 1}, api[] = {11}, minh[] = {4};
    uint8_t rc[4];
    size_t rcn = stl_pack_uint(rc, sizeof(rc), ALL_CAPS);
    memset(i, 0, sizeof(*i));
    take(i, 1, STL_PROP_PROTOCOL_VERSION, proto, 2);
    take(i, 2, STL_PROP_NCP_VERSION, (const uint8_t *)ver, sizeof(ver));
    take(i, 3, STL_PROP_CAPS, caps, sizeof(caps));
    take(i, 4, STL_PROP_RCP_API_VERSION, api, 1);
    take(i, 5, STL_PROP_RCP_MIN_HOST_API_VERSION, minh, 1);
    take(i, 6, STL_PROP_RADIO_CAPS, rc, rcn);
}

static void test_check(void)
{
    const char *host = "openthread-esp32/fff9895c82-b678a4f; esp32p4; 2026-12-08 10:00:00 UTC";
    char msg[200];
    stl_rcp_info_t i;
    good_rcp(&i);
    CHECK(i.have_proto && i.proto_major == 4 && i.proto_minor == 3 && i.cap_radio && i.cap_api && i.cap_min_host);
    CHECK(!strcmp(i.ncp, "openthread-esp32/fff9895c-b678a4f; esp32c5;  2026-12-07 23:51:27 UTC"));
    CHECK(stl_rcp_check(&i, host, ALL_CAPS, true, msg, sizeof(msg)) == STL_RCP_OK && msg[0] == 0);

    char a[24], b[24];
    CHECK(stl_version_commits(host, a, sizeof(a), b, sizeof(b)) && !strcmp(a, "fff9895c82") && !strcmp(b, "b678a4f"));
    CHECK(!stl_version_commits("openthread-esp32/abc; x", a, sizeof(a), b, sizeof(b)));
    CHECK(!stl_version_commits("no slash", a, sizeof(a), b, sizeof(b)));
    CHECK(stl_same_commit("fff9895c", "fff9895c82d7") && !stl_same_commit("fff9895", "fff9896c") &&
          !stl_same_commit("fff98", "fff98"));

    /* Another OpenThread commit: refused when strict, a warning otherwise. */
    const char *other = "openthread-esp32/fff9895c82-c0ffee1; esp32p4; 2026-12-08";
    CHECK(stl_rcp_check(&i, other, ALL_CAPS, true, msg, sizeof(msg)) == STL_RCP_BUILD && strstr(msg, "c0ffee1"));
    CHECK(stl_rcp_check(&i, other, ALL_CAPS, false, msg, sizeof(msg)) == STL_RCP_OK && strstr(msg, "b678a4f"));

    stl_rcp_info_t x = i;
    x.proto_minor = 2;
    CHECK(stl_rcp_check(&x, host, ALL_CAPS, true, msg, sizeof(msg)) == STL_RCP_PROTOCOL && strstr(msg, "4.2"));
    x = i;
    x.cap_radio = false;
    CHECK(stl_rcp_check(&x, host, ALL_CAPS, true, msg, sizeof(msg)) == STL_RCP_NOT_RCP);
    x = i;
    x.api = 3;
    CHECK(stl_rcp_check(&x, host, ALL_CAPS, true, msg, sizeof(msg)) == STL_RCP_API_OLD);
    x = i;
    x.min_host = 12;
    CHECK(stl_rcp_check(&x, host, ALL_CAPS, true, msg, sizeof(msg)) == STL_RCP_HOST_OLD);
    x = i;
    x.radio_caps = ALL_CAPS & ~(1u << 6);
    CHECK(stl_rcp_check(&x, host, ALL_CAPS, true, msg, sizeof(msg)) == STL_RCP_RADIO_CAPS && strstr(msg, "tx-timing"));
    memset(&x, 0, sizeof(x));
    CHECK(stl_rcp_check(&x, host, ALL_CAPS, true, msg, sizeof(msg)) == STL_RCP_NO_ANSWER);
    CHECK(stl_rcp_check(NULL, host, ALL_CAPS, true, NULL, 0) == STL_RCP_NO_ANSWER);

    uint32_t v;
    size_t at = 0;
    uint8_t p[5];
    CHECK(stl_pack_uint(p, sizeof(p), 0xFFFFFFFFu) == 5);
    CHECK(stl_unpack_uint(p, 5, &at, &v) && v == 0xFFFFFFFFu && at == 5);
    at = 0;
    CHECK(!stl_unpack_uint(p, 3, &at, &v));                             /* cut short */
}

static void test_dataset(void)
{
    /* A dataset built by hand from the TLV layout of Thread 1.4 section 8.10 (the fields `ot-ctl dataset
     * init new` prints, with a made-up key): channel 15, PAN 0xc64e, "OpenThread-c64e", mask 11 to 26. */
    const char *hex =
        "0e080000000000010000000300000f35060004001fffe0020811111111222222220708fdad70bfe5aa15dd051000112233"
        "445566778899aabbccddeeff030f4f70656e5468726561642d633634650102c64e04108c2b7d9e5e5c8f7c66d6ac3e51"
        "1a7d930c0402a0f7f8";
    uint8_t t[THC_TLVS_MAX], t2[THC_TLVS_MAX];
    int n = thc_hex_to_bin(hex, t, sizeof(t));
    CHECK(n == (int)strlen(hex) / 2);
    thc_dataset_t ds;
    CHECK(thc_parse_for_join(t, (size_t)n, &ds) == THC_OK);
    CHECK(ds.channel == 15 && ds.channel_page == 0 && ds.pan_id == 0xc64e && !strcmp(ds.name, "OpenThread-c64e"));
    CHECK(ds.active_seconds == 1 && ds.active_ticks == 0 && !ds.active_authoritative);
    CHECK(ds.has_channel_mask && ds.channel_mask == 0x07FFF800u);       /* channels 11 to 26 */
    CHECK(ds.network_key[0] == 0x00 && ds.network_key[15] == 0xff && ds.mesh_local[0] == 0xfd);
    CHECK(ds.has_policy && ds.rotation_hours == 672 && ds.policy_len == 4 && ds.policy_flags[0] == 0xf7);
    CHECK(ds.unknown == 0);

    /* Formatting gives TLVs that parse to the same fields. */
    size_t m = thc_format(&ds, t2, sizeof(t2));
    thc_dataset_t ds2;
    CHECK(m == (size_t)n && thc_parse(t2, m, &ds2) == THC_OK && !memcmp(&ds, &ds2, sizeof(ds)));
    char h2[2 * THC_TLVS_MAX + 1];
    CHECK(thc_bin_to_hex(t2, m, h2, sizeof(h2)) == 2 * m);
    CHECK(thc_bin_to_hex(t2, m, h2, 2 * m) == 0);

    /* The description never holds the key or the PSKc. */
    char line[300];
    CHECK(thc_describe(&ds, line, sizeof(line)) > 0);
    CHECK(strstr(line, "OpenThread-c64e") && strstr(line, "network key set") && strstr(line, "PSKc set"));
    CHECK(!strstr(line, "00112233") && !strstr(line, "8899aabb") && !strstr(line, "8c2b7d9e"));
    thc_dataset_t odd = ds;
    memcpy(odd.name, "a\"b\x01", 5);
    CHECK(thc_describe(&odd, line, sizeof(line)) > 0 && strstr(line, "\\x01"));

    /* Bad input. */
    CHECK(thc_hex_to_bin("0e0", t, sizeof(t)) == -1 && thc_hex_to_bin("zz", t, sizeof(t)) == -1);
    CHECK(thc_hex_to_bin("0e 08:00-01", t, sizeof(t)) == 4);
    CHECK(thc_hex_to_bin("0011", t, 1) == -1);
    const uint8_t cut[] = {0x00, 0x03, 0x00, 0x0f};                     /* channel TLV cut short */
    CHECK(thc_parse(cut, sizeof(cut), &ds2) == THC_ERR_TLV);
    const uint8_t wrong[] = {0x01, 0x03, 0x12, 0x34, 0x00};             /* PAN ID of 3 bytes */
    CHECK(thc_parse(wrong, sizeof(wrong), &ds2) == THC_ERR_TLV);
    const uint8_t ext[] = {0x01, 0xff, 0x00, 0x02};                     /* extended length */
    CHECK(thc_parse(ext, sizeof(ext), &ds2) == THC_ERR_TLV);
    const uint8_t only_pan[] = {0x01, 0x02, 0x12, 0x34, 0x99, 0x01, 0x00};
    CHECK(thc_parse(only_pan, sizeof(only_pan), &ds2) == THC_OK && ds2.unknown == 1 && ds2.pan_id == 0x1234);
    CHECK(thc_parse_for_join(only_pan, sizeof(only_pan), &ds2) == THC_ERR_MISSING);
    CHECK(thc_parse(t, THC_TLVS_MAX + 1, &ds2) == THC_ERR_LONG);
    thc_dataset_t big = ds;
    big.active_seconds = 1ull << 48;
    CHECK(thc_format(&big, t2, sizeof(t2)) == 0);
    CHECK(thc_format(&ds, t2, 20) == 0);
}

static void test_tables(void)
{
    CHECK(thc_rloc_router(0xfc00) == 63 && thc_rloc_child(0xfc00) == 0);
    CHECK(thc_rloc_router(0x5c01) == 23 && thc_rloc_child(0x5c01) == 1 && thc_router_rloc(23) == 0x5c00);
    CHECK(thc_link_quality(21) == 3 && thc_link_quality(20) == 2 && thc_link_quality(11) == 2 &&
          thc_link_quality(10) == 1 && thc_link_quality(3) == 1 && thc_link_quality(2) == 0);
    CHECK(thc_link_margin(-70, -100) == 30 && thc_link_margin(127, -100) == 0 && thc_link_margin(-105, -100) == 0);
}

int main(void)
{
    test_hdlc();
    test_check();
    test_dataset();
    test_tables();
    return DONE();
}
