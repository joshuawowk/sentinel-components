/* Host tests for sapp_bitdec: the POCSAG decoder, the bit cursor and the Manchester helper.
 * The POCSAG codewords are built by a small encoder here (the device only ever decodes), so the
 * BCH parity and bit order the decoder expects are exercised end to end. */
#include <stdint.h>
#include <string.h>
#include "bitdec.h"
#include "t.h"

/* ---- a POCSAG encoder, mirroring the decoder's conventions --------------------------------- */

#define SC   0x7CD215D8u
#define IDLE 0x7A89C197u
#define BCH_G 0x769u

static uint32_t bch_rem(uint32_t b)             /* remainder of 31-bit b modulo the generator */
{
    for (int i = 30; i >= 10; i--)
        if (b & (1u << i)) b ^= BCH_G << (i - 10);
    return b & 0x3FFu;
}

/* Build a 32-bit codeword from its 21 data bits (value occupies bits 31..11). */
static uint32_t enc(uint32_t data21)
{
    uint32_t b = (data21 & 0x1FFFFFu) << 10;    /* 21 data bits at 30..10, parity field 0 */
    b |= bch_rem(b);                            /* set the 10 BCH parity bits */
    uint32_t cw = b << 1;                       /* even-parity bit (bit 0) still 0 */
    if (__builtin_popcount(cw) & 1u) cw |= 1u;
    return cw;
}

static uint32_t enc_address(uint32_t ric, uint8_t func)
{
    uint32_t addr18 = (ric >> 3) & 0x3FFFFu;
    uint32_t data21 = (addr18 << 2) | (func & 3u);  /* flag bit (bit 20) is 0 */
    return enc(data21);
}

static uint32_t enc_numeric(const uint8_t *digits, int n)   /* up to 5 digits -> one codeword */
{
    uint32_t msg = 0;
    for (int k = 0; k < n && k < 5; k++)
        for (int j = 0; j < 4; j++)
            if ((digits[k] >> j) & 1u) msg |= 1u << (19 - (4 * k + j));
    return enc((1u << 20) | msg);               /* flag bit 1 */
}

/* Encode a string as alphanumeric message codewords (7-bit chars, LSB first). */
static int enc_alpha(const char *s, uint32_t *cw, int max)
{
    uint8_t bits[512];
    int nb = 0;
    for (const char *p = s; *p && nb + 7 <= (int)sizeof(bits); p++)
        for (int j = 0; j < 7; j++) bits[nb++] = (uint8_t)((*p >> j) & 1u);
    int nc = 0;
    for (int g = 0; g < nb && nc < max; g += 20) {
        uint32_t msg = 0;
        for (int p = 0; p < 20 && g + p < nb; p++)
            if (bits[g + p]) msg |= 1u << (19 - p);
        cw[nc++] = enc((1u << 20) | msg);
    }
    return nc;
}

/* Append a 32-bit word to a byte buffer, most significant bit first. */
static void put_word(uint8_t *buf, size_t *len, uint32_t w)
{
    buf[(*len)++] = (uint8_t)(w >> 24);
    buf[(*len)++] = (uint8_t)(w >> 16);
    buf[(*len)++] = (uint8_t)(w >> 8);
    buf[(*len)++] = (uint8_t)(w);
}

/* Build one batch: sync codeword, then 16 codewords. `cw[0..15]` must be supplied (use IDLE for
 * empty slots). Returns bytes written. */
static size_t build_batch(uint8_t *buf, const uint32_t cw[16])
{
    size_t len = 0;
    put_word(buf, &len, SC);
    for (int i = 0; i < 16; i++) put_word(buf, &len, cw[i]);
    return len;
}

static void fill_idle(uint32_t cw[16]) { for (int i = 0; i < 16; i++) cw[i] = IDLE; }

/* ---- tests -------------------------------------------------------------------------------- */

