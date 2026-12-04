/* sapp_rfdec: pulse trains built from the datasheet timings are decoded back, with jitter and
   glitches, and noise does not decode. The encoders here are written from the datasheets
   (EV1527, PT2262, HT12E) and the Oregon Scientific protocol document, not from rfdec.c. */
#include <stdlib.h>
#include <string.h>
#include "rfdec.h"
#include "t.h"

#define TR_MAX 1024

typedef struct {
    uint16_t d[TR_MAX];
    size_t n;
} tr_t;

static void add(tr_t *t, uint32_t d)
{
    if (t->n < TR_MAX) {
        t->d[t->n++] = (uint16_t)d;
    }
}

/* Deterministic pseudo-random numbers. */
static uint32_t rng_state = 12345;
static uint32_t rnd(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 8;
}

/* Scale every duration by a random factor within +-pct percent. */
static void jitter(tr_t *t, int pct)
{
    for (size_t i = 0; i < t->n; i++) {
        int f = 100 - pct + (int)(rnd() % (uint32_t)(2 * pct + 1));
        t->d[i] = (uint16_t)((uint32_t)t->d[i] * (uint32_t)f / 100u);
    }
}

/* Split the duration at index i into three: the same total, with a 40 us piece of the other
   level in the middle (a glitch). */
static void glitch_at(tr_t *t, size_t i)
{
    if (i >= t->n || t->n + 2 > TR_MAX || t->d[i] < 200) {
        return;
    }
    memmove(&t->d[i + 3], &t->d[i + 1], (t->n - i - 1) * sizeof t->d[0]);
    uint16_t whole = t->d[i];
    uint16_t a = (uint16_t)(whole / 2 - 20);
    t->d[i] = a;
    t->d[i + 1] = 40;
    t->d[i + 2] = (uint16_t)(whole - a - 40);
    t->n += 2;
}

/* ---- encoders ---- */

/* EV1527: sync of 1 base clock high and 31 low, then 24 bits: 0 is 1T high 3T low, 1 is 3T high
   1T low. code is 20 ID bits and 4 data bits. With lone_sync the burst ends on the next frame's sync
   pulse (the long gap after it ends a burst, so its length is not captured). */
static void ev1527_frame(tr_t *t, uint32_t code24, uint32_t T)
{
    add(t, T);
    add(t, 31 * T);
    for (int i = 23; i >= 0; i--) {
        if ((code24 >> i) & 1) {
            add(t, 3 * T);
            add(t, T);
        } else {
            add(t, T);
            add(t, 3 * T);
        }
    }
}

static void ev1527(tr_t *t, uint32_t code24, uint32_t T, int repeats, bool lone_sync)
{
    t->n = 0;
    for (int r = 0; r < repeats; r++) {
        ev1527_frame(t, code24, T);
    }
    if (lone_sync) {
        add(t, T);
    }
}

/* PT2262: 12 symbols of 0, 1 or F (2). Each symbol is two pairs: 0 is (1T,3T)(1T,3T), 1 is
   (3T,1T)(3T,1T), F is (1T,3T)(3T,1T). The sync is the same as EV1527's. */
static void pt2262(tr_t *t, const uint8_t *sym, uint32_t T, int repeats)
{
    t->n = 0;
    for (int r = 0; r < repeats; r++) {
        add(t, T);
        add(t, 31 * T);
        for (int i = 0; i < 12; i++) {
            for (int h = 0; h < 2; h++) {
                int hi = sym[i] == 1 || (sym[i] == 2 && h == 1);
                add(t, hi ? 3 * T : T);
                add(t, hi ? T : 3 * T);
            }
        }
    }
}

/* HT12E: a bit is 3 periods: 1 high and 2 low for a 0, 2 high and 1 low for a 1. 12 bits (8
   address, 4 data), then 36 periods low (the pilot) before the next word. The last word keeps
   its pilot only if with_pilot. */
static void ht12e(tr_t *t, uint32_t code12, uint32_t A, int repeats, bool with_pilot)
{
    t->n = 0;
    for (int r = 0; r < repeats; r++) {
        for (int i = 11; i >= 0; i--) {
            bool one = (code12 >> i) & 1;
            uint32_t g = one ? A : 2 * A;
            if (i == 0 && (r < repeats - 1 || with_pilot)) {
                g += 36 * A;
            }
            add(t, one ? 2 * A : A);
            add(t, g);
        }
    }
}

