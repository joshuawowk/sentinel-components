/*
 * Web control for apps: what the launcher hands to sapp_remote so that, while an app runs, the
 * Tab5 answers at the same address with the same certificate, password and sessions as the
 * launcher's web control (sentinel-bootloader docs/web-control.md).
 *
 * While web control is on, the launcher writes this record into the shared settings sector
 * (sn_shared.h) at SN_REMOTE_AT, after the settings block, which stays below it. With web control
 * off, or after Wipe secrets, the record is not there. Like the Wi-Fi password in the settings
 * block, every app can read it: the Tab5 has no isolation between the images it runs.
 *
 * Plain C with no ESP-IDF dependency: the launcher compiles this file too, and tests/host
 * checks it on the PC.
 *
 * Record format, version 1 (little-endian):
 *   0   4  magic "SNRC"
 *   4   1  version (1)
 *   5   1  flags: 0 in version 1 (a reader refuses anything else)
 *   6   2  body length in bytes
 *   8   4  CRC-32 (sn_shared_crc32) of the body
 *  12   -  body: fields, each a tag byte, a 2-byte length and that many bytes:
 *          1 certificate (PEM), 2 private key (PEM), 3 password record (sn_webauth.h),
 *          4 session key (SN_SESSION_KEY_LEN bytes), 5 the latest sign-in or sign-out time
 *          (4 bytes), 6 signed-out sessions (n x 12 bytes: 8-byte id, 4-byte expiry).
 *          Unknown tags are skipped; tags 1 to 4 must be there.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SN_REMOTE_AT        0x800u      /* in the shared settings sector */
#define SN_REMOTE_SIZE      0x800u      /* the rest of the sector */
#define SN_REMOTE_HDR       12u
#define SN_REMOTE_CERT_MAX  1024u       /* PEM, with its NUL */
#define SN_REMOTE_PKEY_MAX  512u
#define SN_REMOTE_PW_MAX    128u
#define SN_REMOTE_KEY_LEN   32u         /* = SN_SESSION_KEY_LEN */
#define SN_REMOTE_OUT_MAX   8u

typedef struct {
    char cert[SN_REMOTE_CERT_MAX];
    char pkey[SN_REMOTE_PKEY_MAX];
    char pw[SN_REMOTE_PW_MAX];
    uint8_t key[SN_REMOTE_KEY_LEN];
    uint32_t floor;                     /* 0: none */
    uint32_t n_out;
    struct {
        uint8_t id[8];
        uint32_t until;
    } out[SN_REMOTE_OUT_MAX];
} sn_remote_t;

/* Encode r into out (cap bytes). Returns the record's length, or -1 when a text does not fit
 * its field, n_out is over SN_REMOTE_OUT_MAX, or the record does not fit in cap (or in
 * SN_REMOTE_SIZE). */
int sn_remote_encode(const sn_remote_t *r, uint8_t *out, size_t cap);

/* From the first SN_REMOTE_HDR bytes: the whole record's length, or 0 when they do not start a
 * version-1 record that fits in SN_REMOTE_SIZE. */
size_t sn_remote_len(const uint8_t *hdr, size_t len);

/* Decode a whole record. False (r zeroed) when anything is wrong: header, CRC, a field that
 * runs past the end or does not fit, or a missing certificate, key, password or session key. */
bool sn_remote_decode(const uint8_t *blob, size_t len, sn_remote_t *r);

#ifdef __cplusplus
}
#endif