static void test_bitcur(void)
{
    const uint8_t d[] = {0xA5, 0x3C};           /* 1010 0101 0011 1100 */
    bitcur_t c;
    bitcur_init(&c, d, 16);
    CHECK(bitcur_remaining(&c) == 16);
    CHECK(bitcur_read(&c, 4) == 0xA);
    CHECK(bitcur_read(&c, 4) == 0x5);
    CHECK(bitcur_read(&c, 8) == 0x3C);
    CHECK(bitcur_remaining(&c) == 0);
    CHECK(bitcur_at(&c, 0) == 1 && bitcur_at(&c, 1) == 0 && bitcur_at(&c, 7) == 1);
    CHECK(bitcur_at(&c, 99) == 0);              /* past the end reads 0 */
}

static void test_idle_batch(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag(buf, n * 8, -100, 42, NULL, m, 4);
    CHECK(got == 0);                            /* idle-only batch carries no page */
}

static void test_tone_only(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 1);            /* frame 0 (1000000 % 8 == 0), function 1 */
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag(buf, n * 8, -80, 7, NULL, m, 4);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
    CHECK(m[0].function == 1);
    CHECK(m[0].has_message == false);
    CHECK(m[0].corrected == 0 && m[0].errors == 0);
}

static void test_numeric(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 0);            /* frame 0, function 0 (numeric hint) */
    uint8_t digits[5] = {1, 2, 3, 4, 5};
    cw[1] = enc_numeric(digits, 5);
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag(buf, n * 8, -70, 1, NULL, m, 4);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
    CHECK(m[0].has_message == true);
    CHECK(m[0].alpha_is_hint == false);
    CHECK(strcmp(m[0].numeric, "12345") == 0);
    CHECK(m[0].msg_codewords == 1);
    CHECK(m[0].incomplete == false);            /* idle-terminated: a complete page */
}

static void test_numeric_overflow_chars(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(8, 0);                  /* ric 8 -> frame 0, addr18 1 */
    uint8_t digits[5] = {0, 10, 12, 13, 15};    /* 0 * (space) - [ */
    cw[1] = enc_numeric(digits, 5);
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    bitdec_pocsag_msg_t m[2];
    size_t got = bitdec_pocsag(buf, n * 8, 0, 0, NULL, m, 2);
    CHECK(got == 1);
    CHECK(strcmp(m[0].numeric, "0* -[") == 0);
}

static void test_alpha(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 3);            /* function 3 -> alphanumeric hint */
    uint32_t mc[8];
    int nc = enc_alpha("CALL 112", mc, 8);
    CHECK(nc >= 1 && nc <= 8);
    for (int i = 0; i < nc; i++) cw[1 + i] = mc[i];
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    bitdec_pocsag_msg_t m[2];
    size_t got = bitdec_pocsag(buf, n * 8, -60, 9, NULL, m, 2);
    CHECK(got == 1);
    CHECK(m[0].alpha_is_hint == true);
    CHECK(strncmp(m[0].alpha, "CALL 112", 8) == 0);

    char line[64];
    size_t ln = bitdec_pocsag_format(&m[0], line, sizeof line);
    CHECK(ln > 0);
    CHECK(strstr(line, "POCSAG 1000000") != NULL);
    CHECK(strstr(line, "alpha") != NULL);
}

static void test_single_bit_correction(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 2);
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    /* Flip one bit of the address codeword (the sync word is 4 bytes, then codeword 0). */
    buf[5] ^= 0x10;
    bitdec_pocsag_msg_t m[2];
    size_t got = bitdec_pocsag(buf, n * 8, 0, 0, NULL, m, 2);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);             /* recovered despite the flipped bit */
    CHECK(m[0].function == 2);
    CHECK(m[0].corrected == 1);
}