/* Oregon Scientific: Manchester at 1024 Hz nominal; here the half-bit time h is a parameter. A 1
   is on then off, a 0 is off then on. Nibbles go least significant bit first. v3 sends a preamble
   of 24 ones; v2.1 sends 16 ones and doubles every bit as (inverted, original). Then the sync
   nibble 0101. short_pulse shortens every pulse and lengthens the gap after it. */
typedef struct {
    uint8_t bit[400];
    size_t n;
} bs_t;

static void bs_put(bs_t *b, int v, bool dbl)
{
    if (dbl) {
        b->bit[b->n++] = (uint8_t)!v;
    }
    b->bit[b->n++] = (uint8_t)v;
}

/* nib[0..len-3] is the payload; len counts the two checksum nibbles, which are added here, and then
   two post-amble nibbles follow. */
static void oregon_build(tr_t *t, const uint8_t *nib, unsigned len, bool v2, uint32_t h, uint32_t shorten,
                         int copies)
{
    uint8_t all[40];
    memcpy(all, nib, len);
    /* The checksum is the sum of nibbles 0 to len-3, sent low nibble first. */
    unsigned cs = 0;
    for (unsigned i = 0; i < len - 2; i++) {
        cs += all[i];
    }
    all[len - 2] = (uint8_t)(cs & 15);
    all[len - 1] = (uint8_t)((cs >> 4) & 15);
    all[len] = 0;
    all[len + 1] = 0;

    t->n = 0;
    uint8_t hv[3200];
    size_t nh = 0;
    for (int c = 0; c < copies; c++) {
        bs_t b;
        b.n = 0;
        for (int i = 0; i < (v2 ? 16 : 24); i++) {
            bs_put(&b, 1, v2);
        }
        static const uint8_t sync[4] = {0, 1, 0, 1};
        for (int i = 0; i < 4; i++) {
            bs_put(&b, sync[i], v2);
        }
        for (unsigned i = 0; i < len + 2; i++) {
            for (int k = 0; k < 4; k++) {
                bs_put(&b, (all[i] >> k) & 1, v2);
            }
        }
        /* halves: 1 -> on,off ; 0 -> off,on. */
        for (size_t i = 0; i < b.n; i++) {
            hv[nh++] = b.bit[i];
            hv[nh++] = (uint8_t)!b.bit[i];
        }
    }
    size_t i = hv[0] == 0 ? 1 : 0;      /* the capture starts at the first pulse */
    size_t last = hv[nh - 1] == 0 ? nh - 1 : nh;    /* the final gap is the idle line */
    while (i < last) {
        size_t j = i;
        while (j < last && hv[j] == hv[i]) {
            j++;
        }
        int32_t dur = (int32_t)((j - i) * h);
        dur += hv[i] ? -(int32_t)shorten : (int32_t)shorten;
        add(t, (uint32_t)dur);
        i = j;
    }
}

/* ---- helpers ---- */

static size_t dec(const tr_t *t, const rfdec_opts_t *o, rfdec_msg_t *m, size_t max)
{
    return rfdec_decode(t->d, t->n, o, m, max);
}

static int near(int a, int b, int pct)
{
    int d = a > b ? a - b : b - a;
    return d * 100 <= b * pct;
}

static uint32_t EV_CODE = 0x5A3C14;     /* id 0x5A3C1, button 4 */

