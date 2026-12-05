/*
 * Decoders for FSK/NRZ bitstream radio protocols, as the CC1101 packet job delivers them
 * (sapp_radio: srp_cc_packet_t.data + .len, byte-aligned after a hardware sync word, or a
 * fixed-length carrier-sense capture with no sync word). The input is a bitstream - bytes plus a
 * bit count - not the pulse/gap timings that sapp_rfdec decodes. Plain C99, no ESP-IDF, no heap:
 * the decoder uses the stack and the caller's buffers (including a caller-owned context) only.
 *
 * First protocol: POCSAG (radio paging, ITU-R M.584). More FSK/Manchester protocols (TPMS) are
 * meant to share the bit-cursor and Manchester helpers here. The source of every protocol detail,
 * and what was assumed, is in CLEAN-ROOM.md.
 *
 * Bit order: bits are read most-significant-bit first within each byte, i.e. data[0] bit 7 is bit
 * 0 of the stream. That matches the order the CC1101 shifts bits onto and off the air.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BITDEC_POCSAG = 1
} bitdec_proto_t;

const char *bitdec_proto_name(uint8_t proto);

/* ---- a read-only cursor over a bitstream (MSB first within each byte) -------------------- */
typedef struct {
    const uint8_t *data;
    size_t nbits;   /* total bits available */
    size_t pos;     /* next bit to read */
} bitcur_t;

void bitcur_init(bitcur_t *c, const uint8_t *data, size_t nbits);
/* Bits remaining to read. */
size_t bitcur_remaining(const bitcur_t *c);
/* Read 1..32 bits MSB-first into the low bits of the result; advances pos. Reading past the end
 * returns 0-filled low bits for the missing tail and leaves pos at nbits. */
uint32_t bitcur_read(bitcur_t *c, unsigned count);
/* The bit at an absolute position (0 past the end). Does not move the cursor. */
unsigned bitcur_at(const bitcur_t *c, size_t index);

/* ---- POCSAG (ITU-R M.584) ----------------------------------------------------------------- */

/* POCSAG's two standard message formats are indicated by the address codeword's function bits:
 * M.584-2 assigns 00 (function 0) to the numeric format and 11 (function 3) to the alphanumeric
 * format; functions 1 and 2 carry no standard format. The format is not otherwise marked in the
 * message bits, and operators may deviate, so both the numeric and the alphanumeric reading of the
 * same bits are always produced; `alpha_is_hint` flags function 3. */
#define BITDEC_POCSAG_TEXT_MAX 80                        /* alphanumeric chars kept per page */
#define BITDEC_POCSAG_MSG_BYTES ((BITDEC_POCSAG_TEXT_MAX * 7 + 7) / 8)   /* 560-bit message buffer */
#define BITDEC_POCSAG_NUM_MAX (BITDEC_POCSAG_MSG_BYTES * 8 / 4)          /* numeric digits that fit */

typedef struct {
    uint8_t  proto;              /* BITDEC_POCSAG */
    uint32_t address;            /* 21-bit RIC (receiver capcode) */
    uint8_t  function;           /* 0..3 (source address bits) */
    bool     has_message;        /* false for an address-only (tone-only) page */
    bool     alpha_is_hint;      /* function==3: alphanumeric is the likely reading */
    char     numeric[BITDEC_POCSAG_NUM_MAX + 1];    /* the numeric reading of the message bits */
    char     alpha[BITDEC_POCSAG_TEXT_MAX + 1];     /* the 7-bit alphanumeric reading */
    uint16_t msg_codewords;      /* message codewords used for this page */
    bool     truncated;          /* message bits exceeded the buffer (both readings then cut) */
    bool     incomplete;         /* page did NOT end on a clean idle/address codeword - the input ran
                                  * out (flush / chunk end / broken batch) or an uncorrectable
                                  * codeword cut it: the message may be unfinished or untrustworthy */
    uint8_t  corrected;          /* codewords fixed by single-bit correction */
    uint8_t  errors;             /* uncorrectable codewords (each ends the page) */
    bool     inverted;           /* the batch was received with inverted FSK polarity */
    int16_t  rssi_x2;            /* echoed from the caller */
    uint32_t t_ms;               /* echoed from the caller */
} bitdec_pocsag_msg_t;

/*
 * Caller-owned decode context (no heap). It holds the page in progress between calls, so a message
 * that spans batches - or spans two radio packets, which is how the hardware-sync packet job
 * delivers one batch per packet - is not lost. Initialise with bitdec_pocsag_init() before the
 * first feed, and treat the fields as opaque.
 */
typedef struct {
    bool     active;
    uint32_t address;
    uint8_t  function;
    bool     has_message;
    bool     inverted;
    uint8_t  bits[BITDEC_POCSAG_MSG_BYTES];
    uint16_t nbits;
    bool     truncated;
    uint16_t msg_codewords;
    uint8_t  corrected;
    uint8_t  errors;
    int16_t  rssi_x2;
    uint32_t t_ms;
} bitdec_pocsag_ctx_t;