static void test_two_bit_error_rejected(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 0);
    uint8_t digits[3] = {7, 7, 7};
    cw[1] = enc_numeric(digits, 3);
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    buf[5] ^= 0x11;                             /* two bit errors in the address codeword */
    bitdec_pocsag_msg_t m[2];
    size_t got = bitdec_pocsag(buf, n * 8, 0, 0, NULL, m, 2);
    /* The corrupted address is not a valid single-bit error, so no page with that address. */
    for (size_t i = 0; i < got; i++) CHECK(m[i].address != 1000000);
}

static void test_message_spanning_batches(void)
{
    /* A long numeric message: 6 codewords (30 digits) started in batch 0 at frame 0 and
     * continued across the second batch's sync codeword. */
    uint32_t b0[16], b1[16];
    fill_idle(b0);
    fill_idle(b1);
    b0[0] = enc_address(1000000, 0);
    uint8_t d[5] = {1, 2, 3, 4, 5};
    for (int i = 1; i <= 15; i++) b0[i] = enc_numeric(d, 5);   /* 15 message codewords */
    b1[0] = enc_numeric(d, 5);                                  /* continues after the sync */
    /* b1[1..15] idle -> the idle ends the page */
    uint8_t buf[200];
    size_t len = build_batch(buf, b0);
    len += build_batch(buf + len, b1);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag(buf, len * 8, 0, 0, NULL, m, 4);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
    CHECK(m[0].msg_codewords == 16);            /* 15 in batch 0 + 1 in batch 1 */
    CHECK(strlen(m[0].numeric) == 80);          /* 16 codewords * 5 digits, all within the buffer */
    CHECK(m[0].truncated == false);
    CHECK(m[0].numeric[0] == '1' && m[0].numeric[4] == '5');
}

static void test_inverted_polarity(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    cw[6] = enc_address(555555, 1);             /* ric 555555 % 8 == 3 -> frame 3 -> index 6 */
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)~buf[i];   /* invert the whole batch */
    bitdec_pocsag_msg_t m[2];
    /* default opts: try_inverted on */
    size_t got = bitdec_pocsag(buf, n * 8, 0, 0, NULL, m, 2);
    CHECK(got == 1);
    CHECK(m[0].address == 555555 && m[0].inverted == true);

    /* with try_inverted off the inverted batch is not found */
    bitdec_opts_t opts = {.try_inverted = false};
    got = bitdec_pocsag(buf, n * 8, 0, 0, &opts, m, 2);
    CHECK(got == 0);
}

static void test_unaligned_sync(void)
{
    /* Put the batch three bits into the buffer (carrier-sense capture, no byte alignment). */
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 0);
    uint8_t aligned[80];
    size_t n = build_batch(aligned, cw);

    uint8_t buf[82];
    memset(buf, 0, sizeof buf);
    int shift = 3;
    for (size_t i = 0; i < n * 8; i++) {
        unsigned bit = (aligned[i >> 3] >> (7u - (i & 7u))) & 1u;
        size_t o = i + shift;
        if (bit) buf[o >> 3] |= (uint8_t)(1u << (7u - (o & 7u)));
    }
    bitdec_pocsag_msg_t m[2];
    size_t got = bitdec_pocsag(buf, n * 8 + shift, 0, 0, NULL, m, 2);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
}

static void test_manchester(void)
{
    /* IEEE 802.3: 1 is 0->1 (pair 0,1), 0 is 1->0 (pair 1,0). Encode 1011 0000. */
    const uint8_t bits_want[1] = {0xB0};        /* 1011 0000 */
    uint8_t half[2] = {0};                       /* 8 decoded bits -> 16 half-bits -> 2 bytes */
    size_t hb = 0;
    for (int i = 7; i >= 0; i--) {
        unsigned b = (bits_want[0] >> i) & 1u;
        unsigned h0 = b ? 0u : 1u, h1 = b ? 1u : 0u;
        if (h0) half[hb >> 3] |= (uint8_t)(1u << (7u - (hb & 7u)));
        hb++;
        if (h1) half[hb >> 3] |= (uint8_t)(1u << (7u - (hb & 7u)));
        hb++;
    }
    uint8_t out[4];
    size_t nbits = 0;
    bool ok = bitdec_manchester(half, 16, out, sizeof out, &nbits);
    CHECK(ok);
    CHECK(nbits == 8);
    CHECK(out[0] == 0xB0);

    /* An illegal pair (1,1) ends the run early. */
    uint8_t bad[1] = {0xF0};                     /* 11 11 ... first pair 1,1 illegal */
    ok = bitdec_manchester(bad, 8, out, sizeof out, &nbits);
    CHECK(!ok && nbits == 0);
}