static void test_ev1527(void)
{
    uint32_t bases[2] = {300, 500};
    for (int b = 0; b < 2; b++) {
        tr_t t;
        rfdec_msg_t m[4];
        ev1527(&t, EV_CODE, bases[b], 3, false);
        CHECK(t.n == 3 * 50);
        size_t n = dec(&t, NULL, m, 4);
        CHECK(n == 1);
        if (n == 1) {
            CHECK(m[0].proto == RFDEC_EV1527);
            CHECK(m[0].id == 0x5A3C1);
            CHECK(m[0].button == 4);
            CHECK(m[0].flags == RFDEC_F_BUTTON);
            CHECK(m[0].repeats == 3);
            CHECK(m[0].nbits == 24);
            CHECK(m[0].bits[0] == 0x5A && m[0].bits[1] == 0x3C && m[0].bits[2] == 0x14);
            CHECK(near(m[0].short_us, (int)bases[b], 5));
            CHECK(near(m[0].long_us, (int)(3 * bases[b]), 5));
            char buf[80];
            size_t l = rfdec_format(&m[0], buf, sizeof buf);
            CHECK(l == strlen(buf));
            CHECK(strcmp(buf, "EV1527 id 0x5A3C1 button 0x4 x3") == 0);
        }
    }
    /* A burst can end on the sync pulse of the next frame, and can start with data (the sync gap
       is longer than the end-of-burst gap, so each burst holds the data between syncs). */
    tr_t t;
    rfdec_msg_t m[4];
    ev1527(&t, EV_CODE, 400, 2, true);
    CHECK(dec(&t, NULL, m, 4) == 1);
    tr_t u;
    u.n = 0;
    for (int r = 0; r < 3; r++) {
        for (size_t i = 2; i < 50; i++) {
            add(&u, t.d[i]);
        }
        add(&u, 400);
        add(&u, 12000);
    }
    CHECK(dec(&u, NULL, m, 4) == 1 && m[0].repeats == 3);
}

static void test_pt2262(void)
{
    static const uint8_t sym[12] = {0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 0, 1};
    uint32_t bases[2] = {300, 500};
    for (int b = 0; b < 2; b++) {
        tr_t t;
        rfdec_msg_t m[4];
        pt2262(&t, sym, bases[b], 3);
        CHECK(t.n == 3 * 50);
        size_t n = dec(&t, NULL, m, 4);
        CHECK(n == 1);
        if (n == 1) {
            CHECK(m[0].proto == RFDEC_PT2262);
            CHECK(m[0].nbits == 24);
            CHECK(m[0].repeats == 3);
            /* symbols 0 1 F F 1 0 1 F | 1 0 0 1 packed as 00 01 10 10 01 00 01 10 | ... */
            CHECK(m[0].bits[0] == 0x1A && m[0].bits[1] == 0x46);
            CHECK(m[0].id == 0x1A46);
            CHECK(m[0].flags == RFDEC_F_BUTTON && m[0].button == 9);
            char buf[80];
            rfdec_format(&m[0], buf, sizeof buf);
            CHECK(strcmp(buf, "PT2262 code 01FF101F1001 button 0x9 x3") == 0);
        }
    }
    /* An open pin in the data part gives no button. */
    uint8_t s2[12];
    memcpy(s2, sym, 12);
    s2[10] = 2;
    tr_t t;
    rfdec_msg_t m[4];
    pt2262(&t, s2, 300, 2);
    CHECK(dec(&t, NULL, m, 4) == 1 && !(m[0].flags & RFDEC_F_BUTTON));
}

static void test_ht12e(void)
{
    uint32_t bases[2] = {300, 500};
    for (int b = 0; b < 2; b++) {
        for (int pilot = 0; pilot < 2; pilot++) {
            tr_t t;
            rfdec_msg_t m[4];
            ht12e(&t, 0xA5C, bases[b], 3, pilot);
            size_t n = dec(&t, NULL, m, 4);
            CHECK(n == 1);
            if (n == 1) {
                CHECK(m[0].proto == RFDEC_HT12E);
                CHECK(m[0].id == 0xA5 && m[0].button == 0xC);
                CHECK(m[0].repeats == 3);
                CHECK(m[0].nbits == 12);
                CHECK(m[0].bits[0] == 0xA5 && m[0].bits[1] == 0xC0);
                CHECK(near(m[0].short_us, (int)bases[b], 5));
                char buf[80];
                rfdec_format(&m[0], buf, sizeof buf);
                CHECK(strcmp(buf, "HT12E id 0xA5 button 0xC x3") == 0);
            }
        }
    }
}

/* The example in the protocol document: THGR122NX, ID 1D20, channel 3, rolling code 0x85,
   battery low, -8.4 C, 28 %, checksum 0x53. */
static const uint8_t NIB_1D20[17] = {1, 0xD, 2, 0, 4, 8, 5, 0xC, 4, 8, 0, 8, 8, 2, 8, 0, 0};

