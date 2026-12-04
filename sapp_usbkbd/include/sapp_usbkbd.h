/*
 * USB keyboards and barcode scanners on the Tab5's USB-A port, through Espressif's USB host HID
 * driver (esp-usb, Apache-2.0). A barcode scanner in its usual keyboard mode types each code and
 * Enter; this component turns its reports into lines an app reads with usbkbd_get_line(), and
 * tells scanner lines (typed in milliseconds) from lines a person typed. Keys can also go to a
 * callback, one by one.
 *
 * Boot-protocol keyboards and report-protocol keyboards (most scanners) work; US layout. Up to
 * USBKBD_MAX keyboards at once, through a hub. Mice and other HID devices are left alone.
 *
 * Shares the USB host library with sapp_usbserial and the app: whichever starts first installs it
 * and runs its event loop.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define USBKBD_MAX       2
#define USBKBD_LINE_MAX  256

/*
 * Once, after board_init(): powers USB-A, installs the USB host library (unless the app or
 * sapp_usbserial did) and the HID driver, and opens every keyboard plugged in from then on.
 */
esp_err_t usbkbd_start(void);

typedef struct {
    char text[USBKBD_LINE_MAX];   /* without the Enter or Tab that ended it */
    bool fast;                    /* typed at scanner speed (every key within max_gap_ms) */
    bool truncated;               /* longer than USBKBD_LINE_MAX - 1: the rest was dropped */
    bool injected;                /* from usbkbd_inject(), not a device */
    int64_t time_us;              /* esp_timer time of the Enter */
} usbkbd_line_t;

/* The oldest line not yet read, waiting up to timeout_ms. Up to 8 lines wait; when full, the
 * oldest is dropped (usbkbd_status().lines_dropped). */
bool usbkbd_get_line(usbkbd_line_t *out, uint32_t timeout_ms);
/* Throw away waiting lines (for example when leaving a scan screen). */
void usbkbd_flush(void);

/* The longest pause between keys for a line to count as scanned (default 30 ms). */
void usbkbd_set_max_gap_ms(uint32_t ms);

typedef struct {
    uint8_t usage;      /* HID Keyboard page usage */
    uint8_t mods;       /* modifier byte (0x01 LCtrl, 0x02 LShift, 0x04 LAlt, 0x08 LGUI, 0x10.. right) */
    char ch;            /* what it types on a US layout ('\n' Enter, '\t' Tab, '\b' Backspace), or 0 */
    bool down;
} usbkbd_key_t;

/* Every key, as it goes down and up, on the USB driver's task: copy what you need and return.
 * Lines are assembled whether or not a callback is set. NULL removes it. */
void usbkbd_set_key_cb(void (*fn)(const usbkbd_key_t *key, void *arg), void *arg);

/* Type `text` as if a scanner had, ending with Enter: for console commands and device tests.
 * Goes through the same line assembly; the line is marked fast and injected. */
void usbkbd_inject(const char *text);

typedef struct {
    bool started;
    int keyboards;              /* open now */
    uint16_t vid, pid;          /* the last keyboard opened */
    char name[40];              /* its product string */
    uint32_t reports, keys, lines, lines_dropped;
} usbkbd_status_t;
void usbkbd_status(usbkbd_status_t *st);

#ifdef __cplusplus
}
#endif
