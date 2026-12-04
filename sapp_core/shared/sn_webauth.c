/* Web control's sign-in. See sn_webauth.h. */
#include "sn_webauth.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ SHA-256 (FIPS 180-4) */

typedef struct {
    uint32_t h[8];
    uint64_t len;           /* bytes hashed */
    uint8_t buf[64];
    size_t n;               /* bytes in buf */
} sha_t;

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += k;
}

static void sha_init(sha_t *s)
{
    static const uint32_t H0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, H0, sizeof(H0));
    s->len = 0;
    s->n = 0;
}

static void sha_update(sha_t *s, const void *data, size_t len)
{
    const uint8_t *p = data;
    s->len += len;
    while (len) {
        size_t take = 64 - s->n < len ? 64 - s->n : len;
        memcpy(s->buf + s->n, p, take);
        s->n += take;
        p += take;
        len -= take;
        if (s->n == 64) {
            sha_block(s->h, s->buf);
            s->n = 0;
        }
    }
}

static void sha_final(sha_t *s, uint8_t out[32])
{
    uint64_t bits = s->len * 8;
    uint8_t pad = 0x80;
    sha_update(s, &pad, 1);
    pad = 0;
    while (s->n != 56) {
        sha_update(s, &pad, 1);
    }
    uint8_t l[8];
    for (int i = 0; i < 8; i++) {
        l[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    sha_update(s, l, 8);
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(s->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)s->h[i];
    }
}

void sn_wa_sha256(const void *data, size_t len, uint8_t out[32])
{
    sha_t s;
    sha_init(&s);
    sha_update(&s, data, len);
    sha_final(&s, out);
}

/* ------------------------------------------------------------------ HMAC, PBKDF2 */

void sn_wa_wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) {
        *v++ = 0;
    }
}

/* The inner and outer states after the key's block, so that PBKDF2 hashes each block once. */
typedef struct {
    sha_t in, out;
} hmac_t;

static void hmac_init(hmac_t *m, const uint8_t *key, size_t key_len)
{
    uint8_t k[64] = {0}, pad[64];
    if (key_len > 64) {
        sn_wa_sha256(key, key_len, k);
    } else {
        memcpy(k, key, key_len);
    }
    for (int i = 0; i < 64; i++) {
        pad[i] = k[i] ^ 0x36;
    }
    sha_init(&m->in);
    sha_update(&m->in, pad, 64);
    for (int i = 0; i < 64; i++) {
        pad[i] = k[i] ^ 0x5c;
    }
    sha_init(&m->out);
    sha_update(&m->out, pad, 64);
    sn_wa_wipe(k, sizeof(k));           /* the key itself, perhaps a password */
    sn_wa_wipe(pad, sizeof(pad));
}

/* HMAC of msg, from a prepared key (m is not changed). */
static void hmac_run(const hmac_t *m, const void *msg, size_t len, const void *msg2, size_t len2, uint8_t out[32])
{
    sha_t s = m->in;
    uint8_t inner[32];
    sha_update(&s, msg, len);
    if (len2) {
        sha_update(&s, msg2, len2);
    }
    sha_final(&s, inner);
    s = m->out;
    sha_update(&s, inner, 32);
    sha_final(&s, out);
    sn_wa_wipe(&s, sizeof(s));
    sn_wa_wipe(inner, sizeof(inner));
}

void sn_wa_hmac(const uint8_t *key, size_t key_len, const void *msg, size_t msg_len, uint8_t out[32])
{
    hmac_t m;
    hmac_init(&m, key, key_len);
    hmac_run(&m, msg, msg_len, NULL, 0, out);
    sn_wa_wipe(&m, sizeof(m));
}

void sn_wa_pbkdf2(const char *pw, size_t pw_len, const uint8_t *salt, size_t salt_len, uint32_t iterations,
                  uint8_t out[32])
{
    hmac_t m;
    hmac_init(&m, (const uint8_t *)pw, pw_len);
    static const uint8_t ONE[4] = {0, 0, 0, 1};     /* block 1: 32 bytes is one block */
    uint8_t u[32];
    hmac_run(&m, salt, salt_len, ONE, 4, u);
    memcpy(out, u, 32);
    for (uint32_t i = 1; i < iterations; i++) {
        hmac_run(&m, u, 32, NULL, 0, u);
        for (int j = 0; j < 32; j++) {
            out[j] ^= u[j];
        }
    }
    sn_wa_wipe(u, sizeof(u));
    sn_wa_wipe(&m, sizeof(m));
}

/* ------------------------------------------------------------------ helpers */

bool sn_wa_equal(const void *a, const void *b, size_t n)
{
    const volatile uint8_t *x = a, *y = b;
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) {
        d |= x[i] ^ y[i];
    }
    return d == 0;
}

void sn_wa_hex(const uint8_t *in, size_t n, char *out)
{
    static const char H[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = H[in[i] >> 4];
        out[2 * i + 1] = H[in[i] & 15];
    }
    out[2 * n] = 0;
}

static int nib(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

bool sn_wa_unhex(const char *in, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int a = nib(in[2 * i]);
        int b = a < 0 ? -1 : nib(in[2 * i + 1]);
        if (b < 0) {
            return false;
        }
        out[i] = (uint8_t)(a << 4 | b);
    }
    return true;
}

/* ------------------------------------------------------------------ password */