static void check_1d20(const rfdec_msg_t *m, uint8_t proto)
{
    CHECK(m->proto == proto);
    CHECK(m->model == 0x1D20);
    CHECK(m->flags == (RFDEC_F_TEMP | RFDEC_F_HUM | RFDEC_F_BATT | RFDEC_F_CHAN));
    CHECK(m->channel == 3);
    CHECK(m->id == 0x85);
    CHECK(m->batt_low);
    CHECK(m->temp_c_x10 == -84);
    CHECK(m->hum_pct == 28);
    CHECK(m->nbits == 68);
    CHECK(m->bits[0] == 0x1D && m->bits[1] == 0x20 && m->bits[6] == 0x82 && m->bits[7] == 0x83 && m->bits[8] == 0x50);
}

static void test_oregon(void)
{
    uint32_t hs[3] = {488, 500, 300};
    for (int b = 0; b < 3; b++) {
        for (int v2 = 0; v2 < 2; v2++) {
            tr_t t;
            rfdec_msg_t m[4];
            oregon_build(&t, NIB_1D20, 17, v2, hs[b], 0, 1);
            size_t n = dec(&t, NULL, m, 4);
            CHECK(n == 1);
            if (n == 1) {
                check_1d20(&m[0], v2 ? RFDEC_OREGON_V2 : RFDEC_OREGON_V3);
                CHECK(near(m[0].short_us, (int)hs[b], 5));
                CHECK(m[0].repeats == 1);
            }
            /* Two copies back to back (v2.1 sensors may send them without a gap). */
            oregon_build(&t, NIB_1D20, 17, v2, hs[b], 0, 2);
            n = dec(&t, NULL, m, 4);
            CHECK(n == 1 && m[0].repeats == 2);
        }
    }
    /* Pulses shortened on the air. */
    tr_t t;
    rfdec_msg_t m[4];
    oregon_build(&t, NIB_1D20, 17, true, 488, 93, 1);
    CHECK(dec(&t, NULL, m, 4) == 1);
    oregon_build(&t, NIB_1D20, 17, false, 488, 138, 1);
    CHECK(dec(&t, NULL, m, 4) == 1);

    char buf[120];
    oregon_build(&t, NIB_1D20, 17, true, 488, 0, 1);
    CHECK(dec(&t, NULL, m, 4) == 1);
    rfdec_format(&m[0], buf, sizeof buf);
    CHECK(strcmp(buf, "Oregon v2.1 1D20 ch 3 id 0x85 temp -8.4C hum 28% battery low") == 0);

    /* THGR810 (F824), v3, +23.5 C, 61 %, channel 2, battery fine. */
    uint8_t n810[17] = {0xF, 8, 2, 4, 2, 0x3, 0xA, 0, 5, 3, 2, 0, 1, 6, 0, 0, 0};
    oregon_build(&t, n810, 17, false, 488, 0, 1);
    size_t n = dec(&t, NULL, m, 4);
    CHECK(n == 1);
    if (n == 1) {
        CHECK(m[0].proto == RFDEC_OREGON_V3 && m[0].model == 0xF824);
        CHECK(m[0].temp_c_x10 == 235 && m[0].hum_pct == 61 && m[0].channel == 2 && !m[0].batt_low);
        CHECK(m[0].id == 0x3A);
    }
    /* THN132N (EC40): temperature only, -12.3 C, channel 1. */
    uint8_t n132[14] = {0xE, 0xC, 4, 0, 1, 7, 7, 0, 3, 2, 1, 8, 0, 0};
    oregon_build(&t, n132, 14, true, 488, 0, 1);
    n = dec(&t, NULL, m, 4);
    CHECK(n == 1);
    if (n == 1) {
        CHECK(m[0].model == 0xEC40 && m[0].temp_c_x10 == -123 && m[0].channel == 1);
        CHECK(!(m[0].flags & RFDEC_F_HUM) && (m[0].flags & RFDEC_F_TEMP));
        CHECK(m[0].nbits == 56);
    }
    /* Positive and zero temperatures: sign nibble 0. */
    n132[11] = 0;
    n132[8] = 0; n132[9] = 0; n132[10] = 0;
    oregon_build(&t, n132, 14, true, 488, 0, 1);
    CHECK(dec(&t, NULL, m, 4) == 1 && m[0].temp_c_x10 == 0);

    /* Another ID with a valid checksum comes back as model and raw nibbles. */
    uint8_t nx[16] = {0x2, 0xD, 1, 0, 1, 1, 2, 0, 5, 4, 3, 2, 1, 0, 0, 0};
    oregon_build(&t, nx, 16, true, 488, 0, 1);
    n = dec(&t, NULL, m, 4);
    CHECK(n == 1 && m[0].model == 0x2D10 && !(m[0].flags & RFDEC_F_TEMP) && m[0].nbits == 64);

    /* Checksum failure: the encoder always computes a correct checksum over everything before
       the last two payload nibbles. Giving it 19 nibbles makes nibbles 15 and 16 (4 and 5) plain
       data, so the 1D20 message's own checksum nibbles are wrong while the line coding is fine. */
    oregon_build(&t, NIB_1D20, 17, true, 488, 0, 1);
    CHECK(dec(&t, NULL, m, 4) == 1);
    uint8_t wrong[19] = {1, 0xD, 2, 0, 4, 8, 5, 0xC, 4, 8, 0, 8, 8, 2, 8, 4, 5, 0, 0};
    oregon_build(&t, wrong, 19, true, 488, 0, 1);
    CHECK(dec(&t, NULL, m, 4) == 0);
    oregon_build(&t, wrong, 19, false, 500, 0, 1);
    CHECK(dec(&t, NULL, m, 4) == 0);

    /* Truncated message: cut the pulse train after 10 nibbles' worth. */
    oregon_build(&t, NIB_1D20, 17, false, 488, 0, 1);
    t.n -= 50;
    CHECK(dec(&t, NULL, m, 4) == 0);
    t.n = 40;
    CHECK(dec(&t, NULL, m, 4) == 0);
}

