/*
 * HMAC_DRBG with SHA-256 (NIST SP 800-90A, 10.1.2) in pure C: random bytes for keys out of one seed of true random numbers. The caller
 * brings the seed and the lock; tests/host checks it against NIST's own example.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t k[32], v[32];
} sn_drbg_t;

#define SN_DRBG_ADD_MAX 64u     /* bytes of `add` */

/* `seed`: at least 32 bytes' worth of true random numbers (SP 800-90A's entropy input and nonce), at most SN_DRBG_ADD_MAX. */
void sn_drbg_init(sn_drbg_t *d, const void *seed, size_t len);
/* `add` (may be NULL) is mixed in first and needs no quality of its own: it can only help. */
void sn_drbg_fill(sn_drbg_t *d, void *out, size_t len, const void *add, size_t add_len);

#ifdef __cplusplus
}
#endif
