/* See include/bitdec.h and CLEAN-ROOM.md. */
#include "bitdec.h"
#include <string.h>

const char *bitdec_proto_name(uint8_t proto)
{
    switch (proto) {
    case BITDEC_POCSAG: return "POCSAG";
    default:            return "?";
    }
}

/* ---- bit cursor --------------------------------------------------------------------------- */

void bitcur_init(bitcur_t *c, const uint8_t *data, size_t nbits)
{
    c->data = data;
    c->nbits = nbits;
    c->pos = 0;
}

size_t bitcur_remaining(const bitcur_t *c)
{
    return c->pos < c->nbits ? c->nbits - c->pos : 0;
}

unsigned bitcur_at(const bitcur_t *c, size_t index)
{
    if (index >= c->nbits) return 0;
    return (c->data[index >> 3] >> (7u - (index & 7u))) & 1u;
}

uint32_t bitcur_read(bitcur_t *c, unsigned count)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < count; i++) {
        v = (v << 1) | bitcur_at(c, c->pos);
        if (c->pos < c->nbits) c->pos++;
    }
    return v;
}

/* 32-bit window at an absolute bit position (0-filled past the end). */
static uint32_t win32(const bitcur_t *c, size_t at)
{
    uint32_t w = 0;
    for (int i = 0; i < 32; i++) w = (w << 1) | bitcur_at(c, at + (size_t)i);
    return w;
}

/* ---- POCSAG codewords (ITU-R M.584) ------------------------------------------------------- */

#define POCSAG_SC   0x7CD215D8u          /* frame synchronisation codeword */
#define POCSAG_IDLE 0x7A89C197u          /* idle codeword */
#define POCSAG_BCH_G 0x769u              /* BCH(31,21) generator x^10+x^9+x^8+x^6+x^5+x^3+1 */

/* Remainder of a 31-bit value (bits 30..0) modulo the BCH generator: the 10-bit syndrome. */
static uint32_t bch_syndrome(uint32_t b)
{
    for (int i = 30; i >= 10; i--)
        if (b & (1u << i)) b ^= POCSAG_BCH_G << (i - 10);
    return b & 0x3FFu;
}

/*
 * Check and, if possible, correct one codeword in place. The top 31 bits are a BCH(31,21)
 * codeword and bit 0 is an even-parity bit over all 32. Corrects a single bit error (in the BCH
 * field or the parity bit) and detects two. Returns 1 if a bit was corrected, 0 if already clean,
 * -1 if uncorrectable.
 */
static int pocsag_fix(uint32_t *cwp)
{
    uint32_t cw = *cwp;
    uint32_t b = cw >> 1;                 /* 31 BCH bits */
    uint32_t s = bch_syndrome(b);
    int corrected = 0;

    if (s) {
        int at = -1;
        for (int p = 0; p <= 30; p++) {
            if (bch_syndrome(1u << p) == s) { at = p; break; }
        }
        if (at < 0) return -1;            /* syndrome is not any single-bit error */
        b ^= (1u << at);
        cw = (b << 1) | (cw & 1u);
        corrected = 1;
    }

    if (__builtin_popcount(cw) & 1u) {    /* parity must be even */
        if (s) return -1;                 /* a BCH fix plus a parity miss means >= 2 errors */
        corrected = 1;                    /* the single error was the parity bit; data is intact */
    }

    *cwp = cw;
    return corrected;
}

/* ---- message assembly --------------------------------------------------------------------- */

/* Character set for a numeric message. 0-9 are certain; 10-15 are the published M.584 overflow
 * characters (see CLEAN-ROOM.md - verify against a real capture). */
static const char POCSAG_NUM[16] = {
    '0','1','2','3','4','5','6','7','8','9','*','U',' ','-',')','('
};

#define ACC_BITS_CAP (BITDEC_POCSAG_TEXT_MAX * 7)   /* enough for the alphanumeric reading */
#define ACC_BYTES_CAP ((ACC_BITS_CAP + 7) / 8)

typedef struct {
    bool     valid;
    uint32_t address;
    uint8_t  function;
    bool     has_message;
    bool     inverted;
    uint8_t  bits[ACC_BYTES_CAP];
    uint16_t nbits;
    bool     truncated;
    uint16_t msg_codewords;
    uint8_t  corrected;
    uint8_t  errors;
} pocsag_acc_t;

static void acc_reset(pocsag_acc_t *a)
{
    memset(a, 0, sizeof(*a));
}

