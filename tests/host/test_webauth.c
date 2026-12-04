/* Web control's sign-in (sn_webauth, shared with sentinel-bootloader): SHA-256, HMAC and PBKDF2
 * against published vectors (FIPS 180-4, RFC 4231, RFC 7914), the password record, tokens, CSRF
 * tokens and the lockout. */
#include "sn_webauth.h"
#include <stdlib.h>
#include <string.h>
#include "t.h"

#define CHECK_EQ(a, b) CHECK((long long)(a) == (long long)(b))

static void hex_of(const uint8_t *b, size_t n, char *out)
{
    sn_wa_hex(b, n, out);
}

static void test_hashes(void)
{
    uint8_t h[32];
    char x[65];
    sn_wa_sha256("", 0, h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    sn_wa_sha256("abc", 3, h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    static const char two[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sn_wa_sha256(two, strlen(two), h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    char *a = malloc(1000);
    memset(a, 'a', 1000);
    sn_wa_sha256(a, 1000, h);
    free(a);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"));

    /* RFC 4231 cases 1, 2 and 6 (a key longer than a block). */
    uint8_t k1[20];
    memset(k1, 0x0b, sizeof(k1));
    sn_wa_hmac(k1, sizeof(k1), "Hi There", 8, h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));
    sn_wa_hmac((const uint8_t *)"Jefe", 4, "what do ya want for nothing?", 28, h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    uint8_t k6[131];
    memset(k6, 0xaa, sizeof(k6));
    static const char m6[] = "Test Using Larger Than Block-Size Key - Hash Key First";
    sn_wa_hmac(k6, sizeof(k6), m6, strlen(m6), h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));

    /* PBKDF2-HMAC-SHA256: RFC 7914 section 11 (first 32 bytes), and two common vectors. */
    sn_wa_pbkdf2("passwd", 6, (const uint8_t *)"salt", 4, 1, h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"));
    sn_wa_pbkdf2("password", 8, (const uint8_t *)"salt", 4, 1, h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"));
    sn_wa_pbkdf2("password", 8, (const uint8_t *)"salt", 4, 4096, h);
    hex_of(h, 32, x);
    CHECK(!strcmp(x, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"));
}

static void test_password(void)
{
    uint8_t salt[16];
    for (int i = 0; i < 16; i++) {
        salt[i] = (uint8_t)i;
    }
    char rec[SN_PW_REC_MAX + 1];
    CHECK(!sn_pw_acceptable("short"));
    CHECK(!sn_pw_acceptable("tab\there!"));
    CHECK(!sn_pw_acceptable(NULL));
    CHECK(sn_pw_acceptable("correct horse"));
    CHECK(!sn_pw_make("short", salt, SN_PW_ITERATIONS, rec, sizeof(rec)));
    CHECK(sn_pw_make("correct horse", salt, SN_PW_ITERATIONS, rec, sizeof(rec)));
    /* The same as Python's hashlib.pbkdf2_hmac("sha256", b"correct horse", bytes(range(16)), 20000). */
    CHECK(!strcmp(rec, "p1$20000$000102030405060708090a0b0c0d0e0f$"
                       "f353b5100691ea4531a49c82821a088e2083178c2c6954a17a1ec53b3900da25"));
    CHECK(strlen(rec) <= SN_PW_REC_MAX);
    CHECK(sn_pw_check("correct horse", rec));
    CHECK(!sn_pw_check("correct horsE", rec));
    CHECK(!sn_pw_check("", rec));
    CHECK(!sn_pw_check("correct horse", ""));
    CHECK(!sn_pw_check("correct horse", "p1$0$000102030405060708090a0b0c0d0e0f$f353"));
    char bad[SN_PW_REC_MAX + 1];
    strcpy(bad, rec);
    bad[strlen(bad) - 1] ^= 1;                 /* one hash digit */
    CHECK(!sn_pw_check("correct horse", bad));
    CHECK(!sn_pw_make("correct horse", salt, SN_PW_ITERATIONS, rec, 20));     /* no room */

    /* The longest password and the most iterations still fit the record. */
    char longest[SN_PW_MAX + 1];
    memset(longest, 'x', SN_PW_MAX);
    longest[SN_PW_MAX] = 0;
    CHECK(sn_pw_make(longest, salt, 2, rec, sizeof(rec)));
    CHECK(sn_pw_check(longest, rec));
}

static void test_tokens(void)
{
    uint8_t key[32], other[32], id[8];
    for (int i = 0; i < 32; i++) {
        key[i] = (uint8_t)i;
        other[i] = (uint8_t)(i + 1);
    }
    for (int i = 0; i < 8; i++) {
        id[i] = (uint8_t)i;
    }
    char tok[SN_TOKEN_LEN + 1];
    sn_token_make(key, id, 100, tok);
    CHECK_EQ(strlen(tok), SN_TOKEN_LEN);
    /* HMAC-SHA256(bytes(range(32)), b"s1.0001020304050607.00000064"), from Python. */
    CHECK(!strcmp(tok, "s1.0001020304050607.00000064."
                       "238699357ed38ed97ac4521db566beb9d9dab0344c4b30eed1e6ea93e87eaa01"));
    CHECK(sn_token_valid(key, tok, 99));
    CHECK(!sn_token_valid(key, tok, 100));          /* expired */
    CHECK(!sn_token_valid(other, tok, 50));         /* another key: every session ended */
    char t2[SN_TOKEN_LEN + 1];
    strcpy(t2, tok);
    t2[27] = '9';                                   /* a later expiry, unsigned */
    CHECK(!sn_token_valid(key, t2, 50));
    strcpy(t2, tok);
    t2[5] = 'f';                                    /* another id */
    CHECK(!sn_token_valid(key, t2, 50));
    CHECK(!sn_token_valid(key, "", 50));
    CHECK(!sn_token_valid(key, NULL, 50));
    CHECK(!sn_token_valid(key, "s1.0001020304050607.00000064.", 50));

    char csrf[SN_CSRF_LEN + 1], csrf2[SN_CSRF_LEN + 1];
    sn_csrf_make(key, tok, csrf);
    CHECK_EQ(strlen(csrf), SN_CSRF_LEN);
    CHECK(sn_csrf_valid(key, tok, csrf));
    CHECK(!sn_csrf_valid(other, tok, csrf));
    sn_token_make(key, id, 101, t2);
    sn_csrf_make(key, t2, csrf2);
    CHECK(strcmp(csrf, csrf2) != 0);                /* one per session */
    CHECK(!sn_csrf_valid(key, t2, csrf));
    CHECK(!sn_csrf_valid(key, tok, ""));
    CHECK(!sn_csrf_valid(key, tok, NULL));
}

static void test_lockout(void)
{
    sn_lock_t l = {0};
    uint32_t now = 1000;
    for (int i = 0; i < SN_LOCK_FREE - 1; i++) {
        sn_lock_failed(&l, now);
        CHECK_EQ(sn_lock_wait(&l, now), 0);
    }
    sn_lock_failed(&l, now);                        /* the fifth in a row */
    CHECK_EQ(sn_lock_wait(&l, now), SN_LOCK_FIRST_S);
    CHECK_EQ(sn_lock_wait(&l, now + SN_LOCK_FIRST_S), 0);
    now += SN_LOCK_FIRST_S;
    sn_lock_failed(&l, now);
    CHECK_EQ(sn_lock_wait(&l, now), 2 * SN_LOCK_FIRST_S);
    for (int i = 0; i < 20; i++) {
        sn_lock_failed(&l, now);
    }
    CHECK_EQ(sn_lock_wait(&l, now), SN_LOCK_MAX_S);
    sn_lock_succeeded(&l);
    CHECK_EQ(sn_lock_wait(&l, now), 0);
    sn_lock_failed(&l, now);
    CHECK_EQ(sn_lock_wait(&l, now), 0);
}

static void test_hex(void)
{
    uint8_t b[3];
    CHECK(sn_wa_unhex("0aFf10", b, 3));
    CHECK(b[0] == 0x0a && b[1] == 0xff && b[2] == 0x10);
    CHECK(!sn_wa_unhex("0g", b, 1));
    CHECK(!sn_wa_unhex("0", b, 1));
    CHECK(sn_wa_equal("abc", "abc", 3));
    CHECK(!sn_wa_equal("abc", "abd", 3));
}

int main(void)
{
    test_hashes();
    test_password();
    test_tokens();
    test_lockout();
    test_hex();
    return DONE();
}
