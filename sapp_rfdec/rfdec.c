/* Decoders for on-off-keyed 433/315 MHz remotes and sensors, see rfdec.h and CLEAN-ROOM.md. */
#include "rfdec.h"

#include <stdio.h>
#include <string.h>

#define MAXD        1024u   /* durations read from one burst */
#define GLITCH_US   50u     /* shorter pulses and gaps are noise */
#define LIST_MAX    16u     /* distinct frames kept while a burst is decoded */
#define OR_HALVES   1536u   /* half bits kept for Oregon decoding */
#define OR_NIB_MAX  24u

typedef struct {
    rfdec_msg_t list[LIST_MAX];
    size_t n;
} flist_t;

const char *rfdec_proto_name(uint8_t proto)
{
    switch (proto) {
    case RFDEC_EV1527:    return "EV1527";
    case RFDEC_PT2262:    return "PT2262";
    case RFDEC_HT12E:     return "HT12E";
    case RFDEC_OREGON_V2: return "Oregon v2.1";
    case RFDEC_OREGON_V3: return "Oregon v3";
    case RFDEC_GENERIC:   return "generic";
    default:              return "?";
    }
}

/* ---- shared helpers ---- */

/* Merge glitches into their neighbors so the pulse/gap alternation stays intact: a glitch and the
   duration after it are added to the one before it. Returns the new count. */
static size_t clean(const uint16_t *us, size_t n, uint16_t *o)
{
    size_t m = 0;
    if (n > MAXD) {
        n = MAXD;
    }
    for (size_t i = 0; i < n;) {
        if (us[i] >= GLITCH_US) {
            o[m++] = us[i++];
            continue;
        }
        if (m == 0) {
            i += 2;     /* a glitch pulse at the start goes with the gap after it */
            continue;
        }
        if (i + 1 >= n) {
            break;      /* a glitch at the very end */
        }
        uint32_t s = (uint32_t)o[m - 1] + us[i] + us[i + 1];
        o[m - 1] = s > 65535u ? 65535u : (uint16_t)s;
        i += 2;
    }
    return m;
}

static bool within(uint32_t v, uint32_t nom, uint32_t tol)
{
    return v * 100u >= nom * (100u - tol) && v * 100u <= nom * (100u + tol);
}

static void put_bit(uint8_t *bits, unsigned i, unsigned v)
{
    if (v) {
        bits[i >> 3] |= (uint8_t)(0x80u >> (i & 7u));
    }
}

static uint32_t get_bits(const uint8_t *bits, unsigned from, unsigned count)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned b = from + i;
        v = (v << 1) | ((bits[b >> 3] >> (7u - (b & 7u))) & 1u);
    }
    return v;
}

/* Add a decoded frame, or count it as a repeat of one already seen. */
static void add_msg(flist_t *fl, const rfdec_msg_t *m)
{
    size_t nbytes = ((size_t)m->nbits + 7u) / 8u;
    for (size_t i = 0; i < fl->n; i++) {
        rfdec_msg_t *e = &fl->list[i];
        if (e->proto == m->proto && e->nbits == m->nbits && e->model == m->model &&
            memcmp(e->bits, m->bits, nbytes) == 0) {
            if (e->repeats < 255) {
                e->repeats++;
            }
            return;
        }
    }
    if (fl->n < LIST_MAX) {
        fl->list[fl->n++] = *m;
    }
}

/* ---- fixed-code remotes: EV1527, PT2262, HT12E ---- */

/* A pair is a pulse and the gap after it. A "long" pair has a gap much longer than its pulse and
   than the pair before it: the sync of EV1527 and PT2262, the pilot of HT12E. */
static bool is_long(const uint16_t *d, size_t k)
{
    uint32_t p = d[2 * k], g = d[2 * k + 1];
    if (g < 10u * p) {
        return false;
    }
    if (k > 0 && g < 5u * ((uint32_t)d[2 * k - 2] + d[2 * k - 1])) {
        return false;
    }
    return true;
}