static void test_jitter(void)
{
    int fails = 0;
    for (int seed = 0; seed < 60; seed++) {
        uint32_t base = seed % 2 ? 300 : 500;
        tr_t t;
        rfdec_msg_t m[4];
        rng_state = 777u + (uint32_t)seed * 7919u;

        ev1527(&t, EV_CODE, base, 3, false);
        jitter(&t, 20);
        if (dec(&t, NULL, m, 4) != 1 || m[0].id != 0x5A3C1 || m[0].button != 4 || m[0].repeats != 3) {
            fails++;
        }
        static const uint8_t sym[12] = {0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 0, 1};
        pt2262(&t, sym, base, 2);
        jitter(&t, 20);
        if (dec(&t, NULL, m, 4) != 1 || m[0].id != 0x1A46) {
            fails++;
        }
        ht12e(&t, 0xA5C, base, 3, true);
        jitter(&t, 20);
        if (dec(&t, NULL, m, 4) != 1 || m[0].id != 0xA5 || m[0].button != 0xC) {
            fails++;
        }
        oregon_build(&t, NIB_1D20, 17, seed % 4 < 2, base == 300 ? 488 : 500, 0, 1);
        jitter(&t, 20);
        if (dec(&t, NULL, m, 4) != 1 || m[0].temp_c_x10 != -84 || m[0].hum_pct != 28) {
            fails++;
        }
    }
    CHECK(fails == 0);
    if (fails) {
        printf("jitter failures: %d of 240\n", fails);
    }
}

/* With glitches the decoder either finds the right message or nothing, and the glitch-free repeats
   are still enough for the remotes. */
