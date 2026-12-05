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

#define POCSAG_SC    0x7CD215D8u          /* frame synchronisation codeword */
#define POCSAG_IDLE  0x7A89C197u          /* idle codeword */
#define POCSAG_BCH_G 0x769u               /* BCH(31,21) generator x^10+x^9+x^8+x^6+x^5+x^3+1 */

/* Portable population count (C99: no __builtin_popcount). */
static unsigned popcount32(uint32_t x)
{
    x = x - ((x >> 1) & 0x55555555u);
    x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
    x = (x + (x >> 4)) & 0x0F0F0F0Fu;
    return (unsigned)((x * 0x01010101u) >> 24);
}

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

    if (popcount32(cw) & 1u) {            /* parity must be even */
        if (s) return -1;                 /* a BCH fix plus a parity miss means >= 2 errors */
        cw ^= 1u;                         /* the single error was the parity bit: restore it so the
                                           * codeword compares equal to its true value (e.g. IDLE) */
        corrected = 1;
    }

    *cwp = cw;
    return corrected;
}

/* ---- message assembly --------------------------------------------------------------------- */

/* Character set for a numeric message. 0-9 are certain; 10-15 are the M.584 overflow characters
 * (0xA spare rendered '*', 0xB 'U', 0xC space, 0xD '-', 0xE ']', 0xF '['). See CLEAN-ROOM.md for
 * the sources and the bracket-direction caveat; verify against a real capture. */
static const char POCSAG_NUM[16] = {
    '0','1','2','3','4','5','6','7','8','9','*','U',' ','-',']','['
};

#define ACC_BITS_CAP (BITDEC_POCSAG_TEXT_MAX * 7)   /* enough for the alphanumeric reading */

static unsigned ctx_get(const bitdec_pocsag_ctx_t *ctx, uint16_t i)
{
    return (ctx->bits[i >> 3] >> (7u - (i & 7u))) & 1u;
}

/* Append `count` bits of `value` (its low `count` bits, most significant first). */
static void ctx_push(bitdec_pocsag_ctx_t *ctx, uint32_t value, unsigned count)
{
    for (int i = (int)count - 1; i >= 0; i--) {
        if (ctx->nbits >= ACC_BITS_CAP) { ctx->truncated = true; return; }
        unsigned bit = (value >> i) & 1u;
        if (bit) ctx->bits[ctx->nbits >> 3] |= (uint8_t)(1u << (7u - (ctx->nbits & 7u)));
        ctx->nbits++;
    }
}

/* Clear the page in progress. rssi_x2/t_ms are left as-is: they are re-latched when the next
 * address codeword opens a page, so their value between pages does not matter. */
static void ctx_reset_page(bitdec_pocsag_ctx_t *ctx)
{
    ctx->active = false;
    ctx->address = 0;
    ctx->function = 0;
    ctx->has_message = false;
    ctx->inverted = false;
    memset(ctx->bits, 0, sizeof(ctx->bits));
    ctx->nbits = 0;
    ctx->truncated = false;
    ctx->msg_codewords = 0;
    ctx->corrected = 0;
    ctx->errors = 0;
}

/* Decode the accumulated message bits into the numeric and alphanumeric readings. Groups are read
 * in transmission order; within a group the first bit is the least significant (bits are sent LSB
 * first within each character). The buffer holds BITDEC_POCSAG_MSG_BYTES*8 message bits, which is
 * exactly BITDEC_POCSAG_NUM_MAX numeric digits or BITDEC_POCSAG_TEXT_MAX alpha characters, so
 * neither reading is cut here; truncation (more bits than the buffer) is flagged by ctx_push. */
static void ctx_decode_text(const bitdec_pocsag_ctx_t *ctx, bitdec_pocsag_msg_t *m)
{
    /* numeric: 4-bit groups */
    size_t nn = 0;
    for (uint16_t g = 0; g + 4 <= ctx->nbits && nn < BITDEC_POCSAG_NUM_MAX; g += 4) {
        unsigned v = 0;
        for (unsigned k = 0; k < 4; k++) v |= ctx_get(ctx, (uint16_t)(g + k)) << k;
        m->numeric[nn++] = POCSAG_NUM[v & 0xF];
    }
    m->numeric[nn] = '\0';

    /* alphanumeric: 7-bit groups, each a 7-bit character sent LSB first. Stops at NUL/EOT. */
    size_t na = 0;
    for (uint16_t ga = 0; ga + 7 <= ctx->nbits && na < BITDEC_POCSAG_TEXT_MAX; ga += 7) {
        unsigned ch = 0;
        for (unsigned k = 0; k < 7; k++) ch |= ctx_get(ctx, (uint16_t)(ga + k)) << k;
        if (ch == 0x00 || ch == 0x04) break;          /* NUL padding / End Of Transmission */
        m->alpha[na++] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '.';
    }
    m->alpha[na] = '\0';
}