static unsigned acc_get(const pocsag_acc_t *a, uint16_t i)
{
    return (a->bits[i >> 3] >> (7u - (i & 7u))) & 1u;
}

/* Append `count` bits of `value` (its low `count` bits, most significant first). */
static void acc_push(pocsag_acc_t *a, uint32_t value, unsigned count)
{
    for (int i = (int)count - 1; i >= 0; i--) {
        if (a->nbits >= ACC_BITS_CAP) { a->truncated = true; return; }
        unsigned bit = (value >> i) & 1u;
        if (bit) a->bits[a->nbits >> 3] |= (uint8_t)(1u << (7u - (a->nbits & 7u)));
        a->nbits++;
    }
}

/* Decode the accumulated message bits into the numeric and alphanumeric readings. Groups are read
 * in transmission order; within a group the first bit is the least significant (bits are sent LSB
 * first within each character). */
static void acc_decode_text(const pocsag_acc_t *a, bitdec_pocsag_msg_t *m)
{
    /* numeric: 4-bit groups */
    size_t nn = 0;
    for (uint16_t g = 0; g + 4 <= a->nbits && nn < BITDEC_POCSAG_TEXT_MAX; g += 4) {
        unsigned v = 0;
        for (unsigned k = 0; k < 4; k++) v |= acc_get(a, (uint16_t)(g + k)) << k;
        m->numeric[nn++] = POCSAG_NUM[v & 0xF];
    }
    m->numeric[nn] = '\0';

    /* alphanumeric: 7-bit groups, each a 7-bit character sent LSB first. Stops at NUL/EOT. */
    size_t na = 0;
    for (uint16_t g = 0; g + 7 <= a->nbits && na < BITDEC_POCSAG_TEXT_MAX; g += 7) {
        unsigned ch = 0;
        for (unsigned k = 0; k < 7; k++) ch |= acc_get(a, (uint16_t)(g + k)) << k;
        if (ch == 0x00 || ch == 0x04) break;        /* NUL padding / End Of Transmission */
        m->alpha[na++] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '.';
    }
    m->alpha[na] = '\0';
}

static void acc_emit(const pocsag_acc_t *a, int16_t rssi_x2, uint32_t t_ms,
                     bitdec_pocsag_msg_t *out, size_t max, size_t *nout)
{
    if (*nout >= max) return;
    bitdec_pocsag_msg_t *m = &out[*nout];
    memset(m, 0, sizeof(*m));
    m->proto = BITDEC_POCSAG;
    m->address = a->address;
    m->function = a->function;
    m->has_message = a->has_message;
    m->alpha_is_hint = (a->function == 3);
    m->msg_codewords = a->msg_codewords;
    m->truncated = a->truncated;
    m->corrected = a->corrected;
    m->errors = a->errors;
    m->inverted = a->inverted;
    m->rssi_x2 = rssi_x2;
    m->t_ms = t_ms;
    acc_decode_text(a, m);
    (*nout)++;
}

/* ---- POCSAG decode ------------------------------------------------------------------------ */