/* A corrupted idle codeword must not become a phantom page: a single flipped parity bit on an
 * idle slot is corrected back to IDLE (not accepted as a real codeword). */
static void test_corrupted_idle(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    /* Flip bit 0 (the even-parity bit) of codeword 0: bytes 0..3 are the sync, 4..7 codeword 0,
     * so byte 7 holds the codeword's low 8 bits. 0x7A89C197 -> 0x7A89C196. */
    buf[7] ^= 0x01;
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag(buf, n * 8, 0, 0, NULL, m, 4);
    CHECK(got == 0);                            /* restored to IDLE: no page */
}

/* Lay 16 codewords into a buffer with no sync word (hardware-sync capture). Returns bytes. */
static size_t build_codewords(uint8_t *buf, const uint32_t cw[16])
{
    size_t len = 0;
    for (int i = 0; i < 16; i++) put_word(buf, &len, cw[i]);
    return len;
}

/* Lay `count` codewords as one hardware-sync stream (BITDEC_PRESYNC): no leading sync, but the
 * inter-batch sync word before every batch after the first (ahead of codewords 16, 32, ...), the
 * way the radio delivers consecutive batches once it has matched the first sync. Returns bytes. */
static size_t build_presync(uint8_t *buf, const uint32_t *cw, int count)
{
    size_t len = 0;
    for (int i = 0; i < count; i++) {
        if (i > 0 && (i % 16) == 0) put_word(buf, &len, SC);
        put_word(buf, &len, cw[i]);
    }
    return len;
}

/* Hardware-sync path: the radio consumed the sync word, so the decoder is fed one batch's 16
 * codewords with no sync. BITDEC_SCAN would find nothing; BITDEC_PRESYNC decodes it. */
static void test_presync_batch_per_packet(void)
{
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 0);            /* frame 0 */
    uint8_t d[5] = {1, 2, 3, 4, 5};
    cw[1] = enc_numeric(d, 5);
    uint8_t buf[64];
    size_t n = build_codewords(buf, cw);

    /* SCAN sees no sync word in the bare codewords. */
    bitdec_pocsag_msg_t s[2];
    CHECK(bitdec_pocsag(buf, n * 8, 0, 0, NULL, s, 2) == 0);

    /* PRESYNC decodes the batch. */
    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag_feed(&ctx, buf, n * 8, BITDEC_PRESYNC, -50, 5, NULL, m, 4);
    got += bitdec_pocsag_flush(&ctx, m + got, 4 - got);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
    CHECK(m[0].has_message == true);
    CHECK(strcmp(m[0].numeric, "12345") == 0);
    CHECK(m[0].msg_codewords == 1);
}

/* A message split across two hardware-sync packets (one batch each) carries in the context: the
 * first packet leaves the page open, the second continues and ends it. */