bool sn_pw_acceptable(const char *pw)
{
    size_t n = pw ? strlen(pw) : 0;
    if (n < SN_PW_MIN || n > SN_PW_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)pw[i] < 0x20 || (unsigned char)pw[i] > 0x7e) {
            return false;
        }
    }
    return true;
}

bool sn_pw_make(const char *pw, const uint8_t salt[16], uint32_t iterations, char *out, size_t out_len)
{
    if (!sn_pw_acceptable(pw) || iterations == 0 || iterations > 10000000u) {
        return false;
    }
    uint8_t dk[32];
    char s[33], h[65];
    sn_wa_pbkdf2(pw, strlen(pw), salt, 16, iterations, dk);
    sn_wa_hex(salt, 16, s);
    sn_wa_hex(dk, 32, h);
    int n = snprintf(out, out_len, "p1$%lu$%s$%s", (unsigned long)iterations, s, h);
    return n > 0 && (size_t)n < out_len;
}

bool sn_pw_check(const char *pw, const char *rec)
{
    if (!pw || !rec || strncmp(rec, "p1$", 3) != 0 || strlen(pw) > SN_PW_MAX) {
        return false;
    }
    char *end;
    unsigned long it = strtoul(rec + 3, &end, 10);
    uint8_t salt[16], want[32], got[32];
    if (end == rec + 3 || *end != '$' || it == 0 || it > 10000000ul || strlen(end + 1) != 32 + 1 + 64 ||
        end[33] != '$' || !sn_wa_unhex(end + 1, salt, 16) || !sn_wa_unhex(end + 34, want, 32)) {
        return false;
    }
    sn_wa_pbkdf2(pw, strlen(pw), salt, 16, (uint32_t)it, got);
    bool ok = sn_wa_equal(got, want, 32);
    sn_wa_wipe(got, sizeof(got));
    sn_wa_wipe(want, sizeof(want));
    return ok;
}

/* ------------------------------------------------------------------ tokens */

#define TOK_BODY 28u        /* "s1." + 16 + "." + 8 */

void sn_token_make(const uint8_t key[SN_SESSION_KEY_LEN], const uint8_t id[8], uint32_t expires, char *out)
{
    char idh[17];
    uint8_t mac[32];
    sn_wa_hex(id, 8, idh);
    snprintf(out, TOK_BODY + 1, "s1.%s.%08lx", idh, (unsigned long)expires);
    sn_wa_hmac(key, SN_SESSION_KEY_LEN, out, TOK_BODY, mac);
    out[TOK_BODY] = '.';
    sn_wa_hex(mac, 32, out + TOK_BODY + 1);
}

bool sn_token_valid(const uint8_t key[SN_SESSION_KEY_LEN], const char *token, uint32_t now)
{
    if (!token || strlen(token) != SN_TOKEN_LEN || strncmp(token, "s1.", 3) != 0 || token[19] != '.' ||
        token[TOK_BODY] != '.') {
        return false;
    }
    uint8_t id[8], exp[4], given[32], mac[32];
    if (!sn_wa_unhex(token + 3, id, 8) || !sn_wa_unhex(token + 20, exp, 4) ||
        !sn_wa_unhex(token + TOK_BODY + 1, given, 32)) {
        return false;
    }
    sn_wa_hmac(key, SN_SESSION_KEY_LEN, token, TOK_BODY, mac);
    if (!sn_wa_equal(mac, given, 32)) {
        return false;
    }
    uint32_t expires = (uint32_t)exp[0] << 24 | (uint32_t)exp[1] << 16 | (uint32_t)exp[2] << 8 | exp[3];
    return now < expires;
}

void sn_csrf_make(const uint8_t key[SN_SESSION_KEY_LEN], const char *token, char *out)
{
    uint8_t mac[32];
    hmac_t m;
    hmac_init(&m, key, SN_SESSION_KEY_LEN);
    hmac_run(&m, "csrf.", 5, token, strlen(token), mac);
    sn_wa_hex(mac, 32, out);
    sn_wa_wipe(&m, sizeof(m));          /* its pad states sign as well as the key */
    sn_wa_wipe(mac, sizeof(mac));
}

bool sn_csrf_valid(const uint8_t key[SN_SESSION_KEY_LEN], const char *token, const char *csrf)
{
    if (!token || !csrf || strlen(csrf) != SN_CSRF_LEN) {
        return false;
    }
    char want[SN_CSRF_LEN + 1];
    sn_csrf_make(key, token, want);
    return sn_wa_equal(want, csrf, SN_CSRF_LEN);
}

/* ------------------------------------------------------------------ lockout */

uint32_t sn_lock_wait(const sn_lock_t *l, uint32_t now)
{
    return l->until > now ? l->until - now : 0;
}

void sn_lock_failed(sn_lock_t *l, uint32_t now)
{
    if (l->fails < 1000) {
        l->fails++;
    }
    if (l->fails >= SN_LOCK_FREE) {
        uint32_t steps = l->fails - SN_LOCK_FREE, wait = SN_LOCK_FIRST_S;
        while (steps-- && wait < SN_LOCK_MAX_S) {
            wait *= 2;
        }
        l->until = now + (wait > SN_LOCK_MAX_S ? SN_LOCK_MAX_S : wait);
    }
}

void sn_lock_succeeded(sn_lock_t *l)
{
    l->fails = 0;
    l->until = 0;
}