/* Bits of EV1527 and PT2262 are four base clocks: 1 high and 3 low is a 0, 3 high and 1 low is a
   1. Returns the base clock, or 0 when a pair does not fit. bit[] gets one 0/1 per pair. */
static uint32_t pairs_to_bits_4t(const uint16_t *d, size_t s, size_t count, uint32_t tol, uint8_t *bit)
{
    uint32_t sum = 0;
    for (size_t i = 0; i < count; i++) {
        sum += (uint32_t)d[2 * (s + i)] + d[2 * (s + i) + 1];
    }
    uint32_t t = sum / (4u * (uint32_t)count);
    if (t == 0) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        uint32_t p = d[2 * (s + i)], g = d[2 * (s + i) + 1];
        if (within(p, t, tol) && within(g, 3u * t, tol)) {
            bit[i] = 0;
        } else if (within(p, 3u * t, tol) && within(g, t, tol)) {
            bit[i] = 1;
        } else {
            return 0;
        }
    }
    return t;
}

/* The sync is one base clock high and 31 low. */
static bool sync_ok(const uint16_t *d, size_t k, uint32_t t, uint32_t tol)
{
    return within(d[2 * k], t, tol) && within(d[2 * k + 1], 31u * t, tol);
}

static void try_segment(const uint16_t *d, size_t s, size_t count, long pre, long lone,
                        uint32_t tol, flist_t *fl)
{
    uint8_t bit[24];
    uint32_t t = pairs_to_bits_4t(d, s, count, tol, bit);
    if (t == 0) {
        return;
    }
    if (pre >= 0 && !sync_ok(d, (size_t)pre, t, tol)) {
        return;
    }
    if (lone >= 0 && !within(d[lone], t, tol)) {
        return;
    }
    rfdec_msg_t m;
    memset(&m, 0, sizeof m);
    m.short_us = (uint16_t)t;
    m.long_us = (uint16_t)(3u * t);
    m.repeats = 1;
    m.nbits = 24;
    /* EV1527 and PT2262 look the same on the air: 24 pairs after the sync. A tri-state symbol is
       two pairs and 1 0 is not one of them, so a frame with such a pair is EV1527. A frame
       without one fits both; about 3 in 100 random EV1527 codes do, and it is reported as
       PT2262. */
    uint8_t sym[12];
    bool tri = true;
    for (unsigned i = 0; i < 12; i++) {
        unsigned a = bit[2 * i], b = bit[2 * i + 1];
        if (a == 1 && b == 0) {
            tri = false;
            break;
        }
        sym[i] = (uint8_t)(a == b ? a : 2);
    }
    if (!tri) {
        m.proto = RFDEC_EV1527;
        for (unsigned i = 0; i < 24; i++) {
            put_bit(m.bits, i, bit[i]);
        }
        m.id = get_bits(m.bits, 0, 20);
        m.button = (uint8_t)get_bits(m.bits, 20, 4);
        m.flags = RFDEC_F_BUTTON;
    } else {
        m.proto = RFDEC_PT2262;
        for (unsigned i = 0; i < 12; i++) {
            put_bit(m.bits, 2 * i, sym[i] == 2);
            put_bit(m.bits, 2 * i + 1, sym[i] == 1);
        }
        m.id = get_bits(m.bits, 0, 16);
        if (sym[8] != 2 && sym[9] != 2 && sym[10] != 2 && sym[11] != 2) {
            m.button = (uint8_t)((sym[8] << 3) | (sym[9] << 2) | (sym[10] << 1) | sym[11]);
            m.flags = RFDEC_F_BUTTON;
        }
    }
    add_msg(fl, &m);
}