static void test_page_split_across_packets(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};

    uint32_t p1[16];
    fill_idle(p1);
    p1[0] = enc_address(1000000, 0);            /* frame 0 */
    for (int i = 1; i <= 15; i++) p1[i] = enc_numeric(d, 5);   /* 15 message codewords, no idle */

    uint32_t p2[16];
    fill_idle(p2);
    p2[0] = enc_numeric(d, 5);                  /* continues the message */
    /* p2[1..15] idle -> the idle ends the page */

    uint8_t b1[64], b2[64];
    size_t n1 = build_codewords(b1, p1);
    size_t n2 = build_codewords(b2, p2);

    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag_feed(&ctx, b1, n1 * 8, BITDEC_PRESYNC, -50, 1, NULL, m, 4);
    CHECK(got == 0);                            /* page still open, nothing emitted yet */
    got += bitdec_pocsag_feed(&ctx, b2, n2 * 8, BITDEC_PRESYNC, -50, 2, NULL, m + got, 4 - got);
    got += bitdec_pocsag_flush(&ctx, m + got, 4 - got);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
    CHECK(m[0].msg_codewords == 16);            /* 15 in packet 1 + 1 in packet 2 */
    CHECK(strlen(m[0].numeric) == BITDEC_POCSAG_TEXT_MAX);   /* 16 * 5 = 80 digits */
    CHECK(m[0].numeric[0] == '1' && m[0].numeric[4] == '5');
}

/* A BITDEC_PRESYNC chunk that holds more than one batch has a sync word between the batches (only
 * the first sync was consumed by the radio). That embedded sync must be skipped, not decoded as an
 * address codeword (its flag bit is 0), which would emit a phantom page. */
static void test_presync_embedded_sync(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};
    uint32_t a[16], b[16];
    fill_idle(a);
    fill_idle(b);
    a[0] = enc_address(1000000, 0);
    a[1] = enc_numeric(d, 5);                   /* a[2..15] idle -> ends page A */
    b[0] = enc_address(2000000, 0);
    b[1] = enc_numeric(d, 5);                   /* b[2..15] idle -> ends page B */

    uint8_t buf[200];
    size_t len = build_codewords(buf, a);       /* 16 codewords, no sync */
    size_t sc_off = len;                        /* the embedded sync sits here (bytes 64..67) */
    put_word(buf, &len, SC);                    /* the second batch keeps its sync word */
    len += build_codewords(buf + len, b);

    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag_feed(&ctx, buf, len * 8, BITDEC_PRESYNC, 0, 0, NULL, m, 4);
    got += bitdec_pocsag_flush(&ctx, m + got, 4 - got);
    CHECK(got == 2);                            /* two real pages, no phantom from the sync */
    CHECK(m[0].address == 1000000);
    CHECK(m[1].address == 2000000);

    /* Corrupt the embedded sync by one bit: it is skipped by position, so it must not be
     * BCH-"corrected" back to a valid flag-0 codeword and emitted as a third (phantom) page. */
    buf[sc_off] ^= 0x80;
    bitdec_pocsag_init(&ctx);
    got = bitdec_pocsag_feed(&ctx, buf, len * 8, BITDEC_PRESYNC, 0, 0, NULL, m, 4);
    got += bitdec_pocsag_flush(&ctx, m + got, 4 - got);
    CHECK(got == 2);                            /* still two, no phantom from the corrupted sync */
    CHECK(m[0].address == 1000000 && m[1].address == 2000000);
}

/* PRESYNC with inverted FSK polarity: the radio matched the inverted sync half, so every codeword
 * is complemented. The complement of a valid codeword is itself valid, so without opts->inverted
 * the batch decodes to a clean but wrong page; with it, the real page comes back. */
static void test_presync_inverted(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 0);
    cw[1] = enc_numeric(d, 5);
    uint8_t buf[64];
    size_t n = build_codewords(buf, cw);
    for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)~buf[i];   /* invert the whole capture */

    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_msg_t m[4];
    bitdec_opts_t opts = {.try_inverted = false, .inverted = true};
    bitdec_pocsag_init(&ctx);
    size_t got = bitdec_pocsag_feed(&ctx, buf, n * 8, BITDEC_PRESYNC, 0, 0, &opts, m, 4);
    got += bitdec_pocsag_flush(&ctx, m + got, 4 - got);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
    CHECK(strcmp(m[0].numeric, "12345") == 0);
    CHECK(m[0].inverted == true);
    CHECK(m[0].errors == 0);

    /* Without the flag the inverted capture still decodes cleanly (errors==0) - that is the trap -
     * but to a different, wrong address, so the true page is not recovered. */
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t w[4];
    size_t gw = bitdec_pocsag_feed(&ctx, buf, n * 8, BITDEC_PRESYNC, 0, 0, NULL, w, 4);
    gw += bitdec_pocsag_flush(&ctx, w + gw, 4 - gw);
    CHECK(gw == 1);
    CHECK(w[0].errors == 0);
    CHECK(w[0].address != 1000000);
}

