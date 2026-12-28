/*
 * What sapp_gecko needs from the caller: the serial port, the clock and the image file, all as
 * callbacks. On the Tab5 the port is sapp_usbserial's; in the host tests it is a fake or a pty.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* Up to `max` received bytes. Returns as soon as there is at least one; 0 after `timeout_ms`
     * with nothing (at once for 0); < 0 when the port is gone. */
    int (*read)(void *ctx, uint8_t *buf, size_t max, uint32_t timeout_ms);
    int (*write)(void *ctx, const uint8_t *data, size_t len);   /* 0: all sent; else the port is gone */
    uint32_t (*now_ms)(void *ctx);                              /* may wrap */
    void (*sleep_ms)(void *ctx, uint32_t ms);
    int (*set_baud)(void *ctx, uint32_t baud);                  /* optional (NULL: already 115200 8N1) */
    int (*set_lines)(void *ctx, bool dtr, bool rts);            /* optional; true = asserted */
    bool (*cancelled)(void *ctx);                               /* optional: the user wants to stop */
    void *ctx;
} gecko_io_t;

typedef struct {
    /* Bytes at `off`: the count (may be short), 0 at the end, < 0 on a read error. */
    int (*read_at)(void *ctx, uint32_t off, uint8_t *buf, size_t len);
    void *ctx;
    uint32_t size;
} gecko_file_t;

#ifdef __cplusplus
}
#endif