static void scan_4t(const uint16_t *d, size_t m, uint32_t tol, flist_t *fl)
{
    size_t np = m / 2;
    bool lone = (m & 1u) != 0;
    size_t s = 0;
    for (size_t k = 0; k <= np; k++) {
        if (k < np && !is_long(d, k)) {
            continue;
        }
        size_t count = k - s;
        if (count == 24) {
            long pre = s > 0 ? (long)(s - 1) : -1;
            long ln = (k == np && lone) ? (long)(2 * np) : -1;
            try_segment(d, s, count, pre, ln, tol, fl);
        }
        s = k + 1;
    }
}

/* HT12E: each bit is 3 oscillator periods, 1 high and 2 low for a 0, 2 high and 1 low for a 1. A word is 8
   address bits and 4 data bits; the pilot of 36 periods low follows it and shows up here as the
   long gap of the 12th pair. A word is 12 pairs between two long gaps (or a burst edge). */
static void ht_word(const uint16_t *d, size_t s, size_t e, bool last_gap, uint32_t tol, flist_t *fl)
{
    uint32_t sum = 0;
    for (size_t i = 0; i < 11; i++) {
        sum += (uint32_t)d[2 * (s + i)] + d[2 * (s + i) + 1];
    }
    uint32_t a = sum / 33u;
    if (a == 0) {
        return;
    }
    uint8_t bit[12];
    for (size_t i = 0; i < 12; i++) {
        uint32_t p = d[2 * (s + i)];
        if (within(p, a, tol)) {
            bit[i] = 0;
        } else if (within(p, 2u * a, tol)) {
            bit[i] = 1;
        } else {
            return;
        }
        if (i < 11 && !within(p + d[2 * (s + i) + 1], 3u * a, tol)) {
            return;
        }
    }
    if (last_gap && !is_long(d, e) && !within(d[2 * e] + (uint32_t)d[2 * e + 1], 3u * a, tol)) {
        return;
    }
    rfdec_msg_t m;
    memset(&m, 0, sizeof m);
    m.proto = RFDEC_HT12E;
    m.nbits = 12;
    for (unsigned i = 0; i < 12; i++) {
        put_bit(m.bits, i, bit[i]);
    }
    m.id = get_bits(m.bits, 0, 8);
    m.button = (uint8_t)get_bits(m.bits, 8, 4);
    m.flags = RFDEC_F_BUTTON;
    m.short_us = (uint16_t)a;
    m.long_us = (uint16_t)(2u * a);
    m.repeats = 1;
    add_msg(fl, &m);
}

static void scan_ht12(const uint16_t *d, size_t m, uint32_t tol, flist_t *fl)
{
    size_t np = m / 2;
    bool lone = (m & 1u) != 0;
    long prev = -1;
    for (size_t k = 0; k <= np; k++) {
        long e = -1;
        bool gap = true;
        if (k < np) {
            if (is_long(d, k)) {
                e = (long)k;
            }
        } else if (lone) {
            e = (long)np;
            gap = false;
        } else if (np > 0 && !is_long(d, np - 1)) {
            e = (long)(np - 1);
        }
        if (e < 0) {
            continue;
        }
        if (e - prev == 12) {
            ht_word(d, (size_t)(prev + 1), (size_t)e, gap, tol, fl);
        }
        prev = e;
    }
}

/* ---- Oregon Scientific v2.1 and v3 ---- */

static void sort_u16(uint16_t *v, size_t n)
{
    for (size_t i = 1; i < n; i++) {
        uint16_t x = v[i];
        size_t j = i;
        while (j > 0 && v[j - 1] > x) {
            v[j] = v[j - 1];
            j--;
        }
        v[j] = x;
    }
}

/* Refine a half-bit time guess: round every duration to one or two half bits and average what
   it comes to per half bit. (Pulses are a little shorter and gaps a little longer than ideal on
   the air; the two cancel in the average.) */
static uint32_t oregon_refine(const uint16_t *d, size_t m, uint32_t h)
{
    for (int pass = 0; pass < 2; pass++) {
        if (h < 50u) {
            return 0;
        }
        uint32_t acc = 0, c = 0;
        for (size_t i = 0; i < m; i++) {
            uint32_t k = (2u * d[i] + h) / (2u * h);
            if (k == 1 || k == 2) {
                acc += d[i] / k;
                c++;
            }
        }
        if (c == 0) {
            return 0;
        }
        h = acc / c;
    }
    return h;
}

