/* MD5 (RFC 1321), for checking that what the target holds is what was sent. No dependencies. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t s[4];
    uint64_t bytes;
    uint8_t buf[64];
} md5_t;

void md5_init(md5_t *m);
void md5_update(md5_t *m, const void *data, size_t len);
void md5_final(md5_t *m, uint8_t out[16]);
/* 32 lower-case hex digits and a NUL: the form the target's MD5 command and the loader library use. */
void md5_hex(const uint8_t digest[16], char out[33]);

#ifdef __cplusplus
}
#endif
