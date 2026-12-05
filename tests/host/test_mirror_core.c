/* sapp_mirror/mirror_core.c: input lines, Basic passwords, lockout, frame hash. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "mirror_core.h"
#include "t.h"

static void test_parse(void)
{
    mi_input_t in;
    CHECK(mi_parse("tap 10 20 100", 1280, 720, &in) && in.kind == MI_TAP && in.x0 == 10 && in.y0 == 20 &&
          in.x1 == 10 && in.y1 == 20 && in.ms == 100);
    CHECK(mi_parse("tap 0 0 0\n", 1280, 720, &in) && in.ms == MI_MS_MIN);
    CHECK(mi_parse("tap 1279 719 999999", 1280, 720, &in) && in.ms == MI_MS_MAX);
    CHECK(!mi_parse("tap 1280 10 100", 1280, 720, &in));       /* off the screen */
    CHECK(!mi_parse("tap 10 720 100", 1280, 720, &in));
    CHECK(mi_parse("tap 10 1000 100", 720, 1280, &in));         /* portrait */
    CHECK(!mi_parse("tap -1 10 100", 1280, 720, &in));
    CHECK(!mi_parse("tap +1 10 100", 1280, 720, &in));
    CHECK(!mi_parse("tap 01 10 100", 1280, 720, &in));          /* leading zero */
    CHECK(!mi_parse("tap 1 10 1000000", 1280, 720, &in));       /* 7 digits */
    CHECK(!mi_parse("tap 1 10", 1280, 720, &in));               /* too few */
    CHECK(!mi_parse("tap 1 10 100 5", 1280, 720, &in));         /* too many */
    CHECK(!mi_parse("tap 1 10 100 ", 1280, 720, &in));          /* trailing space */
    CHECK(!mi_parse("tap  1 10 100", 1280, 720, &in));          /* double space */
    CHECK(!mi_parse("tap 1 10 100\n\n", 1280, 720, &in));
    CHECK(!mi_parse("tap 1 10 100\r\n", 1280, 720, &in));
    CHECK(!mi_parse("tap 1x 10 100", 1280, 720, &in));
    CHECK(!mi_parse("tapx 1 10 100", 1280, 720, &in));
    CHECK(!mi_parse("TAP 1 10 100", 1280, 720, &in));
    CHECK(!mi_parse("", 1280, 720, &in));
    CHECK(!mi_parse("\n", 1280, 720, &in));
    CHECK(!mi_parse(NULL, 1280, 720, &in));

    CHECK(mi_parse("drag 100 200 300 400 250", 1280, 720, &in) && in.kind == MI_DRAG && in.x0 == 100 &&
          in.y0 == 200 && in.x1 == 300 && in.y1 == 400 && in.ms == 250);
    CHECK(!mi_parse("drag 100 200 1300 400 250", 1280, 720, &in));
    CHECK(!mi_parse("drag 100 200 300 400", 1280, 720, &in));

    CHECK(mi_parse("key 4 0", 1280, 720, &in) && in.kind == MI_KEY && in.usage == 4 && in.mods == 0);
    CHECK(mi_parse("key 231 255", 1280, 720, &in) && in.usage == 0xE7 && in.mods == 0xFF);
    CHECK(!mi_parse("key 3 0", 1280, 720, &in));
    CHECK(!mi_parse("key 232 0", 1280, 720, &in));
    CHECK(!mi_parse("key 4 256", 1280, 720, &in));
    CHECK(!mi_parse("key 0x04 0", 1280, 720, &in));
    CHECK(!mi_parse("key 4", 1280, 720, &in));

    char longline[100];
    memset(longline, '1', sizeof(longline) - 1);
    longline[sizeof(longline) - 1] = 0;
    memcpy(longline, "tap ", 4);
    CHECK(!mi_parse(longline, 1280, 720, &in));
    CHECK(!mi_parse("swipe 1 2 3 4 5", 1280, 720, &in));
}