/* A page opened in one packet and closed in a later one keeps the stamp (rssi/t) of the packet that
 * OPENED it, not the one that closed it: the stamp is latched at the address codeword. */
static void test_carried_page_stamp(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};
    uint32_t p1[16];
    fill_idle(p1);
    p1[0] = enc_address(1000000, 0);
    for (int i = 1; i <= 15; i++) p1[i] = enc_numeric(d, 5);   /* no terminator: page stays open */
    uint32_t p2[16];
    fill_idle(p2);
    p2[0] = enc_numeric(d, 5);                  /* continues; p2[1..15] idle ends it */

    uint8_t b1[64], b2[64];
    size_t n1 = build_codewords(b1, p1);
    size_t n2 = build_codewords(b2, p2);

    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag_feed(&ctx, b1, n1 * 8, BITDEC_PRESYNC, -40, 1000, NULL, m, 4);
    CHECK(got == 0);
    got += bitdec_pocsag_feed(&ctx, b2, n2 * 8, BITDEC_PRESYNC, -90, 60000, NULL, m + got, 4 - got);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
    CHECK(m[0].rssi_x2 == -40);                 /* opening packet, not the closing -90 */
    CHECK(m[0].t_ms == 1000);                   /* opening packet, not the closing 60000 */
}

/* A message spanning three hardware-sync packets carries across both boundaries. Three full batches
 * of message are longer than the buffer, so it also exercises truncation across packets. */
static void test_three_packet_span(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};
    uint32_t p1[16], p2[16], p3[16];
    fill_idle(p1); fill_idle(p2); fill_idle(p3);
    p1[0] = enc_address(1000000, 0);
    for (int i = 1; i <= 15; i++) p1[i] = enc_numeric(d, 5);   /* 15 msg codewords */
    for (int i = 0; i <= 15; i++) p2[i] = enc_numeric(d, 5);   /* 16 msg codewords */
    p3[0] = enc_numeric(d, 5);                  /* 1 msg codeword; p3[1..15] idle ends it */

    uint8_t b1[64], b2[64], b3[64];
    size_t n1 = build_codewords(b1, p1);
    size_t n2 = build_codewords(b2, p2);
    size_t n3 = build_codewords(b3, p3);

    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag_feed(&ctx, b1, n1 * 8, BITDEC_PRESYNC, -50, 1, NULL, m, 4);
    got += bitdec_pocsag_feed(&ctx, b2, n2 * 8, BITDEC_PRESYNC, -50, 2, NULL, m + got, 4 - got);
    CHECK(got == 0);                            /* still open after two packets */
    got += bitdec_pocsag_feed(&ctx, b3, n3 * 8, BITDEC_PRESYNC, -50, 3, NULL, m + got, 4 - got);
    got += bitdec_pocsag_flush(&ctx, m + got, 4 - got);
    CHECK(got == 1);
    CHECK(m[0].address == 1000000);
    CHECK(m[0].msg_codewords == 32);            /* 15 + 16 + 1 */
    CHECK(m[0].truncated == true);              /* 32 * 20 = 640 bits > the 560-bit buffer */
    CHECK(m[0].incomplete == false);            /* ended on the idle in packet 3 */
}

/* An address codeword arriving in a later packet while a page is still open ends the open page
 * cleanly (incomplete=false) and starts a new one. */
