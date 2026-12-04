/* Web control for apps: the record. See sn_remote.h. */
#include "sn_remote.h"
#include <string.h>
#include "sn_shared.h"

static const uint8_t MAGIC[4] = {'S', 'N', 'R', 'C'};

enum { T_CERT = 1, T_PKEY = 2, T_PW = 3, T_KEY = 4, T_FLOOR = 5, T_OUT = 6 };

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static uint32_t get16(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Append one field at out[*o]; false when it does not fit. */
static bool field(uint8_t *out, size_t cap, size_t *o, uint8_t tag, const void *data, size_t n)
{
    if (n > 0xFFFF || *o + 3 + n > cap) {
        return false;
    }
    out[*o] = tag;
    put16(out + *o + 1, (uint32_t)n);
    memcpy(out + *o + 3, data, n);
    *o += 3 + n;
    return true;
}

/* Length of a NUL-terminated text in a buffer of `max` bytes, or -1 when it has no NUL there or
 * is empty. */
static long text_len(const char *s, size_t max)
{
    const char *z = memchr(s, 0, max);
    return z && z != s ? (long)(z - s) : -1;
}

int sn_remote_encode(const sn_remote_t *r, uint8_t *out, size_t cap)
{
    if (cap > SN_REMOTE_SIZE) {
        cap = SN_REMOTE_SIZE;
    }
    long lc = text_len(r->cert, sizeof(r->cert)), lk = text_len(r->pkey, sizeof(r->pkey)),
         lp = text_len(r->pw, sizeof(r->pw));
    if (lc < 0 || lk < 0 || lp < 0 || r->n_out > SN_REMOTE_OUT_MAX || cap < SN_REMOTE_HDR) {
        return -1;
    }
    size_t o = SN_REMOTE_HDR;
    uint8_t fl[4], outs[SN_REMOTE_OUT_MAX * 12];
    put32(fl, r->floor);
    for (uint32_t i = 0; i < r->n_out; i++) {
        memcpy(outs + 12 * i, r->out[i].id, 8);
        put32(outs + 12 * i + 8, r->out[i].until);
    }
    if (!field(out, cap, &o, T_CERT, r->cert, (size_t)lc) || !field(out, cap, &o, T_PKEY, r->pkey, (size_t)lk) ||
        !field(out, cap, &o, T_PW, r->pw, (size_t)lp) || !field(out, cap, &o, T_KEY, r->key, sizeof(r->key)) ||
        !field(out, cap, &o, T_FLOOR, fl, 4) || !field(out, cap, &o, T_OUT, outs, 12 * r->n_out)) {
        return -1;
    }
    size_t body = o - SN_REMOTE_HDR;
    if (body > 0xFFFF) {
        return -1;
    }
    memcpy(out, MAGIC, 4);
    out[4] = 1;
    out[5] = 0;
    put16(out + 6, (uint32_t)body);
    put32(out + 8, sn_shared_crc32(out + SN_REMOTE_HDR, body));
    return (int)o;
}

size_t sn_remote_len(const uint8_t *hdr, size_t len)
{
    if (len < SN_REMOTE_HDR || memcmp(hdr, MAGIC, 4) != 0 || hdr[4] != 1 || hdr[5] != 0) {
        return 0;
    }
    size_t total = SN_REMOTE_HDR + get16(hdr + 6);
    return total <= SN_REMOTE_SIZE ? total : 0;
}

/* Copy a text field into dst (cap bytes, NUL-terminated); false when it is empty, does not fit
 * or holds a NUL. */
static bool take_text(char *dst, size_t cap, const uint8_t *p, size_t n)
{
    if (n == 0 || n >= cap || memchr(p, 0, n)) {
        return false;
    }
    memcpy(dst, p, n);
    dst[n] = 0;
    return true;
}

bool sn_remote_decode(const uint8_t *blob, size_t len, sn_remote_t *r)
{
    memset(r, 0, sizeof(*r));
    size_t total = sn_remote_len(blob, len);
    if (!total || total > len || sn_shared_crc32(blob + SN_REMOTE_HDR, total - SN_REMOTE_HDR) != get32(blob + 8)) {
        return false;
    }
    bool cert = false, pkey = false, pw = false, key = false, ok = true;
    for (size_t o = SN_REMOTE_HDR; ok && o < total;) {
        if (o + 3 > total) {
            ok = false;
            break;
        }
        uint8_t tag = blob[o];
        size_t n = get16(blob + o + 1);
        const uint8_t *p = blob + o + 3;
        if (o + 3 + n > total) {
            ok = false;
            break;
        }
        switch (tag) {
        case T_CERT: ok = cert = take_text(r->cert, sizeof(r->cert), p, n); break;
        case T_PKEY: ok = pkey = take_text(r->pkey, sizeof(r->pkey), p, n); break;
        case T_PW: ok = pw = take_text(r->pw, sizeof(r->pw), p, n); break;
        case T_KEY:
            ok = key = n == sizeof(r->key);
            if (ok) {
                memcpy(r->key, p, n);
            }
            break;
        case T_FLOOR:
            ok = n == 4;
            if (ok) {
                r->floor = get32(p);
            }
            break;
        case T_OUT:
            ok = n % 12 == 0 && n / 12 <= SN_REMOTE_OUT_MAX;
            for (size_t i = 0; ok && i < n / 12; i++) {
                memcpy(r->out[i].id, p + 12 * i, 8);
                r->out[i].until = get32(p + 12 * i + 8);
            }
            r->n_out = ok ? (uint32_t)(n / 12) : 0;
            break;
        default:
            break;                      /* a later version's field */
        }
        o += 3 + n;
    }
    if (!(ok && cert && pkey && pw && key)) {
        memset(r, 0, sizeof(*r));
        return false;
    }
    return true;
}