size_t bitdec_pocsag(const uint8_t *data, size_t nbits, int16_t rssi_x2, uint32_t t_ms,
                     const bitdec_opts_t *opts, bitdec_pocsag_msg_t *out, size_t max)
{
    bool try_inv = opts ? opts->try_inverted : true;
    bitcur_t c;
    bitcur_init(&c, data, nbits);

    pocsag_acc_t acc;
    acc_reset(&acc);
    size_t nout = 0;

    size_t pos = 0;
    while (pos + 32 <= nbits && nout < max) {
        uint32_t w = win32(&c, pos);
        bool inverted = false;
        if (w == POCSAG_SC) {
            inverted = false;
        } else if (try_inv && w == ~POCSAG_SC) {
            inverted = true;
        } else {
            /* No batch sync here: a break in the codeword stream ends any page in progress. */
            if (acc.valid) { acc_emit(&acc, rssi_x2, t_ms, out, max, &nout); acc_reset(&acc); }
            pos++;
            continue;
        }

        pos += 32;                                   /* consume the sync codeword */
        for (int idx = 0; idx < 16 && pos + 32 <= nbits; idx++, pos += 32) {
            uint32_t cw = win32(&c, pos);
            if (inverted) cw = ~cw;
            int fix = pocsag_fix(&cw);

            if (fix < 0) {                           /* uncorrectable: end the current page */
                if (acc.valid) {
                    acc.errors++;
                    acc_emit(&acc, rssi_x2, t_ms, out, max, &nout);
                    acc_reset(&acc);
                    if (nout >= max) break;
                }
                continue;
            }
            if (cw == POCSAG_IDLE) {
                if (acc.valid) {
                    acc_emit(&acc, rssi_x2, t_ms, out, max, &nout);
                    acc_reset(&acc);
                    if (nout >= max) break;
                }
                continue;
            }

            if (((cw >> 31) & 1u) == 0u) {           /* address codeword */
                if (acc.valid) {
                    acc_emit(&acc, rssi_x2, t_ms, out, max, &nout);
                    acc_reset(&acc);
                    if (nout >= max) break;
                }
                acc.valid = true;
                acc.address = (((cw >> 13) & 0x3FFFFu) << 3) | (uint32_t)(idx / 2);
                acc.function = (uint8_t)((cw >> 11) & 3u);
                acc.inverted = inverted;
                if (fix) acc.corrected++;
            } else {                                 /* message codeword */
                if (acc.valid) {
                    acc_push(&acc, (cw >> 11) & 0xFFFFFu, 20);
                    acc.has_message = true;
                    acc.msg_codewords++;
                    if (fix) acc.corrected++;
                }
                /* a message codeword with no active address began before our window: ignore */
            }
        }
        /* loop: if the next 32 bits are a sync codeword the same page continues across the batch
         * boundary; otherwise the top of the loop finalises it. */
    }

    if (acc.valid && nout < max) acc_emit(&acc, rssi_x2, t_ms, out, max, &nout);
    return nout;
}

/* ---- one-line format ---------------------------------------------------------------------- */

static size_t put(char *buf, size_t cap, size_t at, const char *s)
{
    while (*s && at + 1 < cap) buf[at++] = *s++;
    if (cap) buf[at < cap ? at : cap - 1] = '\0';
    return at;
}

static size_t put_u32(char *buf, size_t cap, size_t at, uint32_t v)
{
    char tmp[12];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = n - 1; i >= 0 && at + 1 < cap; i--) buf[at++] = tmp[i];
    if (cap) buf[at < cap ? at : cap - 1] = '\0';
    return at;
}

size_t bitdec_pocsag_format(const bitdec_pocsag_msg_t *m, char *buf, size_t cap)
{
    if (!cap) return 0;
    size_t at = 0;
    at = put(buf, cap, at, "POCSAG ");
    at = put_u32(buf, cap, at, m->address);
    at = put(buf, cap, at, " fn ");
    at = put_u32(buf, cap, at, m->function);
    if (!m->has_message) {
        at = put(buf, cap, at, " tone");
    } else if (m->alpha_is_hint) {
        at = put(buf, cap, at, " alpha \"");
        at = put(buf, cap, at, m->alpha);
        at = put(buf, cap, at, "\"");
    } else {
        at = put(buf, cap, at, " num \"");
        at = put(buf, cap, at, m->numeric);
        at = put(buf, cap, at, "\"");
    }
    return at;
}

/* ---- Manchester helper -------------------------------------------------------------------- */

bool bitdec_manchester(const uint8_t *halfbits, size_t n_halfbits, bool differential,
                       uint8_t *out, size_t out_cap, size_t *out_nbits)
{
    bitcur_t c;
    bitcur_init(&c, halfbits, n_halfbits);
    size_t n = 0;
    size_t cap_bits = out_cap * 8;
    memset(out, 0, out_cap);

    unsigned prev = 0;
    bool have_prev = false;

    for (size_t i = 0; i + 2 <= n_halfbits; i += 2) {
        unsigned h0 = bitcur_at(&c, i);
        unsigned h1 = bitcur_at(&c, i + 1);
        unsigned bit;
        if (differential) {
            /* mid-bit transition always; a leading transition (relative to the previous half)
             * means 0, its absence means 1. */
            if (!have_prev) { prev = h1; have_prev = true; /* first pair seeds the sense */ }
            unsigned leading = (h0 != prev);
            bit = leading ? 0u : 1u;
            prev = h1;
        } else {
            if (h0 == h1) break;            /* illegal pair (00 or 11): end of the run */
            bit = (h0 == 0u && h1 == 1u) ? 1u : 0u;   /* 0->1 is 1, 1->0 is 0 (IEEE 802.3) */
        }
        if (n >= cap_bits) break;
        if (bit) out[n >> 3] |= (uint8_t)(1u << (7u - (n & 7u)));
        n++;
    }

    if (out_nbits) *out_nbits = n;
    return n > 0;
}