static void test_late_address_while_open(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};
    uint32_t p1[16];
    fill_idle(p1);
    p1[0] = enc_address(1000000, 0);
    for (int i = 1; i <= 15; i++) p1[i] = enc_numeric(d, 5);   /* no terminator: page A open */
    uint32_t p2[16];
    fill_idle(p2);
    p2[0] = enc_address(2000000, 0);            /* a new address: ends page A, opens page B */
    p2[1] = enc_numeric(d, 5);                  /* p2[2..15] idle ends page B */

    uint8_t b1[64], b2[64];
    size_t n1 = build_codewords(b1, p1);
    size_t n2 = build_codewords(b2, p2);

    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag_feed(&ctx, b1, n1 * 8, BITDEC_PRESYNC, -50, 1, NULL, m, 4);
    CHECK(got == 0);                            /* page A still open */
    got += bitdec_pocsag_feed(&ctx, b2, n2 * 8, BITDEC_PRESYNC, -50, 2, NULL, m + got, 4 - got);
    got += bitdec_pocsag_flush(&ctx, m + got, 4 - got);
    CHECK(got == 2);
    CHECK(m[0].address == 1000000);
    CHECK(m[0].incomplete == false);            /* ended by the next address, a clean terminator */
    CHECK(m[0].msg_codewords == 15);
    CHECK(m[1].address == 2000000);
}

/* A corrupted idle codeword (its parity bit flipped) in a PRESYNC batch is still recognised as the
 * idle terminator after parity repair, not kept as message bits or emitted as a phantom page. */
static void test_corrupted_idle_presync(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};
    uint32_t cw[16];
    fill_idle(cw);
    cw[0] = enc_address(1000000, 0);
    cw[1] = enc_numeric(d, 5);                  /* cw[2] idle terminates the page */
    uint8_t buf[64];
    size_t n = build_codewords(buf, cw);
    buf[11] ^= 0x01;                            /* flip the parity bit of the idle at cw[2] */

    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t m[4];
    size_t got = bitdec_pocsag_feed(&ctx, buf, n * 8, BITDEC_PRESYNC, 0, 0, NULL, m, 4);
    got += bitdec_pocsag_flush(&ctx, m + got, 4 - got);
    CHECK(got == 1);                            /* one page; the repaired idle terminated it */
    CHECK(m[0].address == 1000000);
    CHECK(strcmp(m[0].numeric, "12345") == 0);
    CHECK(m[0].incomplete == false);            /* a (repaired) idle is a clean terminator */
}

/* bitdec_pocsag_format appends quality markers so a phantom page does not read like a real one. */
static void test_format_markers(void)
{
    char buf[128];
    bitdec_pocsag_msg_t m;
    memset(&m, 0, sizeof(m));
    m.proto = BITDEC_POCSAG;
    m.address = 1000000;
    m.has_message = true;
    strcpy(m.numeric, "12");

    bitdec_pocsag_format(&m, buf, sizeof(buf));
    CHECK(strstr(buf, "num \"12\"") != NULL);
    CHECK(strchr(buf, '[') == NULL);            /* a clean page carries no markers */

    m.corrected = 2;
    m.errors = 1;
    m.incomplete = true;
    m.truncated = true;
    bitdec_pocsag_format(&m, buf, sizeof(buf));
    CHECK(strstr(buf, "[corrected 2]") != NULL);
    CHECK(strstr(buf, "[errors 1]") != NULL);
    CHECK(strstr(buf, "[incomplete]") != NULL);
    CHECK(strstr(buf, "[truncated]") != NULL);
}

/* truncated reflects the message exceeding the buffer, not an artificial per-reading cap: a long
 * numeric message that overflows the buffer sets it; a long alpha message that fits does not, even
 * though its numeric reading runs past 80 digits. Both are fed via PRESYNC so one page can hold
 * more than a single batch's worth of message codewords. */