static void test_body(void)
{
    mi_input_t in[MI_BATCH_MAX];
    CHECK(mi_parse_body("key 4 0", 1280, 720, in, MI_BATCH_MAX) == 1 && in[0].usage == 4);
    CHECK(mi_parse_body("key 4 0\nkey 5 2\n", 1280, 720, in, MI_BATCH_MAX) == 2 && in[1].usage == 5 &&
          in[1].mods == 2);
    CHECK(mi_parse_body("key 4 0\ntap 1 2 50\nkey 6 0", 1280, 720, in, MI_BATCH_MAX) == 3 && in[1].kind == MI_TAP);
    CHECK(mi_parse_body("tap 1 2 50\ndrag 1 2 3 4 50", 1280, 720, in, MI_BATCH_MAX) == -1);  /* two gestures */
    CHECK(mi_parse_body("key 4 0\n\nkey 5 0", 1280, 720, in, MI_BATCH_MAX) == -1);           /* empty line */
    CHECK(mi_parse_body("key 4 0\nkey 3 0", 1280, 720, in, MI_BATCH_MAX) == -1);              /* one bad line */
    CHECK(mi_parse_body("key 4 0\r\n", 1280, 720, in, MI_BATCH_MAX) == -1);
    CHECK(mi_parse_body("", 1280, 720, in, MI_BATCH_MAX) == -1);
    CHECK(mi_parse_body("\n", 1280, 720, in, MI_BATCH_MAX) == -1);
    CHECK(mi_parse_body(NULL, 1280, 720, in, MI_BATCH_MAX) == -1);
    CHECK(mi_parse_body("key 4 0\nkey 5 0", 1280, 720, in, 1) == -1);                        /* more than max */
    char many[17 * 8 + 1] = "";
    for (int i = 0; i < 17; i++) {
        strcat(many, "key 4 0\n");
    }
    CHECK(mi_parse_body(many, 1280, 720, in, MI_BATCH_MAX) == -1);                            /* 17 lines */
    many[16 * 8] = 0;
    CHECK(mi_parse_body(many, 1280, 720, in, MI_BATCH_MAX) == 16);
    char big[MI_BODY_MAX + 2];
    memset(big, 'k', sizeof(big) - 1);
    big[sizeof(big) - 1] = 0;
    CHECK(mi_parse_body(big, 1280, 720, in, MI_BATCH_MAX) == -1);
}

/* "SCHEME base64(raw)" into out. The headers are made here rather than written out, so the test
 * holds no strings that look like stored credentials. */
static const char *auth_header(char *out, const char *scheme, const char *raw, size_t n, bool pad)
{
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o = out + strlen(strcpy(out, scheme));
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)(uint8_t)raw[i] << 16;
        v |= i + 1 < n ? (uint32_t)(uint8_t)raw[i + 1] << 8 : 0;
        v |= i + 2 < n ? (uint8_t)raw[i + 2] : 0;
        *o++ = tab[(v >> 18) & 63];
        *o++ = tab[(v >> 12) & 63];
        *o++ = i + 1 < n ? tab[(v >> 6) & 63] : (pad ? '=' : 0);
        *o++ = i + 2 < n ? tab[v & 63] : (pad ? '=' : 0);
    }
    *o = 0;
    return out;
}
#define HDR(scheme, raw) auth_header(h, scheme, raw, strlen(raw), true)

static void test_basic(void)
{
    char p[32], h[600];
    const char *pw = "pass word";
    char raw[48];
    snprintf(raw, sizeof(raw), "user:%s", pw);
    CHECK(mi_basic_password(HDR("Basic ", raw), p, sizeof(p)) && !strcmp(p, pw));
    CHECK(mi_basic_password(HDR("basic   ", raw), p, sizeof(p)) && !strcmp(p, pw));      /* any case, spaces */
    CHECK(mi_basic_password(auth_header(h, "BASIC ", raw, strlen(raw), false), p, sizeof(p)) && !strcmp(p, pw));
    CHECK(mi_basic_password(HDR("Basic ", ":a:b"), p, sizeof(p)) && !strcmp(p, "a:b"));   /* colon in it */
    CHECK(mi_basic_password(HDR("Basic ", "u:"), p, sizeof(p)) && !strcmp(p, ""));        /* empty */
    CHECK(!mi_basic_password(HDR("Basic ", "nocolon"), p, sizeof(p)));
    CHECK(!mi_basic_password(HDR("Bearer ", raw), p, sizeof(p)));
    HDR("Basic ", raw);
    h[10] = '*';                                                                         /* not base64 */
    CHECK(!mi_basic_password(h, p, sizeof(p)));
    CHECK(!mi_basic_password("Basi", p, sizeof(p)));
    CHECK(!mi_basic_password(NULL, p, sizeof(p)));
    snprintf(raw, sizeof(raw), "u:%s", pw);                                              /* 9 bytes + NUL */
    CHECK(!mi_basic_password(HDR("Basic ", raw), p, 9));
    CHECK(mi_basic_password(HDR("Basic ", raw), p, 10) && !strcmp(p, pw));
    CHECK(!mi_basic_password(auth_header(h, "Basic ", "u:a\0b", 5, true), p, sizeof(p))); /* a NUL inside */
    char big[300];
    memset(big, 'x', sizeof(big) - 1);
    big[1] = ':';
    big[sizeof(big) - 1] = 0;
    CHECK(!mi_basic_password(HDR("Basic ", big), p, sizeof(p)));                        /* longer than the decoder takes */
}

