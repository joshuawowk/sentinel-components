/* sapp_ethdec internal helpers shared by the .c files. Not part of the public API. */
#pragma once
#include <stdarg.h>
#include <string.h>

#include "ethdec.h"

static inline uint16_t ethd_rd16(const uint8_t *p)
{
    return (uint16_t)(((unsigned)p[0] << 8) | p[1]);
}

static inline uint32_t ethd_rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Copies a string from a frame: at most n-1 bytes, always NUL-terminated, bytes outside
 * 0x20..0x7e become '.', trailing NUL/CR/LF/space bytes are dropped. n == 0 writes nothing. */
void ethd_copy_str(char *dst, size_t n, const uint8_t *src, size_t len);

/* The ethertype to dispatch on: the frame's own, or the PID of a SNAP header with OUI 0. */
uint16_t ethd_eff_ethertype(const ethd_frame_t *fr);

/* A bounded string builder. Never writes past n bytes and always keeps a NUL. */
typedef struct {
    char *buf;
    size_t n;
    size_t len;
} ethd_sb_t;

void ethd_sb_init(ethd_sb_t *sb, char *buf, size_t n);
void ethd_sb_str(ethd_sb_t *sb, const char *s);
void ethd_sb_printf(ethd_sb_t *sb, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
/* "a, b, c" style: a separator is added when something is already there. */
void ethd_sb_item(ethd_sb_t *sb, const char *s);
