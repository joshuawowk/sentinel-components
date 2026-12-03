/*
 * Turns what the target prints after it restarts into text for a text box: drops carriage returns,
 * colour and cursor escape sequences and control bytes, keeps newlines and tabs, shows bytes the
 * font cannot draw as "?". No ESP-IDF dependency.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t state;      /* 0 text, 1 after ESC, 2 inside "ESC [" */
} monfilter_t;

void monfilter_init(monfilter_t *f);
/* Returns the characters written to out (at most cap; input beyond that is dropped). */
size_t monfilter_feed(monfilter_t *f, const uint8_t *in, size_t n, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