static void test_glitches(void)
{
    rfdec_msg_t m[4];
    for (int variant = 0; variant < 6; variant++) {
        tr_t t;
        ev1527(&t, EV_CODE, 300, 3, false);
        /* glitches in the data of the first frame, in a pulse and in a gap */
        glitch_at(&t, 10);
        glitch_at(&t, 21);
        glitch_at(&t, 30 + (size_t)variant);
        size_t n = dec(&t, NULL, m, 4);
        CHECK(n <= 1);
        if (n == 1) {
            CHECK(m[0].id == 0x5A3C1 && m[0].button == 4);
        }
        if (variant == 0) {
            CHECK(n == 1 && m[0].repeats >= 2);
        }
    }
    tr_t t;
    ht12e(&t, 0xA5C, 300, 3, true);
    glitch_at(&t, 3);
    glitch_at(&t, 9);
    size_t n = dec(&t, NULL, m, 4);
    CHECK(n <= 1);
    if (n == 1) {
        CHECK(m[0].id == 0xA5 && m[0].button == 0xC);
    }
    for (int g = 0; g < 8; g++) {
        oregon_build(&t, NIB_1D20, 17, g & 1, 488, 0, 1);
        glitch_at(&t, 20 + (size_t)g * 9);
        glitch_at(&t, 60 + (size_t)g * 11);
        n = dec(&t, NULL, m, 4);
        CHECK(n <= 1);
        if (n == 1) {
            CHECK(m[0].model == 0x1D20 && m[0].temp_c_x10 == -84);
        }
    }
    /* A 40 us glitch at the very start and very end, and nothing but glitches. */
    ev1527(&t, EV_CODE, 300, 2, false);
    memmove(&t.d[2], &t.d[0], t.n * sizeof t.d[0]);
    t.d[0] = 40;
    t.d[1] = 300;
    t.n += 2;
    add(&t, 40);
    n = dec(&t, NULL, m, 4);
    CHECK(n <= 1);
    for (size_t i = 0; i < 100; i++) {
        t.d[i] = 35;
    }
    t.n = 100;
    CHECK(dec(&t, NULL, m, 4) == 0);
}

static void test_repeats(void)
{
    rfdec_msg_t m[4];
    tr_t a, b, t;
    ev1527(&a, EV_CODE, 300, 2, false);
    ev1527(&b, 0x123456, 300, 3, false);
    t.n = 0;
    for (size_t i = 0; i < a.n; i++) {
        add(&t, a.d[i]);
    }
    for (size_t i = 0; i < b.n; i++) {
        add(&t, b.d[i]);
    }
    size_t n = dec(&t, NULL, m, 4);
    CHECK(n == 2);
    if (n == 2) {
        CHECK(m[0].id == 0x5A3C1 && m[0].repeats == 2);
        CHECK(m[1].id == 0x12345 && m[1].button == 6 && m[1].repeats == 3);
    }
    /* Room for one message only. */
    CHECK(dec(&t, NULL, m, 1) == 1 && m[0].id == 0x5A3C1);

    /* min_repeats is honoured. */
    rfdec_opts_t o = {3, 0, false};
    n = dec(&t, &o, m, 4);
    CHECK(n == 1 && m[0].id == 0x12345);
    o.min_repeats = 4;
    CHECK(dec(&t, &o, m, 4) == 0);
    ev1527(&t, EV_CODE, 300, 1, false);
    CHECK(dec(&t, NULL, m, 4) == 0);            /* default 2: one frame is not enough */
    o.min_repeats = 1;
    CHECK(dec(&t, &o, m, 4) == 1 && m[0].repeats == 1);
    ht12e(&t, 0xA5C, 300, 1, true);
    CHECK(dec(&t, NULL, m, 4) == 0);
    o.min_repeats = 1;
    CHECK(dec(&t, &o, m, 4) == 1);
    /* Oregon: one copy is enough by default; with min_repeats 2 it is not. */
    oregon_build(&t, NIB_1D20, 17, false, 488, 0, 1);
    CHECK(dec(&t, NULL, m, 4) == 1);
    o.min_repeats = 2;
    CHECK(dec(&t, &o, m, 4) == 0);
}

static void test_truncated(void)
{
    rfdec_msg_t m[4];
    tr_t t;
    /* Every frame loses its last 4 bits. */
    t.n = 0;
    for (int r = 0; r < 3; r++) {
        add(&t, 300);
        add(&t, 9300);
        for (int i = 0; i < 20; i++) {
            add(&t, (i & 1) ? 900 : 300);
            add(&t, (i & 1) ? 300 : 900);
        }
    }
    CHECK(dec(&t, NULL, m, 4) == 0);
    /* The final frame is cut short; the complete ones still count. */
    ev1527(&t, EV_CODE, 300, 3, false);
    t.n -= 12;
    size_t n = dec(&t, NULL, m, 4);
    CHECK(n == 1 && m[0].repeats == 2);
    pt2262(&t, (const uint8_t[12]){0, 1, 2, 2, 1, 0, 1, 2, 1, 0, 0, 1}, 300, 2);
    t.n -= 2;
    CHECK(dec(&t, NULL, m, 4) == 0);
    ht12e(&t, 0xA5C, 300, 3, true);
    t.n -= 4;
    n = dec(&t, NULL, m, 4);
    CHECK(n == 1 && m[0].repeats == 2);
}