static void test_truncation(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};

    /* Numeric overflow: address + 29 numeric codewords = 145 digits, past the 140-digit buffer. */
    uint32_t cwn[30];
    cwn[0] = enc_address(1000000, 0);
    for (int i = 1; i <= 29; i++) cwn[i] = enc_numeric(d, 5);
    uint8_t bn[200];
    size_t ln = build_presync(bn, cwn, 30);     /* 2 batches, inter-batch sync between them */
    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    bitdec_pocsag_msg_t mn[2];
    size_t gn = bitdec_pocsag_feed(&ctx, bn, ln * 8, BITDEC_PRESYNC, 0, 0, NULL, mn, 2);
    gn += bitdec_pocsag_flush(&ctx, mn + gn, 2 - gn);
    CHECK(gn == 1);
    CHECK(mn[0].truncated == true);
    CHECK(strlen(mn[0].numeric) == BITDEC_POCSAG_NUM_MAX);   /* capped at the buffer, 140 digits */

    /* Long alphanumeric that fits the buffer: its numeric reading runs past 80 digits, but nothing
     * is lost, so truncated must stay false. */
    const char *s = "LONG ALPHA PAGE WHOSE NUMERIC READING TOPS EIGHTY.";
    size_t slen = strlen(s);
    CHECK(slen > 45 && slen <= BITDEC_POCSAG_TEXT_MAX);      /* numeric > 80 digits, alpha fits */
    uint32_t mc[32];
    int nc = enc_alpha(s, mc, 32);
    uint32_t cwa[40];
    cwa[0] = enc_address(1000000, 3);
    for (int i = 0; i < nc; i++) cwa[1 + i] = mc[i];
    uint8_t ba[200];
    size_t la = build_presync(ba, cwa, 1 + nc);  /* inter-batch sync after codeword 16 */
    bitdec_pocsag_ctx_t ctx2;
    bitdec_pocsag_init(&ctx2);
    bitdec_pocsag_msg_t ma[2];
    size_t ga = bitdec_pocsag_feed(&ctx2, ba, la * 8, BITDEC_PRESYNC, 0, 0, NULL, ma, 2);
    ga += bitdec_pocsag_flush(&ctx2, ma + ga, 2 - ga);
    CHECK(ga == 1);
    CHECK(ma[0].truncated == false);            /* alpha fits; not a false positive */
    CHECK(strlen(ma[0].numeric) > BITDEC_POCSAG_TEXT_MAX);   /* numeric reading really is > 80 */
    CHECK(strncmp(ma[0].alpha, s, slen) == 0);
}

/* A capture that ends with the message still open (no idle terminator) is flagged incomplete,
 * distinct from a clean idle-terminated page. */
static void test_incomplete(void)
{
    uint8_t d[5] = {1, 2, 3, 4, 5};
    uint32_t cw[16];
    cw[0] = enc_address(1000000, 0);
    for (int i = 1; i <= 15; i++) cw[i] = enc_numeric(d, 5);   /* fill the batch, no idle */
    uint8_t buf[80];
    size_t n = build_batch(buf, cw);
    bitdec_pocsag_msg_t m[2];
    size_t got = bitdec_pocsag(buf, n * 8, 0, 0, NULL, m, 2);
    CHECK(got == 1);
    CHECK(m[0].incomplete == true);             /* batch ran out with the message still open */
    CHECK(m[0].truncated == false);             /* 75 digits, within the buffer */
    CHECK(strlen(m[0].numeric) == 75);
}

int main(void)
{
    test_bitcur();
    test_idle_batch();
    test_tone_only();
    test_numeric();
    test_numeric_overflow_chars();
    test_alpha();
    test_single_bit_correction();
    test_two_bit_error_rejected();
    test_corrupted_idle();
    test_message_spanning_batches();
    test_presync_batch_per_packet();
    test_page_split_across_packets();
    test_presync_embedded_sync();
    test_presync_inverted();
    test_carried_page_stamp();
    test_three_packet_span();
    test_late_address_while_open();
    test_corrupted_idle_presync();
    test_format_markers();
    test_truncation();
    test_incomplete();
    test_inverted_polarity();
    test_unaligned_sync();
    test_manchester();
    return DONE();
}