/* Starting guesses for the half-bit time. The distance between two rising edges is at least two
   half bits, so the low end of those distances is two half bits (or four, when the v2.1
   preamble, which is nothing but two-half-bit runs, outweighs the data); the shortest few
   durations are a third guess. Each is tried in turn by the caller. */
static size_t oregon_guesses(const uint16_t *d, size_t m, uint32_t *g)
{
    uint16_t r[MAXD / 2];
    size_t nr = 0;
    for (size_t i = 0; i + 1 < m; i += 2) {
        uint32_t s = (uint32_t)d[i] + d[i + 1];
        r[nr++] = s > 65535u ? 65535u : (uint16_t)s;
    }
    if (nr < 12) {
        return 0;
    }
    sort_u16(r, nr);
    uint32_t x = r[nr / 5];
    uint32_t sum = 0, cnt = 0;
    for (size_t i = 0; i < nr && r[i] <= x + x / 5u; i++) {
        sum += r[i];
        cnt++;
    }
    uint32_t mean = sum / cnt;
    uint16_t all[MAXD];
    memcpy(all, d, m * sizeof d[0]);
    sort_u16(all, m);
    uint32_t cand[3] = {mean / 2u, mean / 4u, all[m / 10]};
    size_t n = 0;
    for (size_t i = 0; i < 3; i++) {
        uint32_t h = oregon_refine(d, m, cand[i]);
        bool dup = false;
        for (size_t j = 0; j < n; j++) {
            dup = dup || (h * 100u < g[j] * 105u && g[j] * 100u < h * 105u);
        }
        if (h >= 100u && h <= 1500u && !dup) {
            g[n++] = h;
        }
    }
    return n;
}

static unsigned nib_sum(const uint8_t *nib, unsigned count)
{
    unsigned s = 0;
    for (unsigned i = 0; i < count; i++) {
        s += nib[i];
    }
    return s;
}

/* Message length in nibbles, not counting the post-amble, for the IDs whose layout the protocol
   document gives. 0 for others. */
static unsigned oregon_len(unsigned model)
{
    switch (model) {
    case 0x1D20:    /* THGR122N, THGN123N */
    case 0xF824:    /* THGR810, THGN801 */
    case 0xF8B4:    /* THGR8101 */
        return 17;
    case 0xEC40:    /* THN132N, THR238NF */
        return 14;
    default:
        return 0;
    }
}

static bool bcd(unsigned n) { return n <= 9; }

/* Check and decode nibbles that follow the sync. Returns the nibble count of the message (with
   no post-amble) or 0. */
