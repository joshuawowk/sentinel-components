/*
 * Shared device settings: settings the launcher (sentinel-bootloader) hands to every app, so
 * that Wi-Fi, the time zone and the screen brightness are entered once.
 *
 * Before it starts an app the launcher writes a block of key/value pairs to a fixed 4 KiB
 * sector of flash and lists that sector in the app's partition table as the data partition
 * SN_SHARED_LABEL. sapp_core reads it once at start (settings.c): a key the app has not stored
 * itself reads as the launcher's value, so an app's own setting always wins, and deleting the
 * app's own value (`cfg -d KEY`) goes back to the launcher's.
 *
 * Plain C with no ESP-IDF dependency: the launcher compiles this file too, and tests/host
 * checks it on the PC.
 *
 * Block format, version 1 (little-endian):
 *   0   4  magic "SNSH"
 *   4   1  version (1)
 *   5   1  flags: 0 in version 1 (a reader refuses anything else)
 *   6   2  body length in bytes
 *   8   4  CRC-32 (IEEE 802.3, as zlib's crc32) of the body
 *  12   -  body: pairs of NUL-terminated strings, key then value, nothing between them
 * Keys are 1-15 characters of a-z, 0-9 and _ (the sapp_core settings rule); values are at most
 * SN_SHARED_VAL_MAX bytes. A block that fails any check is ignored as a whole.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SN_SHARED_LABEL    "sn_shared"
#define SN_SHARED_OFFSET   0x9000u      /* in the launcher's reserved range below the pool */
#define SN_SHARED_SIZE     0x1000u
#define SN_SHARED_SUBTYPE  0x53u        /* data partition subtype ('S'); look it up by label */
#define SN_SHARED_HDR      12u
#define SN_SHARED_KEY_MAX  15u
#define SN_SHARED_VAL_MAX  127u

typedef struct {
    const char *key;
    const char *val;
} sn_shared_kv_t;

/* Encode n pairs into out (cap bytes). Returns the block length, or -1 when a key or value
 * breaks the rules or the block does not fit in cap (or in SN_SHARED_SIZE). */
int sn_shared_encode(const sn_shared_kv_t *kv, int n, uint8_t *out, size_t cap);

/* The same, but a pair that breaks the rules or does not fit any more is left out alone, and counted in
 * *left_out (may be NULL). Put what must never be missing (the radio limits) first. */
int sn_shared_encode_fit(const sn_shared_kv_t *kv, int n, uint8_t *out, size_t cap, int *left_out);

/* A block pair by pair: *at starts at SN_SHARED_HDR, and putting it back takes pairs out again. False: the pair breaks the
 * rules or does not fit, and nothing changed. sn_shared_finish() writes the header and returns the block's length. */
bool sn_shared_put(uint8_t *out, size_t cap, size_t *at, const char *key, const char *val);
int sn_shared_finish(uint8_t *out, size_t at);

/* From the first SN_SHARED_HDR bytes: the whole block's length, or 0 when the header is not a
 * version-1 block (flags 0) that fits in SN_SHARED_SIZE. For reading the header before the body. */
size_t sn_shared_block_len(const uint8_t *hdr, size_t len);

/* True when blob[0..len) holds a complete, valid block (header, CRC, every pair). */
bool sn_shared_valid(const uint8_t *blob, size_t len);

/* Copy key's value into out (always NUL-terminated when out_len > 0). False when the block is
 * not valid, the key is absent, or the value does not fit (out is then ""). */
bool sn_shared_get(const uint8_t *blob, size_t len, const char *key, char *out, size_t out_len);

/* Walk the pairs of a valid block: start with *pos = 0; each call sets key and val (pointers
 * into blob) and returns true, or returns false at the end or on an invalid block. */
bool sn_shared_next(const uint8_t *blob, size_t len, size_t *pos, const char **key, const char **val);

/* CRC-32 (IEEE 802.3), exposed for tests. */
uint32_t sn_shared_crc32(const uint8_t *p, size_t n);

#ifdef __cplusplus
}
#endif
