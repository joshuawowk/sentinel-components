/*
 * Decoders for FSK/NRZ bitstream radio protocols, as the CC1101 packet job delivers them
 * (sapp_radio: srp_cc_packet_t.data + .len, byte-aligned after a hardware sync word, or a
 * fixed-length carrier-sense capture with no sync word). The input is a bitstream - bytes plus a
 * bit count - not the pulse/gap timings that sapp_rfdec decodes. Plain C99, no ESP-IDF, no heap:
 * the decoder uses the stack and the caller's buffers only.
 *
 * First protocol: POCSAG (radio paging, ITU-R M.584). More FSK/Manchester protocols (TPMS) are
 * meant to share the bit-cursor, Manchester and CRC helpers here. The source of every protocol
 * detail, and what was assumed, is in CLEAN-ROOM.md.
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

/* The character set of a POCSAG message is not signalled on the air. Both the numeric and the
 * alphanumeric reading of the same bits are produced; the function bits are a common (not
 * mandated) hint: function 3 is usually alphanumeric, the rest numeric. */
#define BITDEC_POCSAG_TEXT_MAX 80

typedef struct {
    uint8_t  proto;              /* BITDEC_POCSAG */
    uint32_t address;            /* 21-bit RIC (receiver capcode) */
    uint8_t  function;           /* 0..3 (source address bits) */
    bool     has_message;        /* false for an address-only (tone-only) page */
    bool     alpha_is_hint;      /* function==3: alphanumeric is the likely reading */
    char     numeric[BITDEC_POCSAG_TEXT_MAX + 1];  /* the numeric reading of the message bits */
    char     alpha[BITDEC_POCSAG_TEXT_MAX + 1];     /* the 7-bit alphanumeric reading */
    uint16_t msg_codewords;      /* message codewords used for this page */
    bool     truncated;          /* message longer than BITDEC_POCSAG_TEXT_MAX */
    uint8_t  corrected;          /* codewords fixed by single-bit correction */
    uint8_t  errors;             /* uncorrectable codewords skipped for this page */
    bool     inverted;           /* the batch was received with inverted FSK polarity */
    int16_t  rssi_x2;            /* echoed from the caller */
    uint32_t t_ms;               /* echoed from the caller */
} bitdec_pocsag_msg_t;

typedef struct {
    bool try_inverted;   /* also search for the sync word with FSK polarity inverted (default on) */
    bool keep_idle_only; /* keep address-only pages even with no message/function content */
} bitdec_opts_t;

/*
 * Decode every POCSAG page found in a bitstream. The stream may start mid-air (carrier sense, no
 * sync word): the frame-synchronisation codeword (0x7CD215D8, and its bit-inverse when
 * try_inverted) is searched bit by bit, and each batch's codewords are read after it. A message
 * that spans batches is followed across the intervening sync codewords. Returns the number of
 * pages written to out (at most max). opts may be NULL for the defaults (try_inverted on).
 */
size_t bitdec_pocsag(const uint8_t *data, size_t nbits, int16_t rssi_x2, uint32_t t_ms,
                     const bitdec_opts_t *opts, bitdec_pocsag_msg_t *out, size_t max);

/* A one-line text form for logs and the UI:
 *   "POCSAG 1234567 fn 3 alpha \"CALL 112\""  /  "POCSAG 1234567 fn 0 num \"12345\""  /
 *   "POCSAG 1234567 fn 1 tone"
 * Returns the length written (not counting the terminating zero); the text is cut to fit cap. */
size_t bitdec_pocsag_format(const bitdec_pocsag_msg_t *m, char *buf, size_t cap);

/* ---- shared helpers for Manchester-coded protocols (TPMS etc.) ----------------------------- */

/*
 * Decode a Manchester (bi-phase-L) or differential-Manchester bitstream. The input is the raw
 * half-bit stream (two input bits per decoded bit). For Manchester (differential false), IEEE
 * 802.3 convention: 0 is a high-to-low transition (input pair 1,0), 1 is low-to-high (0,1); the
 * two illegal pairs (0,0 and 1,1) end the run. For differential Manchester (differential true),
 * a decoded 0 keeps the mid-bit transition sense and a 1 flips it; the first half-bit sets the
 * initial sense. Writes decoded bits MSB-first into out (out_cap bytes), stores the count in
 * *out_nbits, and returns true if at least one bit decoded before an illegal pair or the end.
 */
bool bitdec_manchester(const uint8_t *halfbits, size_t n_halfbits, bool differential,
                       uint8_t *out, size_t out_cap, size_t *out_nbits);