static unsigned oregon_message(const uint8_t *nib, unsigned avail, uint8_t proto, uint32_t h, flist_t *fl)
{
    if (avail < 12) {
        return 0;
    }
    unsigned model = ((unsigned)nib[0] << 12) | (nib[1] << 8) | (nib[2] << 4) | nib[3];
    unsigned len = oregon_len(model);
    if (len) {
        if (avail < len) {
            return 0;
        }
    } else {
        /* An ID without a documented layout: the checksum is the only length hint. */
        for (unsigned l = 12; l <= avail && l <= OR_NIB_MAX; l++) {
            if ((nib_sum(nib, l - 2) & 0xFFu) == (unsigned)(nib[l - 2] | (nib[l - 1] << 4))) {
                len = l;
                break;
            }
        }
        if (!len) {
            return 0;
        }
    }
    if ((nib_sum(nib, len - 2) & 0xFFu) != (unsigned)(nib[len - 2] | (nib[len - 1] << 4))) {
        return 0;
    }
    rfdec_msg_t m;
    memset(&m, 0, sizeof m);
    m.proto = proto;
    m.model = (uint16_t)model;
    m.id = (uint32_t)((nib[5] << 4) | nib[6]);
    m.batt_low = (nib[7] & 4u) != 0;
    m.flags = RFDEC_F_BATT;
    if (nib[4] == 1 || nib[4] == 2 || nib[4] == 4 || nib[4] == 8) {
        /* The channel is sent as a single set bit; 4 and 8 for channels 3 and 4 follow the
           same rule (the document lists channels 1 to 3). */
        m.channel = (uint8_t)(nib[4] == 1 ? 1 : nib[4] == 2 ? 2 : nib[4] == 4 ? 3 : 4);
        m.flags |= RFDEC_F_CHAN;
    }
    if (len == 17 || len == 14) {
        /* Temperature: three BCD digits, tenths first; the sign nibble is non-zero for minus. */
        if (!bcd(nib[8]) || !bcd(nib[9]) || !bcd(nib[10])) {
            return 0;
        }
        int t = nib[8] + 10 * nib[9] + 100 * nib[10];
        m.temp_c_x10 = (int16_t)(nib[11] ? -t : t);
        m.flags |= RFDEC_F_TEMP;
    }
    if (len == 17) {
        if (!bcd(nib[12]) || !bcd(nib[13])) {
            return 0;
        }
        m.hum_pct = (uint8_t)(nib[12] + 10 * nib[13]);
        m.flags |= RFDEC_F_HUM;
    }
    m.nbits = (uint8_t)(4u * len);
    for (unsigned i = 0; i < len; i++) {
        m.bits[i / 2] |= (uint8_t)(nib[i] << ((i & 1u) ? 0 : 4));
    }
    m.short_us = (uint16_t)h;
    m.long_us = (uint16_t)(2u * h);
    m.repeats = 1;
    add_msg(fl, &m);
    return len;
}

/* u[] holds one bit per element (0, 1, or 2 for an invalid one) with the preamble of ones, the
   sync nibble 0, 1, 0, 1 (an A sent least significant bit first) and then the nibbles. */
static void oregon_search(const uint8_t *u, size_t nu, size_t min_ones, uint8_t proto, uint32_t h,
                          flist_t *fl)
{
    size_t ones = 0;
    for (size_t i = 0; i < nu;) {
        if (u[i] == 1) {
            ones++;
            i++;
            continue;
        }
        if (ones >= min_ones && i + 4 <= nu && u[i] == 0 && u[i + 1] == 1 && u[i + 2] == 0 && u[i + 3] == 1) {
            uint8_t nib[OR_NIB_MAX];
            unsigned cnt = 0;
            size_t p = i + 4;
            while (cnt < OR_NIB_MAX && p + 4 <= nu && u[p] < 2 && u[p + 1] < 2 && u[p + 2] < 2 && u[p + 3] < 2) {
                nib[cnt++] = (uint8_t)(u[p] | (u[p + 1] << 1) | (u[p + 2] << 2) | (u[p + 3] << 3));
                p += 4;
            }
            unsigned len = oregon_message(nib, cnt, proto, h, fl);
            /* Skip the message and its two post-amble nibbles, so a second copy that follows
               without a gap is found. */
            i += 4 + (len ? 4u * (len + 2u) : 4u);
            ones = 0;
            continue;
        }
        ones = 0;
        i++;
    }
}