static void test_lockout(void)
{
    mi_lockout_t l;
    mi_lockout_init(&l);
    int64_t t = 1000000;
    for (int i = 0; i < 4; i++) {
        CHECK(!mi_lockout_fail(&l, t + i * 1000000LL));
    }
    CHECK(!mi_lockout_blocked(&l, t + 4000000));
    CHECK(mi_lockout_fail(&l, t + 4000000));
    CHECK(mi_lockout_blocked(&l, t + 5000000));
    CHECK(mi_lockout_retry_s(&l, t + 5000000) == 59);
    CHECK(!mi_lockout_blocked(&l, t + 64000000));
    CHECK(mi_lockout_retry_s(&l, t + 64000000) == 0);

    /* spread over more than a minute: no block */
    mi_lockout_init(&l);
    for (int i = 0; i < 10; i++) {
        CHECK(!mi_lockout_fail(&l, t + i * 20000000LL));
    }
    /* a right password forgets the wrong ones */
    mi_lockout_init(&l);
    for (int i = 0; i < 4; i++) {
        mi_lockout_fail(&l, t + i);
    }
    mi_lockout_ok(&l);
    CHECK(!mi_lockout_fail(&l, t + 10));
    CHECK(!mi_lockout_blocked(&l, t + 11));
}

static void test_peers(void)
{
    mi_peers_t p;
    mi_peers_clear(&p);
    uint8_t a[16] = {192, 168, 1, 10}, b[16] = {192, 168, 1, 11}, z[16] = {0};
    CHECK(!mi_peers_has(&p, a));
    CHECK(!mi_peers_has(&p, z));            /* an empty slot is not the all-zero address */
    mi_peers_add(&p, a, 100);
    CHECK(mi_peers_has(&p, a));
    CHECK(!mi_peers_has(&p, b));
    mi_peers_drop(&p, a);                   /* a wrong password from a trusted peer */
    CHECK(!mi_peers_has(&p, a));
    /* Full: the oldest makes room. */
    for (int i = 0; i < MI_PEERS; i++) {
        uint8_t x[16] = {10, 0, 0, (uint8_t)i};
        mi_peers_add(&p, x, 200 + i);
    }
    uint8_t first[16] = {10, 0, 0, 0}, second[16] = {10, 0, 0, 1};
    mi_peers_add(&p, first, 300);           /* seen again: now the newest */
    mi_peers_add(&p, a, 400);
    CHECK(mi_peers_has(&p, a));
    CHECK(mi_peers_has(&p, first));
    CHECK(!mi_peers_has(&p, second));
    mi_peers_add(&p, a, 500);               /* no duplicate slot */
    int n = 0;
    for (int i = 0; i < MI_PEERS; i++) {
        n += p.seen_us[i] && memcmp(p.addr[i], a, 16) == 0;
    }
    CHECK(n == 1);
}

static void test_hash(void)
{
    uint32_t a[4] = {1, 2, 3, 4}, b[4] = {1, 2, 3, 5};
    CHECK(mi_hash(a, 4) != mi_hash(b, 4));
    CHECK(mi_hash(a, 4) == mi_hash(a, 4));
    CHECK(mi_hash(a, 0) != 0);
    uint32_t z[1024] = {0};
    CHECK(mi_hash(z, 1024) != 0);
}

int main(void)
{
    test_parse();
    test_body();
    test_basic();
    test_lockout();
    test_peers();
    test_hash();
    return DONE();
}
