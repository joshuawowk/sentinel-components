/*
 * The zlib encoder against an independent decoder (below: stored and fixed-Huffman blocks, written
 * from RFC 1950 and 1951 without sharing a table with the encoder), with different kinds of data,
 * piece sizes and output limits. The decoder itself is first checked on two streams made by zlib.
 */
#include <stdlib.h>
#include <string.h>
#include "dfl.h"
#include "t.h"

/* ---------------------------------------------------------------- the decoder */

typedef struct {
    const uint8_t *p;
    size_t n, pos;
    uint32_t bits;
    int nbits;
    int err;
} br_t;

static uint32_t getbits(br_t *b, int n)
{
    while (b->nbits < n) {
        if (b->pos >= b->n) {
            b->err = 1;
            return 0;
        }
        b->bits |= (uint32_t)b->p[b->pos++] << b->nbits;
        b->nbits += 8;
    }
    uint32_t v = b->bits & ((1u << n) - 1);
    b->bits >>= n;
    b->nbits -= n;
    return v;
}

static const int LB[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const int LE[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const int DB[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const int DE[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/* one fixed-code symbol, read bit by bit (codes are packed most significant bit first) */
static int fixed_sym(br_t *b)
{
    int code = 0;
    for (int len = 1; len <= 9; len++) {
        code = (code << 1) | (int)getbits(b, 1);
        if (b->err) {
            return -1;
        }
        if (len == 7 && code <= 0x17) {
            return 256 + code;
        }
        if (len == 8) {
            if (code >= 0x30 && code <= 0xBF) {
                return code - 0x30;
            }
            if (code >= 0xC0 && code <= 0xC7) {
                return 280 + code - 0xC0;
            }
        }
        if (len == 9 && code >= 0x190 && code <= 0x1FF) {
            return 144 + code - 0x190;
        }
    }
    b->err = 1;
    return -1;
}

/* Decode a zlib stream; returns the length or -1. Checks the header and the Adler-32. */
static long unzlib(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    if (n < 6 || (in[0] & 0x0F) != 8 || ((in[0] << 8) | in[1]) % 31 != 0 || (in[1] & 0x20)) {
        return -1;
    }
    br_t b = {.p = in + 2, .n = n - 2};
    size_t o = 0;
    int final;
    do {
        final = (int)getbits(&b, 1);
        int type = (int)getbits(&b, 2);
        if (b.err) {
            return -1;
        }
        if (type == 0) {
            b.bits = 0;
            b.nbits = 0;
            if (b.pos + 4 > b.n) {
                return -1;
            }
            unsigned len = b.p[b.pos] | (unsigned)b.p[b.pos + 1] << 8;
            unsigned nlen = b.p[b.pos + 2] | (unsigned)b.p[b.pos + 3] << 8;
            if ((len ^ 0xFFFF) != nlen || b.pos + 4 + len > b.n || o + len > cap) {
                return -1;
            }
            memcpy(out + o, b.p + b.pos + 4, len);
            o += len;
            b.pos += 4 + len;
        } else if (type == 1) {
            for (;;) {
                int s = fixed_sym(&b);
                if (s < 0) {
                    return -1;
                }
                if (s == 256) {
                    break;
                }
                if (s < 256) {
                    if (o >= cap) {
                        return -1;
                    }
                    out[o++] = (uint8_t)s;
                    continue;
                }
                if (s > 285) {
                    return -1;
                }
                int li = s - 257;
                int len = LB[li] + (int)getbits(&b, LE[li]);
                int dc = 0;
                for (int i = 0; i < 5; i++) {
                    dc = (dc << 1) | (int)getbits(&b, 1);
                }
                if (dc > 29 || b.err) {
                    return -1;
                }
                int dist = DB[dc] + (int)getbits(&b, DE[dc]);
                if ((size_t)dist > o || o + (size_t)len > cap) {
                    return -1;
                }
                for (int i = 0; i < len; i++, o++) {
                    out[o] = out[o - (size_t)dist];
                }
            }
        } else {
            return -2;                                  /* dynamic Huffman: not needed here */
        }
    } while (!final && !b.err);
    if (b.err) {
        return -1;
    }
    if (b.pos + 4 != b.n) {
        return -1;
    }
    uint32_t a = 1, s2 = 0;
    for (size_t i = 0; i < o; i++) {
        a = (a + out[i]) % 65521;
        s2 = (s2 + a) % 65521;
    }
    uint32_t want = (uint32_t)b.p[b.pos] << 24 | (uint32_t)b.p[b.pos + 1] << 16 | (uint32_t)b.p[b.pos + 2] << 8 | b.p[b.pos + 3];
    return want == ((s2 << 16) | a) ? (long)o : -1;
}

/* ---------------------------------------------------------------- helpers */

static uint32_t rng = 12345;
static uint32_t rnd(void)
{
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;
}

static int32_t s_work[DFL_WORK_BYTES / sizeof(int32_t)];

/* compress in pieces of `piece`, decode, compare; returns the compressed size or 0 on a mismatch */
static size_t roundtrip(const uint8_t *in, size_t n, size_t piece)
{
    size_t cap = n * 4 + 64;                      /* room for even a block per byte */
    uint8_t *z = malloc(cap), *back = malloc(n + 1);
    dfl_t d;
    dfl_begin(&d, z, cap, s_work);
    size_t off = 0;
    bool ok = true;
    do {
        size_t k = n - off < piece ? n - off : piece;
        bool last = off + k >= n;
        ok = dfl_feed(&d, in + off, k, last) && ok;
        off += k;
    } while (off < n);
    size_t zn = dfl_size(&d);
    long got = ok ? unzlib(z, zn, back, n + 1) : -1;
    bool same = got == (long)n && (n == 0 || !memcmp(in, back, n));
    free(z);
    free(back);
    return same ? zn : 0;
}

int main(void)
{
    /* an empty stream is the shortest valid one: header, an empty final block, checksum */
    {
        uint8_t z[16], back[1];
        dfl_t d;
        dfl_begin(&d, z, sizeof(z), s_work);
        CHECK(dfl_feed(&d, NULL, 0, true));
        CHECK(dfl_size(&d) == 2 + 2 + 4);                   /* header, 10 bits (block header and end of block), checksum */
        CHECK(unzlib(z, dfl_size(&d), back, 0) == 0);
    }

    /* streams made by zlib itself (Python's zlib module, level 6 and Z_FIXED level 9): the decoder must read them,
     * which checks the decoder against something other than the encoder */
    {
        static const uint8_t hello[] = {0x78, 0x9c, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8, 0x40, 0x27, 0x01, 0x68, 0x03, 0x08, 0xb1};
        uint8_t back[64];
        long n = unzlib(hello, sizeof(hello), back, sizeof(back));
        CHECK(n == 23 && !memcmp(back, "hello hello hello hello", 23));
        static const uint8_t fox[] = {
            0x78, 0x01, 0x0b, 0xc9, 0x48, 0x55, 0x28, 0x2c, 0xcd, 0x4c, 0xce, 0x56, 0x48, 0x2a, 0xca, 0x2f, 0xcf, 0x53, 0x48,
            0xcb, 0xaf, 0x50, 0xc8, 0x2a, 0xcd, 0x2d, 0x28, 0x56, 0xc8, 0x2f, 0x4b, 0x2d, 0x52, 0x28, 0x01, 0x4a, 0xe7, 0x24,
            0x56, 0x55, 0x2a, 0xa4, 0xe4, 0xa7, 0xeb, 0x29, 0x84, 0x8c, 0x2a, 0x1e, 0x55, 0x3c, 0xaa, 0x78, 0x54, 0xf1, 0xa8,
            0xe2, 0x51, 0xc5, 0xc3, 0x4b, 0x31, 0x00, 0x88, 0x0a, 0x86, 0x37};
        static uint8_t out[2000];
        n = unzlib(fox, sizeof(fox), out, sizeof(out));
        CHECK(n == 1800);
        bool same = n == 1800;
        for (int i = 0; i < 1800 && same; i++) {
            same = out[i] == "The quick brown fox jumps over the lazy dog. "[i % 45];
        }
        CHECK(same);
        out[0] ^= 1;
        CHECK(unzlib(fox, sizeof(fox) - 1, out, sizeof(out)) < 0);          /* a short stream is refused */
        uint8_t bad[sizeof(fox)];
        memcpy(bad, fox, sizeof(fox));
        bad[sizeof(fox) - 1] ^= 1;
        CHECK(unzlib(bad, sizeof(bad), out, sizeof(out)) < 0);              /* a wrong checksum too */
    }

    /* kinds of data */
    enum { N = 300000 };
    uint8_t *buf = malloc(N);
    size_t sizes[] = {0, 1, 2, 3, 4, 5, 100, 257, 258, 259, 1000, 4096, 32767, 32768, 32769, 65535, 65536, 65537, N};
    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        size_t n = sizes[si];
        /* zeros: a few bytes per 258 */
        memset(buf, 0, n);
        size_t z = roundtrip(buf, n, 65536);
        CHECK(n == 0 ? z > 0 : z > 0);
        if (n >= 4096) {
            CHECK(z < n / 40);
        }
        /* 0xFF, the erased state of flash */
        memset(buf, 0xFF, n);
        z = roundtrip(buf, n, 65536);
        CHECK(z > 0);
        /* random bytes do not compress and may grow by an eighth, and still decode */
        for (size_t i = 0; i < n; i++) {
            buf[i] = (uint8_t)rnd();
        }
        z = roundtrip(buf, n, 65536);
        CHECK(z > 0);
        /* text-like data: words from a small vocabulary in random order */
        {
            static const char *const W[] = {"flash", "write", "erase", "bootloader", "partition", "app", "offset", "verify", "esp32",
                                            "the", "of", "and", "to", "size", "mode", "chip"};
            size_t i = 0;
            while (i < n) {
                const char *w = W[rnd() % 16];
                for (; *w && i < n; w++) {
                    buf[i++] = (uint8_t)*w;
                }
                if (i < n) {
                    buf[i++] = ' ';
                }
            }
        }
        z = roundtrip(buf, n, 65536);
        CHECK(z > 0);
        if (n >= 100000) {
            CHECK(z < n * 2 / 5);
        }
        /* pieces of other sizes: 1 (every byte its own block), 1000, and one that is no power of two */
        if (n <= 5000) {
            CHECK(roundtrip(buf, n, 1) > 0);
        }
        CHECK(roundtrip(buf, n, 1000) > 0);
        CHECK(roundtrip(buf, n, 4093) > 0);
    }

    /* an image-like layout: padding, then a header and code that repeats, then padding again */
    memset(buf, 0xFF, N);
    for (size_t i = 0x1000; i < 0x9000; i++) {
        buf[i] = (uint8_t)((i * 7) ^ (i >> 5));
    }
    size_t z = roundtrip(buf, N, 65536);
    CHECK(z > 0 && z < N / 4);

    /* the longest allowed match and the farthest distance: a pattern at the start, repeated 32768 bytes later */
    for (size_t i = 0; i < 40000; i++) {
        buf[i] = (uint8_t)rnd();
    }
    memcpy(buf + 32768, buf, 5000);
    CHECK(roundtrip(buf, 40000, 65536) > 0);
    memcpy(buf + 32769, buf, 5000);                 /* one farther than deflate can reach: literals, still correct */
    CHECK(roundtrip(buf, 40000, 65536) > 0);
    free(buf);

    /* the output limit: a stream that does not fit says so, and a stream that just fits is whole */
    {
        uint8_t *in = malloc(10000), z2[16000], back[10001];
        for (int i = 0; i < 10000; i++) {
            in[i] = (uint8_t)rnd();
        }
        dfl_t d;
        dfl_begin(&d, z2, 5000, s_work);
        CHECK(!dfl_feed(&d, in, 10000, true));
        CHECK(dfl_size(&d) <= 5000);
        dfl_begin(&d, z2, sizeof(z2), s_work);
        CHECK(dfl_feed(&d, in, 10000, true));
        size_t exact = dfl_size(&d);
        CHECK(unzlib(z2, exact, back, sizeof(back)) == 10000 && !memcmp(back, in, 10000));
        dfl_begin(&d, z2, exact, s_work);           /* exactly enough */
        CHECK(dfl_feed(&d, in, 10000, true) && dfl_size(&d) == exact);
        dfl_begin(&d, z2, exact - 1, s_work);       /* one byte short */
        CHECK(!dfl_feed(&d, in, 10000, true));
        /* feeding after the end, and a piece that is too big, are refused */
        dfl_begin(&d, z2, sizeof(z2), s_work);
        CHECK(dfl_feed(&d, in, 10, true));
        CHECK(!dfl_feed(&d, in, 10, true));
        dfl_begin(&d, z2, sizeof(z2), s_work);
        CHECK(!dfl_feed(&d, in, DFL_MAX_PIECE + 1, true));
        free(in);
    }
    DONE("test_dfl");
}