static void oregon_try(const uint16_t *d, size_t m, uint32_t h, flist_t *fl)
{
    uint8_t hv[OR_HALVES];
    size_t nh = 0;
    for (size_t i = 0; i < m && nh + 2 < OR_HALVES; i++) {
        uint32_t k = (2u * d[i] + h) / (2u * h);
        if (k == 1 || k == 2) {
            for (uint32_t j = 0; j < k; j++) {
                hv[nh++] = (uint8_t)((i & 1u) == 0);
            }
        } else {
            hv[nh++] = 2;   /* a duration that is no half-bit multiple breaks the stream */
            hv[nh++] = 2;
        }
    }
    if (nh & 1u) {
        hv[nh++] = 0;   /* the burst ended with the last pulse's gap not captured */
    }
    for (unsigned a = 0; a < 2; a++) {
        uint8_t line[OR_HALVES / 2];
        size_t nl = nh > a ? (nh - a) / 2 : 0;
        for (size_t j = 0; j < nl; j++) {
            uint8_t x = hv[a + 2 * j], y = hv[a + 2 * j + 1];
            /* A 1 is on then off; a 0 is off then on. */
            line[j] = (uint8_t)((x == 1 && y == 0) ? 1 : (x == 0 && y == 1) ? 0 : 2);
        }
        oregon_search(line, nl, 10, RFDEC_OREGON_V3, h, fl);
        /* v2.1 sends every bit twice, inverted first. Keep the second of each pair. */
        for (unsigned c = 0; c < 2; c++) {
            uint8_t un[OR_HALVES / 4];
            size_t nu = nl > c ? (nl - c) / 2 : 0;
            for (size_t j = 0; j < nu; j++) {
                uint8_t x = line[c + 2 * j], y = line[c + 2 * j + 1];
                un[j] = (uint8_t)((x == 0 && y == 1) ? 1 : (x == 1 && y == 0) ? 0 : 2);
            }
            oregon_search(un, nu, 8, RFDEC_OREGON_V2, h, fl);
        }
    }
}

static void scan_oregon(const uint16_t *d, size_t m, flist_t *fl)
{
    if (m < 60) {
        return;
    }
    uint32_t g[3];
    size_t ng = oregon_guesses(d, m, g);
    for (size_t i = 0; i < ng && fl->n == 0; i++) {
        oregon_try(d, m, g[i], fl);
    }
}

/* ---- decode ---- */

size_t rfdec_decode(const uint16_t *us, size_t n, const rfdec_opts_t *opts, rfdec_msg_t *out, size_t max)
{
    if (!us || !out || max == 0 || n < 8) {
        return 0;
    }
    uint32_t tol = 30;
    uint32_t min_fixed = 2, min_or = 1;
    bool generic = false;
    if (opts) {
        if (opts->tolerance_pct) {
            tol = opts->tolerance_pct < 5 ? 5u : opts->tolerance_pct > 60 ? 60u : opts->tolerance_pct;
        }
        if (opts->min_repeats) {
            min_fixed = min_or = opts->min_repeats;
        }
        generic = opts->generic;
    }

    uint16_t d[MAXD + 1];
    size_t m = clean(us, n, d);
    flist_t fl;
    fl.n = 0;
    if (m >= 8) {
        scan_4t(d, m, tol, &fl);
        scan_ht12(d, m, tol, &fl);
        scan_oregon(d, m, &fl);
    }

    size_t w = 0;
    for (size_t i = 0; i < fl.n && w < max; i++) {
        bool oregon = fl.list[i].proto == RFDEC_OREGON_V2 || fl.list[i].proto == RFDEC_OREGON_V3;
        if (fl.list[i].repeats >= (oregon ? min_or : min_fixed)) {
            out[w++] = fl.list[i];
        }
    }
    if (w == 0 && generic) {
        rfdec_analysis_t an;
        if (rfdec_analyze(us, n, &an) && an.nbits >= 8) {
            rfdec_msg_t *g = &out[0];
            memset(g, 0, sizeof *g);
            g->proto = RFDEC_GENERIC;
            g->nbits = (uint8_t)(an.nbits > 128 ? 128 : an.nbits);
            memcpy(g->bits, an.bits, sizeof g->bits);
            g->short_us = an.short_us;
            g->long_us = an.long_us;
            g->repeats = 1;
            w = 1;
        }
    }
    return w;
}

/* ---- analyzer ---- */

/* Two-means on a list of durations. Returns the ratio of the high center to the low one in
   percent (100 when there is a single value), and the centers. */
