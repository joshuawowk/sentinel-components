/* Host test stub (see README.md): a fixed-seed generator, so runs repeat. */
#pragma once
#include <stdint.h>
static inline uint32_t esp_random(void)
{
    static uint32_t x = 12345;
    x = x * 1664525u + 1013904223u;
    return x >> 8;
}