static void test_edges(void)
{
    rfdec_msg_t m[4];
    uint16_t zeros[200];
    memset(zeros, 0, sizeof zeros);
    CHECK(rfdec_decode(zeros, 200, NULL, m, 4) == 0);
    CHECK(rfdec_decode(zeros, 0, NULL, m, 4) == 0);
    CHECK(rfdec_decode(zeros, 1, NULL, m, 4) == 0);
    CHECK(rfdec_decode(zeros, 7, NULL, m, 4) == 0);
    CHECK(rfdec_decode(NULL, 10, NULL, m, 4) == 0);
    CHECK(rfdec_decode(zeros, 10, NULL, NULL, 4) == 0);
    CHECK(rfdec_decode(zeros, 10, NULL, m, 0) == 0);
    uint16_t same[300];
    for (size_t i = 0; i < 300; i++) {
        same[i] = 500;
    }
    CHECK(rfdec_decode(same, 300, NULL, m, 4) == 0);
    for (size_t i = 0; i < 300; i++) {
        same[i] = 65535;
    }
    CHECK(rfdec_decode(same, 300, NULL, m, 4) == 0);
    /* More durations than the decoder reads. */
    uint16_t big[3000];
    for (size_t i = 0; i < 3000; i++) {
        big[i] = (uint16_t)(300 + (i % 7) * 100);
    }
    CHECK(rfdec_decode(big, 3000, NULL, m, 4) == 0);
    rfdec_analysis_t an;
    CHECK(!rfdec_analyze(zeros, 200, &an));
    CHECK(!rfdec_analyze(zeros, 0, &an));
    CHECK(!rfdec_analyze(same, 300, &an));
    CHECK(!rfdec_analyze(NULL, 0, &an));
    char buf[4];
    rfdec_msg_t g;
    memset(&g, 0, sizeof g);
    g.proto = RFDEC_EV1527;
    g.repeats = 3;
    CHECK(rfdec_format(&g, buf, sizeof buf) == 3 && strcmp(buf, "EV1") == 0);
    CHECK(rfdec_format(&g, buf, 1) == 0);
    CHECK(rfdec_format(&g, NULL, 10) == 0);
    CHECK(strcmp(rfdec_proto_name(RFDEC_HT12E), "HT12E") == 0);
    CHECK(strcmp(rfdec_proto_name(99), "?") == 0);
}

static void test_noise(void)
{
    rfdec_msg_t m[4];
    rfdec_opts_t o2 = {2, 0, false};
    tr_t t;
    int hits = 0, hits_def = 0;
    rng_state = 99;
    for (int i = 0; i < 2000; i++) {
        t.n = 0;
        size_t len = 16 + rnd() % 400;
        for (size_t k = 0; k < len; k++) {
            add(&t, 30 + rnd() % 3000);
        }
        hits += (int)dec(&t, &o2, m, 4);
        hits_def += (int)dec(&t, NULL, m, 4);
    }
    CHECK(hits == 0);
    CHECK(hits_def == 0);

    /* Noise with the right kinds of durations: short, long and now and then a long gap. */
    hits = 0;
    int hits_or = 0;
    for (int i = 0; i < 2000; i++) {
        t.n = 0;
        uint32_t T = 250 + rnd() % 300;
        size_t len = 40 + rnd() % 300;
        for (size_t k = 0; k < len; k++) {
            uint32_t r = rnd() % 40;
            add(&t, r == 0 ? 31 * T : (r < 20 ? T : 3 * T));
        }
        hits += (int)dec(&t, &o2, m, 4);
        hits_or += (int)dec(&t, NULL, m, 4);
    }
    CHECK(hits == 0);
    CHECK(hits_or == 0);

    /* Manchester-like noise: random half-bit runs. */
    int hits_m = 0;
    for (int i = 0; i < 2000; i++) {
        t.n = 0;
        size_t len = 80 + rnd() % 300;
        for (size_t k = 0; k < len; k++) {
            add(&t, (rnd() & 1) ? 488 : 976);
        }
        hits_m += (int)dec(&t, NULL, m, 4);
    }
    CHECK(hits_m == 0);
}