static uint32_t two_means(const uint16_t *v, size_t n, uint32_t *c1, uint32_t *c2)
{
    uint32_t lo = 65535, hi = 0;
    for (size_t i = 0; i < n; i++) {
        lo = v[i] < lo ? v[i] : lo;
        hi = v[i] > hi ? v[i] : hi;
    }
    uint32_t a = lo, b = hi;
    for (int it = 0; it < 12; it++) {
        uint32_t sa = 0, na = 0, sb = 0, nb = 0;
        uint32_t mid = (a + b) / 2;
        for (size_t i = 0; i < n; i++) {
            if (v[i] <= mid) {
                sa += v[i];
                na++;
            } else {
                sb += v[i];
                nb++;
            }
        }
        if (na) {
            a = sa / na;
        }
        if (nb) {
            b = sb / nb;
        }
    }
    *c1 = a;
    *c2 = b;
    return a ? b * 100u / a : 100u;
}

bool rfdec_analyze(const uint16_t *us, size_t n, rfdec_analysis_t *out)
{
    if (!us || !out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    uint16_t d[MAXD + 1];
    size_t m = clean(us, n, d);
    if (m < 16) {
        return false;
    }

    uint16_t sorted[MAXD];
    memcpy(sorted, d, m * sizeof d[0]);
    sort_u16(sorted, m);
    uint32_t u = sorted[m / 10];
    uint32_t outlier = 12u * u;

    /* The longest run of durations between outliers is the frame. */
    size_t best_s = 0, best_n = 0, run_s = 0;
    for (size_t i = 0; i <= m; i++) {
        bool is_out = i < m && d[i] > outlier;
        if (is_out && d[i] > out->sync_us) {
            out->sync_us = d[i];
        }
        if (i == m || is_out) {
            if (i - run_s > best_n) {
                best_n = i - run_s;
                best_s = run_s;
            }
            run_s = i + 1;
        }
    }
    if ((best_s & 1u) != 0) {
        /* The frame starts with a gap: its first duration belongs to the sync. */
        best_s++;
        best_n--;
    }
    if (best_n < 16) {
        return false;
    }
    const uint16_t *f = &d[best_s];
    size_t np = (best_n + 1) / 2, ng = best_n / 2;

    uint16_t pv[MAXD / 2 + 1], gv[MAXD / 2 + 1];
    uint32_t sums = 0;
    uint64_t sumsq = 0;
    for (size_t i = 0; i < np; i++) {
        pv[i] = f[2 * i];
    }
    for (size_t i = 0; i < ng; i++) {
        gv[i] = f[2 * i + 1];
        uint32_t s = (uint32_t)pv[i] + gv[i];
        sums += s;
        sumsq += (uint64_t)s * s;
    }
    uint32_t p1, p2, g1, g2;
    uint32_t pr = two_means(pv, np, &p1, &p2);
    uint32_t gr = two_means(gv, ng, &g1, &g2);
    bool pb = pr >= 150, gb = gr >= 150;
    /* How much the pair length varies: constant for PWM and PPM, mixed for Manchester. */
    uint64_t mean = sums / (uint32_t)ng;
    uint64_t msq = sumsq / ng;
    uint64_t var = msq > mean * mean ? msq - mean * mean : 0;
    bool constant = var * 10000u < mean * mean * 324u;   /* deviation under 18 percent */

    if (!pb && gb) {
        out->shape = RFDEC_SHAPE_PPM;
        out->short_us = (uint16_t)g1;
        out->long_us = (uint16_t)g2;
        uint32_t mid = (g1 + g2) / 2;
        for (size_t i = 0; i < ng && out->nbits < 512; i++) {
            put_bit(out->bits, out->nbits, gv[i] > mid);
            out->nbits++;
        }
        return out->nbits >= 8;
    }
    if (pb && (!gb || constant)) {
        out->shape = RFDEC_SHAPE_PWM;
        out->short_us = (uint16_t)p1;
        out->long_us = (uint16_t)p2;
        uint32_t mid = (p1 + p2) / 2;
        for (size_t i = 0; i < ng && out->nbits < 512; i++) {
            put_bit(out->bits, out->nbits, pv[i] > mid);
            out->nbits++;
        }
        return out->nbits >= 8;
    }
    if (pb && gb && pr <= 260 && gr <= 260) {
        /* Manchester: durations are one or two half bits. */
        uint32_t h = (p1 + g1) / 2;
        uint8_t hv[2 * MAXD + 4];
        size_t nh = 0;
        for (size_t i = 0; i < best_n && nh + 2 < sizeof hv; i++) {
            uint32_t k = (2u * f[i] + h) / (2u * h);
            if (k != 1 && k != 2) {
                break;
            }
            for (uint32_t j = 0; j < k; j++) {
                hv[nh++] = (uint8_t)((i & 1u) == 0);
            }
        }
        size_t bestn = 0;
        unsigned best_a = 0;
        for (unsigned a = 0; a < 2; a++) {
            size_t c = 0;
            while (a + 2 * c + 1 < nh && hv[a + 2 * c] != hv[a + 2 * c + 1]) {
                c++;
            }
            if (c > bestn) {
                bestn = c;
                best_a = a;
            }
        }
        for (size_t j = 0; j < bestn && out->nbits < 512; j++) {
            put_bit(out->bits, out->nbits, hv[best_a + 2 * j] == 1);
            out->nbits++;
        }
        if (out->nbits >= 8) {
            out->shape = RFDEC_SHAPE_MANCHESTER;
            out->short_us = (uint16_t)h;
            out->long_us = (uint16_t)(2u * h);
            return true;
        }
    }
    memset(out, 0, sizeof *out);
    return false;
}

/* ---- text ---- */

size_t rfdec_format(const rfdec_msg_t *m, char *buf, size_t cap)
{
    if (!buf || cap == 0) {
        return 0;
    }
    buf[0] = 0;
    if (!m) {
        return 0;
    }
    size_t w = 0;
#define ADD(...) do { \
        if (w < cap - 1) { \
            int r_ = snprintf(buf + w, cap - w, __VA_ARGS__); \
            if (r_ > 0) { \
                w += (size_t)r_ < cap - w ? (size_t)r_ : cap - w - 1; \
            } \
        } \
    } while (0)

    ADD("%s", rfdec_proto_name(m->proto));
    switch (m->proto) {
    case RFDEC_EV1527:
    case RFDEC_HT12E:
        ADD(" id 0x%X", (unsigned)m->id);
        break;
    case RFDEC_PT2262:
        ADD(" code ");
        for (unsigned i = 0; i < 12 && i * 2 + 1 < (unsigned)m->nbits; i++) {
            unsigned s = get_bits(m->bits, 2 * i, 2);
            ADD("%c", s == 0 ? '0' : s == 1 ? '1' : 'F');
        }
        break;
    case RFDEC_OREGON_V2:
    case RFDEC_OREGON_V3:
        ADD(" %04X", (unsigned)m->model);
        if (m->flags & RFDEC_F_CHAN) {
            ADD(" ch %u", (unsigned)m->channel);
        }
        ADD(" id 0x%02X", (unsigned)m->id);
        break;
    default:
        ADD(" %u bits", (unsigned)m->nbits);
        break;
    }
    if (m->flags & RFDEC_F_BUTTON) {
        ADD(" button 0x%X", (unsigned)m->button);
    }
    if (m->flags & RFDEC_F_TEMP) {
        int t = m->temp_c_x10;
        ADD(" temp %s%d.%dC", t < 0 ? "-" : "", (t < 0 ? -t : t) / 10, (t < 0 ? -t : t) % 10);
    }
    if (m->flags & RFDEC_F_HUM) {
        ADD(" hum %u%%", (unsigned)m->hum_pct);
    }
    if ((m->flags & RFDEC_F_BATT) && m->batt_low) {
        ADD(" battery low");
    }
    if (m->repeats > 1) {
        ADD(" x%u", (unsigned)m->repeats);
    }
#undef ADD
    return w;
}
