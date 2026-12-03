/*
 * A small zlib encoder for compressed flash writes. The ROM loaders and the flasher stub take a
 * zlib stream and inflate it on the target, so what is sent is smaller (firmware images shrink
 * to about 60 per cent, the blank parts of a merged image to almost nothing).
 *
 * LZ77 with hash chains and the fixed Huffman code (no dynamic trees: a few per cent bigger than
 * zlib's output, and tiny and easy to check). The input comes in pieces; each piece is its own
 * block and its matches stay inside it, so no window has to be kept between calls. No ESP-IDF
 * dependency; tests/host/test_dfl.c decodes the output with a separate decoder.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DFL_HASH_BITS 15
/* Working memory the caller supplies (put it in PSRAM): the hash heads and the chain links. */
#define DFL_WORK_BYTES ((size_t)(((size_t)1 << DFL_HASH_BITS) + 32768) * sizeof(int32_t))
#define DFL_MAX_PIECE (1u << 20)        /* largest piece for one dfl_feed() */

typedef struct {
    uint8_t *out;
    size_t cap, n;
    uint64_t acc;                       /* bit accumulator, least significant bit first */
    int nacc;
    uint32_t a, b;                      /* Adler-32 of the input */
    int32_t *head, *prev;
    bool full;                          /* the output did not fit */
    bool done;
} dfl_t;

/* Start a stream that writes into out[0..cap). work must be DFL_WORK_BYTES, int32 aligned. */
void dfl_begin(dfl_t *d, uint8_t *out, size_t cap, void *work);
/* Compress the next piece (n <= DFL_MAX_PIECE). `last` ends the stream (an empty last piece is fine).
 * Returns false once the output is full: the data is then not worth sending compressed. */
bool dfl_feed(dfl_t *d, const uint8_t *in, size_t n, bool last);
size_t dfl_size(const dfl_t *d);

#ifdef __cplusplus
}
#endif
