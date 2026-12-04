/*
 * Decoders for 433 MHz and 315 MHz on-off-keyed sensors and remotes. The input is one burst of
 * pulse and gap durations in microseconds, as the CC1101 module captures them: carrier-on and
 * carrier-off times alternating, starting with a pulse. Plain C99 with no heap: the decoder uses
 * the stack and the caller's buffers only.
 *
 * Remotes: EV1527, PT2262 and HT12E (fixed codes). Sensors: Oregon Scientific v2.1 and v3 (the
 * THGR122N / THGN123N / THGR810 family and the THN132N decode fully, other IDs as model and raw
 * nibbles). Anything else can be described by rfdec_analyze() and, if opts.generic is set, comes
 * back as a RFDEC_GENERIC message. The sources of every protocol detail are in CLEAN-ROOM.md.
 *
 * Capture note: the sync gap of EV1527 and PT2262 is 31 base clocks, which is longer than the
 * default 10 ms end-of-burst gap once the base clock is above about 320 us. Ask the C5 for a
 * longer end gap (srp_cc_pulses_req_t.end_gap_us, 40000 is enough) when listening for remotes,
 * or every burst holds a single frame and the repeat count never reaches min_repeats.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    RFDEC_EV1527 = 1,
    RFDEC_PT2262,
    RFDEC_HT12E,
    RFDEC_OREGON_V2,
    RFDEC_OREGON_V3,
    RFDEC_GENERIC
} rfdec_proto_t;

#define RFDEC_F_TEMP   0x01   /* temp_c_x10 valid */
#define RFDEC_F_HUM    0x02   /* hum_pct valid */
#define RFDEC_F_BATT   0x04   /* batt_low valid */
#define RFDEC_F_BUTTON 0x08   /* button valid */
#define RFDEC_F_CHAN   0x10   /* channel valid */

/*
 * What goes where, per protocol:
 *  EV1527   id: the 20 code bits. button: the 4 data bits. bits: all 24, first sent first.
 *  HT12E    id: the 8 address bits. button: the 4 data bits. bits: all 12.
 *  PT2262   bits: 12 tri-state symbols, 2 bits each (0 is 00, 1 is 01, open "F" is 10), first
 *           symbol first. id: the first 8 symbols in that packing (16 bits). button: the last 4
 *           symbols as plain bits, valid only when none of them is F.
 *  Oregon   id: the rolling code byte. model: the sensor ID (0x1D20). bits: the nibbles in the
 *           order sent, two per byte with the earlier nibble in the high half, checksum included;
 *           nbits is 4 times the nibble count. short_us is the half-bit time.
 *  Generic  bits: the first 128 bits of the analyzed burst.
 */
typedef struct {
    uint8_t proto;            /* rfdec_proto_t */
    uint8_t flags;            /* RFDEC_F_* */
    uint32_t id;              /* device / address / rolling-free code part */
    uint8_t channel;
    uint8_t button;           /* data bits of a remote */
    bool batt_low;
    int16_t temp_c_x10;
    uint8_t hum_pct;
    uint8_t nbits;            /* raw bits as decoded, MSB first */
    uint8_t bits[16];
    uint16_t short_us, long_us;   /* measured timing */
    uint8_t repeats;          /* identical frames seen in this burst */
    uint16_t model;           /* Oregon sensor ID (e.g. 0x1D20), else 0 */
} rfdec_msg_t;

const char *rfdec_proto_name(uint8_t proto);

/*
 * min_repeats: identical frames needed in one burst. 0 picks the default: 2 for the fixed-code
 *   remotes, 1 for the checksummed Oregon sensors. A non-zero value applies to every protocol.
 * tolerance_pct: how far a duration may be from its ideal, in percent of the ideal. 0 means 30.
 *   It applies to the fixed-code remotes; Oregon decoding measures its own half-bit time.
 * generic: also return an RFDEC_GENERIC message for a burst nothing else decoded.
 */
typedef struct { uint8_t min_repeats; uint8_t tolerance_pct; bool generic; } rfdec_opts_t;

/*
 * Decode one burst. Returns the number of messages written to out (at most max). Identical
 * repeats in one burst count once, with .repeats set. opts may be NULL for the defaults. Glitches
 * shorter than 50 us are merged into their neighbors first. At most 1024 durations are read.
 */
size_t rfdec_decode(const uint16_t *us, size_t n, const rfdec_opts_t *opts, rfdec_msg_t *out, size_t max);

/* Describe an unknown burst: modulation guess and bit string, for a "raw" view. */
typedef enum { RFDEC_SHAPE_UNKNOWN, RFDEC_SHAPE_PWM, RFDEC_SHAPE_PPM, RFDEC_SHAPE_MANCHESTER } rfdec_shape_t;
typedef struct {
    uint8_t shape;              /* rfdec_shape_t */
    uint16_t short_us, long_us; /* the two duration clusters (Manchester: half bit and bit) */
    uint16_t sync_us;           /* the longest outlier (sync or preamble gap), 0 if none */
    uint16_t nbits;             /* at most 512 */
    uint8_t bits[64];           /* MSB first */
} rfdec_analysis_t;

/* PWM: the pulse width carries the bit. PPM: the gap does. Returns false when no shape fits. */
bool rfdec_analyze(const uint16_t *us, size_t n, rfdec_analysis_t *out);

/* A one-line text form for logs and the UI ("EV1527 id 0x5A3C1 button 0x4 x3"). Returns the
   length written, not counting the terminating zero; the text is cut to fit cap. */
size_t rfdec_format(const rfdec_msg_t *m, char *buf, size_t cap);
