/* Builds .gbl images in memory for the unit tests (make_gbl.py does the same for the end-to-end test). */
#pragma once
#include <string.h>
#include "gecko_gbl.h"

typedef struct { uint8_t b[60000]; uint32_t n; } img_t;

static inline void put32(img_t *i, uint32_t v)
{
    for (int k = 0; k < 4; k++) {
        i->b[i->n++] = (uint8_t)(v >> (8 * k));
    }
}

static inline void tag(img_t *i, uint32_t id, const void *d, uint32_t n)
{
    put32(i, id);
    put32(i, n);
    if (n) {
        memcpy(i->b + i->n, d, n);
        i->n += n;
    }
}

static inline void img_start(img_t *i, uint32_t type)
{
    uint32_t h[2] = {0x03000000, type};
    i->n = 0;
    tag(i, 0x03A617EB, h, 8);
}

static inline void img_prog(img_t *i, uint32_t addr, uint32_t len)
{
    put32(i, 0xFD0303FD);
    put32(i, len + 4);
    put32(i, addr);
    for (uint32_t k = 0; k < len; k++) {
        i->b[i->n++] = (uint8_t)(k * 31 + 7);
    }
}

static inline void img_end(img_t *i)
{
    put32(i, 0xFC0404FC);
    put32(i, 4);
    put32(i, gecko_crc32(0, i->b, i->n));
}
