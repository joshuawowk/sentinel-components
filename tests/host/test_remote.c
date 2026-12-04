/* Web control for apps: the record the launcher writes for sapp_remote (sn_remote.h). */
#include "sn_remote.h"
#include <stdlib.h>
#include <string.h>
#include "sn_shared.h"
#include "t.h"

static void sample(sn_remote_t *r)
{
    memset(r, 0, sizeof(*r));
    strcpy(r->cert, "-----BEGIN CERTIFICATE-----\nMIIB...\n-----END CERTIFICATE-----\n");
    strcpy(r->pkey, "-----BEGIN EC PRIVATE KEY-----\nMHc...\n-----END EC PRIVATE KEY-----\n");
    strcpy(r->pw, "p1$20000$00112233445566778899aabbccddeeff$"
                  "0000000000000000000000000000000000000000000000000000000000000000");
    for (int i = 0; i < 32; i++) {
        r->key[i] = (uint8_t)(i * 7 + 1);
    }
    r->floor = 1796400000u;
    r->n_out = 2;
    memcpy(r->out[0].id, "\x01\x02\x03\x04\x05\x06\x07\x08", 8);
    r->out[0].until = 1796440000u;
    memcpy(r->out[1].id, "\xff\xee\xdd\xcc\xbb\xaa\x99\x88", 8);
    r->out[1].until = 1796450000u;
}

static void put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

/* Fix the length and CRC after editing a body by hand. */
static void reseal(uint8_t *b, size_t body)
{
    put16(b + 6, (unsigned)body);
    uint32_t c = sn_shared_crc32(b + SN_REMOTE_HDR, body);
    for (int i = 0; i < 4; i++) {
        b[8 + i] = (uint8_t)(c >> (8 * i));
    }
}

int main(void)
{
    static sn_remote_t a, b;
    static uint8_t buf[SN_REMOTE_SIZE + 64];
    sample(&a);
    int n = sn_remote_encode(&a, buf, sizeof(buf));
    CHECK(n > (int)SN_REMOTE_HDR);
    CHECK(sn_remote_len(buf, (size_t)n) == (size_t)n);
    CHECK(sn_remote_decode(buf, (size_t)n, &b));
    CHECK(!memcmp(&a, &b, sizeof(a)));

    /* A real-sized record fits: a 1023-byte certificate and a 511-byte key. */
    static sn_remote_t big;
    sample(&big);
    memset(big.cert, 'C', sizeof(big.cert) - 1);
    big.cert[sizeof(big.cert) - 1] = 0;
    memset(big.pkey, 'K', sizeof(big.pkey) - 1);
    big.pkey[sizeof(big.pkey) - 1] = 0;
    big.n_out = SN_REMOTE_OUT_MAX;
    int nb = sn_remote_encode(&big, buf, sizeof(buf));
    CHECK(nb > 0 && (size_t)nb <= SN_REMOTE_SIZE);
    CHECK(sn_remote_decode(buf, (size_t)nb, &b) && !memcmp(&big, &b, sizeof(big)));

    /* Encoding refuses what it cannot carry. */
    sample(&b);
    b.cert[0] = 0;
    CHECK(sn_remote_encode(&b, buf, sizeof(buf)) == -1);
    sample(&b);
    memset(b.pw, 'p', sizeof(b.pw));            /* no NUL */
    CHECK(sn_remote_encode(&b, buf, sizeof(buf)) == -1);
    sample(&b);
    b.n_out = SN_REMOTE_OUT_MAX + 1;
    CHECK(sn_remote_encode(&b, buf, sizeof(buf)) == -1);
    CHECK(sn_remote_encode(&a, buf, 40) == -1);

    /* Decoding refuses a damaged record, and leaves nothing behind. */
    n = sn_remote_encode(&a, buf, sizeof(buf));
    CHECK(!sn_remote_decode(buf, (size_t)n - 1, &b));
    CHECK(b.pw[0] == 0 && b.n_out == 0);
    buf[n - 1] ^= 1;
    CHECK(!sn_remote_decode(buf, (size_t)n, &b));
    buf[n - 1] ^= 1;
    buf[4] = 2;
    CHECK(sn_remote_len(buf, (size_t)n) == 0 && !sn_remote_decode(buf, (size_t)n, &b));
    buf[4] = 1;
    buf[5] = 1;
    CHECK(!sn_remote_decode(buf, (size_t)n, &b));
    buf[5] = 0;
    buf[0] = 'X';
    CHECK(!sn_remote_decode(buf, (size_t)n, &b));
    buf[0] = 'S';
    CHECK(sn_remote_decode(buf, (size_t)n, &b));
    CHECK(sn_remote_len(buf, 11) == 0);

    /* A field that runs past the end, even with a good CRC. */
    n = sn_remote_encode(&a, buf, sizeof(buf));
    put16(buf + SN_REMOTE_HDR + 1, 0xFFFF);
    reseal(buf, (size_t)n - SN_REMOTE_HDR);
    CHECK(!sn_remote_decode(buf, (size_t)n, &b));

    /* An unknown field is skipped; a missing session key is refused. */
    n = sn_remote_encode(&a, buf, sizeof(buf));
    buf[n] = 99;
    put16(buf + n + 1, 2);
    buf[n + 3] = 'x';
    buf[n + 4] = 'y';
    reseal(buf, (size_t)n + 5 - SN_REMOTE_HDR);
    CHECK(sn_remote_decode(buf, (size_t)n + 5, &b) && !memcmp(&a, &b, sizeof(a)));
    n = sn_remote_encode(&a, buf, sizeof(buf));
    for (size_t o = SN_REMOTE_HDR; o < (size_t)n;) {
        size_t len = (size_t)buf[o + 1] | (size_t)buf[o + 2] << 8;
        if (buf[o] == 4) {
            buf[o] = 98;                        /* the session key, renamed */
        }
        o += 3 + len;
    }
    reseal(buf, (size_t)n - SN_REMOTE_HDR);
    CHECK(!sn_remote_decode(buf, (size_t)n, &b));

    /* A wrong-sized session key or signed-out list. */
    n = sn_remote_encode(&a, buf, sizeof(buf));
    for (size_t o = SN_REMOTE_HDR; o < (size_t)n;) {
        size_t len = (size_t)buf[o + 1] | (size_t)buf[o + 2] << 8;
        if (buf[o] == 6) {
            put16(buf + o + 1, (unsigned)len - 1);
            reseal(buf, o + 3 + len - 1 - SN_REMOTE_HDR);
            CHECK(!sn_remote_decode(buf, o + 3 + len - 1, &b));
            break;
        }
        o += 3 + len;
    }
    return DONE();
}