typedef enum {
    BITDEC_SCAN = 0,   /* search the bitstream for the sync codeword(s) (carrier-sense capture) */
    BITDEC_PRESYNC     /* the input begins at the first codeword, right after a consumed sync word
                        * (hardware-sync capture: the chip matched and dropped the sync) */
} bitdec_in_mode_t;

typedef struct {
    bool try_inverted;   /* in SCAN mode, also search for the inverted-polarity sync (default on) */
    bool inverted;       /* in PRESYNC mode, the captured codewords are inverted (the radio matched
                          * the inverted sync half); the decoder de-inverts them. Unused in SCAN. */
} bitdec_opts_t;

void bitdec_pocsag_init(bitdec_pocsag_ctx_t *ctx);

/*
 * Feed one chunk of bitstream. A page is ended by an address or idle codeword, an uncorrectable
 * codeword, or (in BITDEC_SCAN) a break in the batch stream. The two modes differ in how a chunk
 * boundary is treated:
 *
 * - BITDEC_SCAN (carrier-sense capture): the chunk is searched for the frame-synchronisation
 *   codeword (0x7CD215D8, and its bit-inverse when try_inverted) and each batch's codewords are
 *   read after it. The chunk is treated as self-contained: a message is followed across batch
 *   boundaries within the chunk, and any page still open is emitted when the chunk ends. A message
 *   split across two separate chunks is NOT reassembled (a carrier-sense capture is not guaranteed
 *   to end on a batch boundary). Feed a whole capture per call, or use the one-shot bitdec_pocsag().
 *
 * - BITDEC_PRESYNC (hardware-sync capture): the chunk begins at the first codeword of a batch (the
 *   radio consumed the sync word); 16 codewords per batch, and an embedded sync word between
 *   batches is skipped. A page in progress CARRIES in ctx across calls, so a message spanning the
 *   one-batch-per-packet captures is not lost - call bitdec_pocsag_flush() at end of stream to emit
 *   a page still open.
 *
 * Returns the number of pages written to out (at most max; the rest of the chunk is dropped once
 * out is full - and in BITDEC_PRESYNC a page still in progress when out fills is dropped too, not
 * carried to the next call). opts may be NULL (try_inverted on, inverted off). In BITDEC_PRESYNC
 * only opts->inverted is read (try_inverted does not apply - there is no sync word to search for).
 */
size_t bitdec_pocsag_feed(bitdec_pocsag_ctx_t *ctx, const uint8_t *data, size_t nbits,
                          bitdec_in_mode_t mode, int16_t rssi_x2, uint32_t t_ms,
                          const bitdec_opts_t *opts, bitdec_pocsag_msg_t *out, size_t max);

/* Emit a page still open in ctx (end of stream). Returns 0 or 1. */
size_t bitdec_pocsag_flush(bitdec_pocsag_ctx_t *ctx, bitdec_pocsag_msg_t *out, size_t max);

/*
 * Decode every POCSAG page in one self-contained bitstream: a convenience wrapper that inits a
 * context, feeds the whole buffer in BITDEC_SCAN, and flushes. Returns the pages written to out
 * (at most max). opts may be NULL for the defaults.
 */
size_t bitdec_pocsag(const uint8_t *data, size_t nbits, int16_t rssi_x2, uint32_t t_ms,
                     const bitdec_opts_t *opts, bitdec_pocsag_msg_t *out, size_t max);

/* A one-line text form for logs and the UI:
 *   "POCSAG 1234567 fn 3 alpha \"CALL 112\""  /  "POCSAG 1234567 fn 0 num \"12345\""  /
 *   "POCSAG 1234567 fn 1 tone"
 * Any quality fields that are set are appended as markers, so a noise-induced phantom page does not
 * read like a real one in a log:
 *   "POCSAG 1234567 fn 0 num \"12\" [corrected 2] [errors 1] [incomplete] [truncated]"
 * Returns the length written (not counting the terminating zero); the text is cut to fit cap. */
size_t bitdec_pocsag_format(const bitdec_pocsag_msg_t *m, char *buf, size_t cap);

/* ---- shared helper for Manchester-coded protocols (TPMS etc.) ------------------------------ */

/*
 * Decode a Manchester (bi-phase-L) bitstream. The input is the raw half-bit stream (two input
 * bits per decoded bit), IEEE 802.3 convention: a 1 is a low-to-high transition (input pair 0,1),
 * a 0 is high-to-low (pair 1,0); the two illegal pairs (0,0 and 1,1) end the run. Writes decoded
 * bits MSB-first into out (out_cap bytes), stores the count in *out_nbits, and returns true if at
 * least one bit decoded before an illegal pair or the end.
 *
 * (Differential Manchester is intentionally not provided yet; it will be added, with tests, when
 * the TPMS decoders that need it are written - see CLEAN-ROOM.md.)
 */
bool bitdec_manchester(const uint8_t *halfbits, size_t n_halfbits,
                       uint8_t *out, size_t out_cap, size_t *out_nbits);
