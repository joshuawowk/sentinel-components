/* Shared device settings block: encode, check and read (format in sn_shared.h). */
#include <string.h>
#include "sn_shared.h"

static const uint8_t MAGIC[4] = {'S', 'N', 'S', 'H'};

uint32_t sn_shared_crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

static bool key_ok(const char *k, size_t n)
{
    if (n == 0 || n > SN_SHARED_KEY_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = k[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

static uint32_t get16(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8;
}

static uint32_t get32(const uint8_t *p)
{
    return get16(p) | get16(p + 2) << 16;
}

bool sn_shared_put(uint8_t *out, size_t cap, size_t *at, const char *key, const char *val)
{
    size_t kn = key ? strlen(key) : 0, vn = val ? strlen(val) : 0;
    cap = cap > SN_SHARED_SIZE ? SN_SHARED_SIZE : cap;
    if (!out || !key || !val || *at < SN_SHARED_HDR || !key_ok(key, kn) || vn > SN_SHARED_VAL_MAX || *at + kn + 1 + vn + 1 > cap) {
        return false;
    }
    memcpy(out + *at, key, kn + 1);
    memcpy(out + *at + kn + 1, val, vn + 1);
    *at += kn + 1 + vn + 1;
    return true;
}

int sn_shared_finish(uint8_t *out, size_t at)
{
    size_t body = at - SN_SHARED_HDR;
    memcpy(out, MAGIC, 4);
    out[4] = 1;
    out[5] = 0;
    put16(out + 6, (uint32_t)body);
    put32(out + 8, sn_shared_crc32(out + SN_SHARED_HDR, body));
    return (int)at;
}

/* The pairs into out; `fit`: leave out those that break the rules or do not fit, else any of them is -1. */
static int encode(const sn_shared_kv_t *kv, int n, uint8_t *out, size_t cap, bool fit, int *left_out)
{
    if (!out || n < 0 || (n > 0 && !kv) || cap < SN_SHARED_HDR) {
        return -1;
    }
    size_t at = SN_SHARED_HDR;
    for (int i = 0; i < n; i++) {
        if (!sn_shared_put(out, cap, &at, kv[i].key, kv[i].val)) {
            if (!fit) {
                return -1;
            }
            ++*left_out;
        }
    }
    return sn_shared_finish(out, at);
}

int sn_shared_encode(const sn_shared_kv_t *kv, int n, uint8_t *out, size_t cap)
{
    return encode(kv, n, out, cap, false, NULL);
}

int sn_shared_encode_fit(const sn_shared_kv_t *kv, int n, uint8_t *out, size_t cap, int *left_out)
{
    int none = 0;
    left_out = left_out ? left_out : &none;
    *left_out = 0;
    return encode(kv, n, out, cap, true, left_out);
}

size_t sn_shared_block_len(const uint8_t *hdr, size_t len)
{
    if (!hdr || len < SN_SHARED_HDR || memcmp(hdr, MAGIC, 4) != 0 || hdr[4] != 1 || hdr[5] != 0) {
        return 0;
    }
    size_t total = SN_SHARED_HDR + get16(hdr + 6);
    return total <= SN_SHARED_SIZE ? total : 0;
}

/* Length of the NUL-terminated string at p within [p, end), or -1 when it is unterminated. */
static long str_in(const uint8_t *p, const uint8_t *end)
{
    const uint8_t *z = memchr(p, 0, (size_t)(end - p));
    return z ? (long)(z - p) : -1;
}

bool sn_shared_valid(const uint8_t *blob, size_t len)
{
    size_t total = sn_shared_block_len(blob, len);
    if (!total || total > len || get32(blob + 8) != sn_shared_crc32(blob + SN_SHARED_HDR, total - SN_SHARED_HDR)) {
        return false;
    }
    const uint8_t *p = blob + SN_SHARED_HDR, *end = blob + total;
    while (p < end) {
        long kn = str_in(p, end);
        if (kn < 0 || !key_ok((const char *)p, (size_t)kn)) {
            return false;
        }
        p += kn + 1;
        long vn = p < end ? str_in(p, end) : -1;
        if (vn < 0 || vn > (long)SN_SHARED_VAL_MAX) {
            return false;
        }
        p += vn + 1;
    }
    return true;
}

bool sn_shared_next(const uint8_t *blob, size_t len, size_t *pos, const char **key, const char **val)
{
    if (!pos || !sn_shared_valid(blob, len)) {
        return false;
    }
    size_t total = sn_shared_block_len(blob, len);
    size_t at = *pos ? *pos : SN_SHARED_HDR;
    if (at < SN_SHARED_HDR || at >= total) {
        return false;
    }
    /* The block is valid, so every pair from a position this function returned is whole. */
    const char *k = (const char *)blob + at;
    const char *v = k + strlen(k) + 1;
    *pos = (size_t)((const uint8_t *)(v + strlen(v) + 1) - blob);
    if (key) {
        *key = k;
    }
    if (val) {
        *val = v;
    }
    return true;
}

bool sn_shared_get(const uint8_t *blob, size_t len, const char *key, char *out, size_t out_len)
{
    if (out && out_len) {
        out[0] = 0;
    }
    if (!key) {
        return false;
    }
    size_t pos = 0;
    const char *k, *v;
    while (sn_shared_next(blob, len, &pos, &k, &v)) {
        if (!strcmp(k, key)) {
            size_t n = strlen(v);
            if (!out || n >= out_len) {
                return false;
            }
            memcpy(out, v, n + 1);
            return true;
        }
    }
    return false;
}