/* Emit the page in progress (if any) to out, then clear it. Writes only if out has room; always
 * clears, so the context is ready for the next page. `cut` is true when the page is ended by the
 * input running out (flush, chunk end, or a broken batch stream) rather than by an idle or address
 * codeword, i.e. the message may be unfinished. */
static void ctx_emit(bitdec_pocsag_ctx_t *ctx, bitdec_pocsag_msg_t *out, size_t max, size_t *nout,
                     bool cut)
{
    if (ctx->active && *nout < max) {
        bitdec_pocsag_msg_t *m = &out[*nout];
        memset(m, 0, sizeof(*m));
        m->proto = BITDEC_POCSAG;
        m->address = ctx->address;
        m->function = ctx->function;
        m->has_message = ctx->has_message;
        m->alpha_is_hint = (ctx->function == 3);
        m->msg_codewords = ctx->msg_codewords;
        m->truncated = ctx->truncated;
        m->incomplete = cut;
        m->corrected = ctx->corrected;
        m->errors = ctx->errors;
        m->inverted = ctx->inverted;
        m->rssi_x2 = ctx->rssi_x2;
        m->t_ms = ctx->t_ms;
        ctx_decode_text(ctx, m);
        (*nout)++;
    }
    ctx_reset_page(ctx);
}

/* Apply one already-polarity-corrected, BCH-fixed codeword to the context. frame_no (0..7) is the
 * codeword's frame number, used for an address codeword's low RIC bits. rssi_x2/t_ms are the stamp
 * of the packet carrying this codeword; they are latched onto the page when the address codeword
 * OPENS it, so a page carried across packets keeps the stamp of the packet that started it (not the
 * one that closed it). */
static void process_codeword(bitdec_pocsag_ctx_t *ctx, uint32_t cw, int fix, bool inverted,
                             unsigned frame_no, int16_t rssi_x2, uint32_t t_ms,
                             bitdec_pocsag_msg_t *out, size_t max, size_t *nout)
{
    if (fix < 0) {                               /* uncorrectable: end the current page (cut) */
        if (ctx->active) { ctx->errors++; ctx_emit(ctx, out, max, nout, true); }
        return;
    }
    if (cw == POCSAG_IDLE) {
        if (ctx->active) ctx_emit(ctx, out, max, nout, false);
        return;
    }
    if (((cw >> 31) & 1u) == 0u) {               /* address codeword: starts a new page */
        if (ctx->active) ctx_emit(ctx, out, max, nout, false);
        ctx->active = true;
        ctx->address = (((cw >> 13) & 0x3FFFFu) << 3) | (uint32_t)(frame_no & 7u);
        ctx->function = (uint8_t)((cw >> 11) & 3u);
        ctx->inverted = inverted;
        ctx->rssi_x2 = rssi_x2;                  /* latch the opening packet's stamp */
        ctx->t_ms = t_ms;
        if (fix) ctx->corrected++;
    } else {                                     /* message codeword */
        if (ctx->active) {
            ctx_push(ctx, (cw >> 11) & 0xFFFFFu, 20);
            ctx->has_message = true;
            ctx->msg_codewords++;
            if (fix) ctx->corrected++;
        }
        /* a message codeword with no active address began before our window: ignore */
    }
}

/* ---- POCSAG decode ------------------------------------------------------------------------ */

void bitdec_pocsag_init(bitdec_pocsag_ctx_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
}

