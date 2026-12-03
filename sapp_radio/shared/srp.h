/*
 * Sentinel radio protocol (SRP), version 1: the framed binary link between a Tab5 app
 * (sapp_radio) and the C5 radio service (firmware/c5_radio).
 *
 * Frame, little-endian:
 *
 *   off  size  field
 *   0    2     sync        0xA5 0xC3
 *   2    1     ver_flags   protocol version in the high nibble (1), flags in the low nibble
 *   3    1     type        message type (srp_msg.h)
 *   4    1     seq         request number; a reply carries its request's; an event counts up
 *   5    2     len         payload length, 0 to SRP_MAX_PAYLOAD
 *   7    1     hcrc        CRC-8 (polynomial 0x07, init 0) of bytes 2 to 6
 *   8    len   payload
 *   8+len 4    crc         CRC-32 (zlib) of bytes 2 to 8+len-1
 *
 * The header check lets a receiver drop a damaged length at once instead of waiting for a
 * payload that never comes; after any bad header or CRC it moves on one byte and looks for the
 * next sync. Text on the line (the C5's boot messages, another firmware's prompts) is skipped.
 *
 * Flags: SRP_F_REPLY marks the C5's answer to a request; SRP_F_ERROR a reply that carries an
 * error (payload: code, then optional text); SRP_F_EVENT something the C5 sends unasked, such
 * as its hello after a restart or a captured frame. Requests from the Tab5 carry no flag.
 *
 * Plain C with no ESP-IDF dependency: the app library and the C5 firmware both compile this
 * file, and tests/host checks it on the PC.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SRP_SYNC0        0xA5u
#define SRP_SYNC1        0xC3u
#define SRP_VERSION      1u
#define SRP_HDR_LEN      8u
#define SRP_CRC_LEN      4u
#define SRP_OVERHEAD     (SRP_HDR_LEN + SRP_CRC_LEN)
#define SRP_MAX_PAYLOAD  2048u
#define SRP_MAX_FRAME    (SRP_OVERHEAD + SRP_MAX_PAYLOAD)

#define SRP_F_REPLY      0x1u
#define SRP_F_ERROR      0x2u
#define SRP_F_EVENT      0x4u

typedef struct {
    uint8_t flags;
    uint8_t type;
    uint8_t seq;
    uint16_t len;
    const uint8_t *payload;     /* points into the parser's buffer: valid during the callback */
} srp_frame_t;

uint32_t srp_crc32(uint32_t crc, const void *data, size_t len);   /* start with crc = 0 */
uint8_t srp_crc8(const void *data, size_t len);

/* Encode one frame into out. Returns its length, or 0 when the payload is longer than
 * SRP_MAX_PAYLOAD or the frame does not fit in cap. payload may be NULL when len is 0. */
size_t srp_encode(uint8_t *out, size_t cap, uint8_t flags, uint8_t type, uint8_t seq,
                  const void *payload, size_t len);

/* Byte-stream parser. Holds at most one frame; feed it whatever the link delivers. */
typedef struct {
    uint8_t buf[SRP_MAX_FRAME];
    size_t n;
    uint32_t frames;        /* good frames delivered */
    uint32_t bad_header;    /* sync found, header check, version or length wrong */
    uint32_t bad_crc;       /* header good, frame CRC wrong */
    uint32_t skipped;       /* bytes dropped while looking for a frame */
} srp_parser_t;

typedef void (*srp_frame_cb_t)(void *ctx, const srp_frame_t *f);

void srp_parser_init(srp_parser_t *p);
/* Feed len bytes; cb runs once for every good frame, in order, and must not touch the parser.
 * Returns the number of frames. */
size_t srp_parser_feed(srp_parser_t *p, const uint8_t *data, size_t len, srp_frame_cb_t cb, void *ctx);

/* Little-endian field helpers for payload codecs. */
static inline void srp_put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void srp_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static inline uint16_t srp_get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t srp_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#ifdef __cplusplus
}
#endif
