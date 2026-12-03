/* zlib encoder with the fixed Huffman code, see dfl.h. */
#include <string.h>
#include "dfl.h"

#define WSIZE 32768
#define MAX_MATCH 258
#define MIN_MATCH 3
#define CHAIN 12                        /* hash chain links followed per position */
#define NICE 64                         /* a match this long is taken at once */

static const uint16_t LEN_BASE[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t LEN_EXTRA[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t DIST_BASE[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                       193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t DIST_EXTRA[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static uint16_t s_lcode[288];           /* fixed code of each literal/length symbol, bit-reversed */
static uint8_t s_llen[288];
static uint8_t s_len_sym[MAX_MATCH + 1];    /* length -> index into LEN_BASE */
static uint8_t s_dist_lo[257];          /* distance 1..256 -> distance code */
static uint8_t s_dist_hi[256];          /* (distance - 1) >> 7 -> distance code, for distances > 256 */
static bool s_ready;

static uint16_t rev(uint16_t v, int bits)
{
    uint16_t r = 0;
    for (int i = 0; i < bits; i++) {
        r = (uint16_t)((r << 1) | ((v >> i) & 1));
    }
    return r;
}

static int dist_code_slow(int dist)
{
    int c = 29;
    while (DIST_BASE[c] > dist) {
        c--;
    }
    return c;
}

static void tables(void)
{
    if (s_ready) {
        return;
    }
    for (int s = 0; s < 288; s++) {
        int bits;
        int code;
        if (s < 144) {
            bits = 8;
            code = 0x30 + s;
        } else if (s < 256) {
            bits = 9;
            code = 0x190 + (s - 144);
        } else if (s < 280) {
            bits = 7;
            code = s - 256;
        } else {
            bits = 8;
            code = 0xC0 + (s - 280);
        }
        s_llen[s] = (uint8_t)bits;
        s_lcode[s] = rev((uint16_t)code, bits);
    }
    for (int l = MIN_MATCH; l <= MAX_MATCH; l++) {
        int c = 28;
        while (LEN_BASE[c] > l) {
            c--;
        }
        s_len_sym[l] = (uint8_t)c;
    }
    for (int d = 1; d <= 256; d++) {
        s_dist_lo[d] = (uint8_t)dist_code_slow(d);
    }
    for (int i = 0; i < 256; i++) {
        s_dist_hi[i] = (uint8_t)dist_code_slow((i << 7) + 1);
    }
    s_ready = true;
}

static void put(dfl_t *d, uint32_t v, int bits)
{
    d->acc |= (uint64_t)v << d->nacc;
    d->nacc += bits;
    while (d->nacc >= 8) {
        if (d->n < d->cap) {
            d->out[d->n++] = (uint8_t)d->acc;
        } else {
            d->full = true;
        }
        d->acc >>= 8;
        d->nacc -= 8;
    }
}

static void put_byte(dfl_t *d, uint8_t b)
{
    if (d->n < d->cap) {
        d->out[d->n++] = b;
    } else {
        d->full = true;
    }
}

static void lit(dfl_t *d, int sym)
{
    put(d, s_lcode[sym], s_llen[sym]);
}

static void match(dfl_t *d, int len, int dist)
{
    int c = s_len_sym[len];
    lit(d, 257 + c);
    if (LEN_EXTRA[c]) {
        put(d, (uint32_t)(len - LEN_BASE[c]), LEN_EXTRA[c]);
    }
    int dc = dist <= 256 ? s_dist_lo[dist] : s_dist_hi[(dist - 1) >> 7];
    put(d, rev((uint16_t)dc, 5), 5);
    if (DIST_EXTRA[dc]) {
        put(d, (uint32_t)(dist - DIST_BASE[dc]), DIST_EXTRA[dc]);
    }
}

void dfl_begin(dfl_t *d, uint8_t *out, size_t cap, void *work)
{
    tables();
    memset(d, 0, sizeof(*d));
    d->out = out;
    d->cap = cap;
    d->a = 1;
    d->head = work;
    d->prev = d->head + ((size_t)1 << DFL_HASH_BITS);
    put_byte(d, 0x78);                  /* zlib header: deflate, 32 KiB window, default level */
    put_byte(d, 0x9C);
}

static inline uint32_t hash3(const uint8_t *p)
{
    uint32_t v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
    return (v * 2654435761u) >> (32 - DFL_HASH_BITS);
}

static void adler(dfl_t *d, const uint8_t *p, size_t n)
{
    uint32_t a = d->a, b = d->b;
    while (n) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) {
            a += *p++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    d->a = a;
    d->b = b;
}

static inline void insert(dfl_t *d, const uint8_t *in, size_t n, size_t pos)
{
    if (pos + MIN_MATCH <= n) {
        uint32_t h = hash3(in + pos);
        d->prev[pos & (WSIZE - 1)] = d->head[h];
        d->head[h] = (int32_t)pos;
    }
}

bool dfl_feed(dfl_t *d, const uint8_t *in, size_t n, bool last)
{
    if (d->done || n > DFL_MAX_PIECE) {
        d->full = true;
        return false;
    }
    adler(d, in, n);
    put(d, last ? 1 : 0, 1);            /* BFINAL */
    put(d, 1, 2);                       /* BTYPE = 01: fixed Huffman */
    for (size_t i = 0; i < ((size_t)1 << DFL_HASH_BITS); i++) {
        d->head[i] = -1;
    }
    size_t i = 0;
    while (i < n && !d->full) {
        int best = 0, best_dist = 0;
        size_t maxlen = n - i < MAX_MATCH ? n - i : MAX_MATCH;
        if (maxlen >= MIN_MATCH) {
            int32_t cand = d->head[hash3(in + i)];
            for (int depth = 0; cand >= 0 && depth < CHAIN; depth++) {
                size_t dist = i - (size_t)cand;
                if (dist > WSIZE) {
                    break;
                }
                const uint8_t *a = in + cand, *b = in + i;
                size_t l = 0;
                while (l < maxlen && a[l] == b[l]) {
                    l++;
                }
                if ((int)l > best) {
                    best = (int)l;
                    best_dist = (int)dist;
                    if (best >= NICE || l == maxlen) {
                        break;
                    }
                }
                int32_t next = d->prev[(size_t)cand & (WSIZE - 1)];
                if (next >= cand) {     /* a link overwritten by a newer position: stop */
                    break;
                }
                cand = next;
            }
        }
        if (best >= MIN_MATCH && !(best == MIN_MATCH && best_dist > 4096)) {
            match(d, best, best_dist);
            for (int k = 0; k < best; k++) {
                insert(d, in, n, i + (size_t)k);
            }
            i += (size_t)best;
        } else {
            lit(d, in[i]);
            insert(d, in, n, i);
            i++;
        }
    }
    lit(d, 256);                        /* end of block */
    if (last) {
        if (d->nacc > 0) {
            put(d, 0, 8 - d->nacc);     /* pad to a byte boundary */
        }
        uint32_t ad = (d->b << 16) | d->a;
        for (int k = 3; k >= 0; k--) {
            put_byte(d, (uint8_t)(ad >> (8 * k)));
        }
        d->done = true;
    }
    return !d->full;
}

size_t dfl_size(const dfl_t *d)
{
    return d->n;
}