size_t bitdec_pocsag_feed(bitdec_pocsag_ctx_t *ctx, const uint8_t *data, size_t nbits,
                          bitdec_in_mode_t mode, int16_t rssi_x2, uint32_t t_ms,
                          const bitdec_opts_t *opts, bitdec_pocsag_msg_t *out, size_t max)
{
    bitcur_t c;
    bitcur_init(&c, data, nbits);
    size_t nout = 0;
    /* rssi_x2/t_ms are latched onto a page when its address codeword opens it (see
     * process_codeword), not stored here - a page carried across packets must keep the stamp of the
     * packet that opened it, not the one that closes it. */

    if (mode == BITDEC_PRESYNC) {
        /* The chunk begins at the first codeword of a batch; no leading sync. If the chunk holds
         * more than one batch, the sync word before each later batch occupies the slot after every
         * 16 codewords and is skipped BY POSITION - never decoded, so a bit error in it can't be
         * "corrected" into a phantom address codeword. opts->inverted de-inverts the codewords when
         * the radio matched the inverted sync half (the complement of a codeword is also a valid
         * codeword, so without this an inverted capture would decode to a clean but wrong page). The
         * page carries in ctx across calls; the caller flushes at stream end (and between captures
         * that are not known to be consecutive). */
        bool inv = opts && opts->inverted;
        size_t pos = 0;
        unsigned idx = 0;                            /* codeword index within the current batch */
        while (pos + 32 <= nbits && nout < max) {
            if (idx == 16) { idx = 0; pos += 32; continue; }   /* inter-batch sync slot: skip */
            uint32_t cw = win32(&c, pos);
            if (inv) cw = ~cw;
            int fix = pocsag_fix(&cw);
            process_codeword(ctx, cw, fix, inv, idx / 2u, rssi_x2, t_ms, out, max, &nout);
            idx++;
            pos += 32;
        }
        if (nout >= max && pos + 32 <= nbits) ctx_reset_page(ctx);   /* out filled mid-chunk: drop
                                                                      * the open page so the next
                                                                      * packet is not spliced on */
        return nout;
    }

    /* BITDEC_SCAN: search for the frame-synchronisation codeword (both polarities). The chunk is
     * self-contained: a message is followed across batch boundaries within it, and the open page is
     * emitted when the chunk ends. State is not carried to the next SCAN call. */
    bool try_inv = opts ? opts->try_inverted : true;
    size_t pos = 0;
    while (pos + 32 <= nbits && nout < max) {
        uint32_t w = win32(&c, pos);
        bool inverted = false;
        if (w == POCSAG_SC) {
            inverted = false;
        } else if (try_inv && w == ~POCSAG_SC) {
            inverted = true;
        } else {
            /* not a sync here: a break after a batch ends the page in progress, unfinished */
            if (ctx->active) ctx_emit(ctx, out, max, &nout, true);
            pos++;
            continue;
        }

        pos += 32;                                   /* consume the sync codeword */
        for (unsigned idx = 0; idx < 16 && pos + 32 <= nbits && nout < max; idx++, pos += 32) {
            uint32_t cw = win32(&c, pos);
            if (inverted) cw = ~cw;
            int fix = pocsag_fix(&cw);
            process_codeword(ctx, cw, fix, inverted, idx / 2u, rssi_x2, t_ms, out, max, &nout);
        }
        /* if the next 32 bits are a sync codeword the page continues across the batch boundary;
         * otherwise the branch above ends it. */
    }
    ctx_emit(ctx, out, max, &nout, true);   /* chunk end: emit an open page (unfinished), and reset
                                             * so nothing carries to the next SCAN call */
    return nout;
}

size_t bitdec_pocsag_flush(bitdec_pocsag_ctx_t *ctx, bitdec_pocsag_msg_t *out, size_t max)
{
    size_t nout = 0;
    ctx_emit(ctx, out, max, &nout, true);   /* a page still open at stream end is unfinished */
    return nout;
}

size_t bitdec_pocsag(const uint8_t *data, size_t nbits, int16_t rssi_x2, uint32_t t_ms,
                     const bitdec_opts_t *opts, bitdec_pocsag_msg_t *out, size_t max)
{
    bitdec_pocsag_ctx_t ctx;
    bitdec_pocsag_init(&ctx);
    size_t n = bitdec_pocsag_feed(&ctx, data, nbits, BITDEC_SCAN, rssi_x2, t_ms, opts, out, max);
    if (n < max) n += bitdec_pocsag_flush(&ctx, out + n, max - n);
    return n;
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
    /* Quality markers: without these a noise-induced phantom page reads like a real one in a log.
     * Callers should treat a page with any of these set as suspect (see README). */
    if (m->corrected) {
        at = put(buf, cap, at, " [corrected ");
        at = put_u32(buf, cap, at, m->corrected);
        at = put(buf, cap, at, "]");
    }
    if (m->errors) {
        at = put(buf, cap, at, " [errors ");
        at = put_u32(buf, cap, at, m->errors);
        at = put(buf, cap, at, "]");
    }
    if (m->incomplete) at = put(buf, cap, at, " [incomplete]");
    if (m->truncated)  at = put(buf, cap, at, " [truncated]");
    return at;
}

/* ---- Manchester helper -------------------------------------------------------------------- */

bool bitdec_manchester(const uint8_t *halfbits, size_t n_halfbits,
                       uint8_t *out, size_t out_cap, size_t *out_nbits)
{
    bitcur_t c;
    bitcur_init(&c, halfbits, n_halfbits);
    size_t n = 0;
    size_t cap_bits = out_cap * 8;
    memset(out, 0, out_cap);

    for (size_t i = 0; i + 2 <= n_halfbits; i += 2) {
        unsigned h0 = bitcur_at(&c, i);
        unsigned h1 = bitcur_at(&c, i + 1);
        if (h0 == h1) break;                          /* illegal pair (00 or 11): end of the run */
        unsigned bit = (h0 == 0u && h1 == 1u) ? 1u : 0u;   /* 0->1 is 1, 1->0 is 0 (IEEE 802.3) */
        if (n >= cap_bits) break;
        if (bit) out[n >> 3] |= (uint8_t)(1u << (7u - (n & 7u)));
        n++;
    }

    if (out_nbits) *out_nbits = n;
    return n > 0;
}
