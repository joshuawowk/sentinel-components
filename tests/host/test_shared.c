#include <string.h>
#include "sn_shared.h"
#include "t.h"

static uint8_t b[SN_SHARED_SIZE];

static void test_crc(void)
{
    /* The standard check value of CRC-32/ISO-HDLC. */
    CHECK(sn_shared_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);
    CHECK(sn_shared_crc32(NULL, 0) == 0);
}

static void test_round_trip(void)
{
    sn_shared_kv_t kv[] = {
        {"wifi_ssid", "755 BPRA"}, {"wifi_pass", "a=b c\"d"}, {"tz_h", "-5"}, {"bright", "70"}, {"empty", ""},
    };
    int n = sn_shared_encode(kv, 5, b, sizeof(b));
    CHECK(n > (int)SN_SHARED_HDR);
    CHECK(sn_shared_block_len(b, SN_SHARED_HDR) == (size_t)n);
    CHECK(sn_shared_valid(b, (size_t)n));
    CHECK(sn_shared_valid(b, sizeof(b)));             /* trailing bytes after the block are fine */
    char v[64];
    CHECK(sn_shared_get(b, (size_t)n, "wifi_ssid", v, sizeof(v)) && !strcmp(v, "755 BPRA"));
    CHECK(sn_shared_get(b, (size_t)n, "wifi_pass", v, sizeof(v)) && !strcmp(v, "a=b c\"d"));
    CHECK(sn_shared_get(b, (size_t)n, "tz_h", v, sizeof(v)) && !strcmp(v, "-5"));
    CHECK(sn_shared_get(b, (size_t)n, "empty", v, sizeof(v)) && !strcmp(v, ""));
    CHECK(!sn_shared_get(b, (size_t)n, "wifi", v, sizeof(v)) && !strcmp(v, ""));     /* no prefix match */
    CHECK(!sn_shared_get(b, (size_t)n, "bright", v, 2) && !strcmp(v, ""));           /* "70" needs 3 */
    CHECK(sn_shared_get(b, (size_t)n, "bright", v, 3) && !strcmp(v, "70"));

    size_t pos = 0;
    const char *k, *val;
    int count = 0;
    while (sn_shared_next(b, (size_t)n, &pos, &k, &val)) {
        CHECK(!strcmp(k, kv[count].key) && !strcmp(val, kv[count].val));
        count++;
    }
    CHECK(count == 5);
}

static void test_empty(void)
{
    int n = sn_shared_encode(NULL, 0, b, sizeof(b));
    CHECK(n == (int)SN_SHARED_HDR);
    CHECK(sn_shared_valid(b, (size_t)n));
    size_t pos = 0;
    CHECK(!sn_shared_next(b, (size_t)n, &pos, NULL, NULL));
    char v[8];
    CHECK(!sn_shared_get(b, (size_t)n, "tz_h", v, sizeof(v)));
}

static void test_encode_refuses(void)
{
    char longval[SN_SHARED_VAL_MAX + 2];
    memset(longval, 'x', sizeof(longval) - 1);
    longval[sizeof(longval) - 1] = 0;
    sn_shared_kv_t bad[][1] = {
        {{"", "v"}}, {{"Wifi", "v"}}, {{"a-b", "v"}}, {{"sixteen_chars_xx", "v"}}, {{"k", longval}}, {{NULL, "v"}}, {{"k", NULL}},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(sn_shared_encode(bad[i], 1, b, sizeof(b)) == -1);
    }
    longval[SN_SHARED_VAL_MAX] = 0;                    /* exactly the maximum is fine */
    sn_shared_kv_t ok = {"fifteen_chars_x", longval};
    CHECK(sn_shared_encode(&ok, 1, b, sizeof(b)) > 0);
    CHECK(sn_shared_encode(&ok, 1, b, 20) == -1);      /* does not fit */
    CHECK(sn_shared_encode(&ok, 1, b, 11) == -1);      /* not even the header */
    /* 40 pairs of 15 + 127 bytes (plus NULs) need more than 4 KiB. */
    sn_shared_kv_t many[40];
    for (int i = 0; i < 40; i++) {
        many[i] = ok;
    }
    static uint8_t big[2 * SN_SHARED_SIZE];
    CHECK(sn_shared_encode(many, 40, big, sizeof(big)) == -1);
}

static void test_rejects_damage(void)
{
    sn_shared_kv_t kv[] = {{"wifi_ssid", "net"}, {"wifi_pass", "secret12"}};
    int n = sn_shared_encode(kv, 2, b, sizeof(b));
    char v[16];
    CHECK(sn_shared_valid(b, (size_t)n));
    CHECK(!sn_shared_valid(b, (size_t)n - 1));         /* cut short */
    CHECK(!sn_shared_valid(b, 4));
    for (int i = 0; i < n; i++) {                      /* any one flipped bit is caught */
        b[i] ^= 0x10;
        CHECK(!sn_shared_valid(b, (size_t)n));
        CHECK(!sn_shared_get(b, (size_t)n, "wifi_ssid", v, sizeof(v)));
        b[i] ^= 0x10;
    }
    CHECK(sn_shared_valid(b, (size_t)n));
    b[4] = 2;                                          /* a later version is not read */
    CHECK(sn_shared_block_len(b, (size_t)n) == 0 && !sn_shared_valid(b, (size_t)n));
    b[4] = 1;
    memset(b, 0xFF, sizeof(b));                        /* an erased sector */
    CHECK(sn_shared_block_len(b, sizeof(b)) == 0 && !sn_shared_valid(b, sizeof(b)));
    CHECK(!sn_shared_valid(NULL, 0));
}

/* A block whose CRC matches but whose body breaks the pair rules is still refused. */
static void test_rejects_bad_body(void)
{
    static const char *bodies[] = {"key", "Key\0v", "k\0unterminated", "\0v"};
    static const size_t lens[] = {3, 6, 14, 3};
    for (size_t i = 0; i < 4; i++) {
        memcpy(b, "SNSH\x01\x00", 6);
        b[6] = (uint8_t)lens[i];
        b[7] = 0;
        memcpy(b + SN_SHARED_HDR, bodies[i], lens[i]);
        uint32_t c = sn_shared_crc32(b + SN_SHARED_HDR, lens[i]);
        b[8] = (uint8_t)c;
        b[9] = (uint8_t)(c >> 8);
        b[10] = (uint8_t)(c >> 16);
        b[11] = (uint8_t)(c >> 24);
        CHECK(sn_shared_block_len(b, SN_SHARED_HDR) == SN_SHARED_HDR + lens[i]);
        CHECK(!sn_shared_valid(b, SN_SHARED_HDR + lens[i]));
    }
    b[6] = 0xFF;                                       /* a body length past the sector */
    b[7] = 0x0F;
    CHECK(sn_shared_block_len(b, SN_SHARED_HDR) == 0);
}

int main(void)
{
    test_crc();
    test_round_trip();
    test_empty();
    test_encode_refuses();
    test_rejects_damage();
    test_rejects_bad_body();
    return DONE();
}