/* ---- analyzer ---- */

static bool bits_equal(const rfdec_analysis_t *a, const uint8_t *bit, size_t n)
{
    if (a->nbits < n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (((a->bits[i >> 3] >> (7 - (i & 7))) & 1) != bit[i]) {
            return false;
        }
    }
    return true;
}

static void test_analyze(void)
{
    uint8_t bit[40];
    rfdec_analysis_t an;
    for (int jit = 0; jit < 2; jit++) {
        for (int i = 0; i < 40; i++) {
            bit[i] = (uint8_t)((rnd() >> 3) & 1);
        }
        bit[0] = 1;
        bit[1] = 0;
        bit[2] = 1;
        bit[3] = 1;
        rng_state = 4242;
        tr_t t;

        /* PWM: 3T high 1T low is a 1. A 31T sync first. */
        t.n = 0;
        add(&t, 300);
        add(&t, 9300);
        for (int i = 0; i < 40; i++) {
            add(&t, bit[i] ? 900 : 300);
            add(&t, bit[i] ? 300 : 900);
        }
        if (jit) {
            jitter(&t, 15);
        }
        CHECK(rfdec_analyze(t.d, t.n, &an));
        CHECK(an.shape == RFDEC_SHAPE_PWM);
        CHECK(an.nbits == 40 && bits_equal(&an, bit, 40));
        CHECK(near(an.short_us, 300, 15) && near(an.long_us, 900, 15));
        CHECK(an.sync_us > 7000);

        /* PPM: a constant 300 us pulse; the gap is 600 (0) or 1200 (1). */
        t.n = 0;
        add(&t, 300);
        add(&t, 12000);
        for (int i = 0; i < 40; i++) {
            add(&t, 300);
            add(&t, bit[i] ? 1200 : 600);
        }
        if (jit) {
            jitter(&t, 15);
        }
        CHECK(rfdec_analyze(t.d, t.n, &an));
        CHECK(an.shape == RFDEC_SHAPE_PPM);
        CHECK(an.nbits == 40 && bits_equal(&an, bit, 40));
        CHECK(near(an.short_us, 600, 15) && near(an.long_us, 1200, 15));

        /* Manchester: a 1 is on-off, a 0 is off-on; half bit 500 us. */
        uint8_t hv[100];
        size_t nh = 0;
        for (int i = 0; i < 40; i++) {
            hv[nh++] = bit[i];
            hv[nh++] = (uint8_t)!bit[i];
        }
        t.n = 0;
        size_t i = 0;
        while (i < nh) {
            size_t j = i;
            while (j < nh && hv[j] == hv[i]) {
                j++;
            }
            add(&t, (uint32_t)(j - i) * 500);
            i = j;
        }
        /* starts with a pulse because bit[0] is 1 */
        if (jit) {
            jitter(&t, 15);
        }
        CHECK(rfdec_analyze(t.d, t.n, &an));
        CHECK(an.shape == RFDEC_SHAPE_MANCHESTER);
        CHECK(an.nbits >= 38 && bits_equal(&an, bit, 38));
        CHECK(near(an.short_us, 500, 15));
    }
    /* Generic output in rfdec_decode, only when asked for. */
    tr_t t;
    rfdec_msg_t m[2];
    t.n = 0;
    add(&t, 300);
    add(&t, 9300);
    for (int i = 0; i < 40; i++) {
        add(&t, bit[i] ? 700 : 250);
        add(&t, bit[i] ? 250 : 700);
    }
    CHECK(dec(&t, NULL, m, 2) == 0);
    rfdec_opts_t o = {0, 0, true};
    CHECK(dec(&t, &o, m, 2) == 1);
    CHECK(m[0].proto == RFDEC_GENERIC && m[0].nbits == 40 && m[0].repeats == 1);
    char buf[60];
    rfdec_format(&m[0], buf, sizeof buf);
    CHECK(strcmp(buf, "generic 40 bits") == 0);
}

int main(void)
{
    test_ev1527();
    test_pt2262();
    test_ht12e();
    test_oregon();
    test_jitter();
    test_glitches();
    test_repeats();
    test_truncated();
    test_edges();
    test_noise();
    test_analyze();
    return DONE();
}
