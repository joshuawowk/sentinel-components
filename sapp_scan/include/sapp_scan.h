/*
 * Barcode and QR code reading for apps: zxing-cpp's readers behind a C API. One decoder for
 * every app that scans (Asset inventory; camera QR for joining Wi-Fi in the launcher and in
 * MeshCore Messenger).
 *
 * Works on a grey picture (one byte per pixel) or on the luma of a YUYV frame; tab5_camera's
 * camera_to_grey() makes one from any camera frame. Reading a 640 x 360 picture takes tens of
 * milliseconds on the P4; pass a smaller picture or fewer formats to go faster.
 *
 * Needs CONFIG_COMPILER_CXX_EXCEPTIONS=y in the app (zxing-cpp's decoders use exceptions).
 *
 * Options (Kconfig, "Barcode and QR reading"): CONFIG_SAPP_SCAN_QR_ONLY builds the QR reader only,
 * CONFIG_SAPP_SCAN_TEXT_MAX is the longest text, CONFIG_SAPP_SCAN_WIPE overwrites the decoder's memory.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Formats, OR-ed together. */
#define SCAN_QR         0x01u   /* QR Code, Micro QR, rMQR */
#define SCAN_DATAMATRIX 0x02u
#define SCAN_PDF417     0x04u   /* PDF417, Compact and MicroPDF417 (driver's licenses, shipping labels) */
#define SCAN_AZTEC      0x08u
#define SCAN_LINEAR     0x10u   /* every 1D code: Code 128/39/93, EAN/UPC, ITF, Codabar, DataBar... */
#define SCAN_ALL        0x1Fu

/* Longest text with its NUL (Kconfig, default 512). A scan_result_t is larger than this: not for a task's stack. */
#ifdef CONFIG_SAPP_SCAN_TEXT_MAX
#define SCAN_TEXT_MAX   CONFIG_SAPP_SCAN_TEXT_MAX
#else
#define SCAN_TEXT_MAX   512
#endif

typedef struct {
    char format[24];            /* zxing-cpp's name: "QR Code", "Code 128", "EAN-13", "Data Matrix"... */
    char text[SCAN_TEXT_MAX];   /* the content as text, NUL-terminated */
    bool truncated;             /* the content was longer than SCAN_TEXT_MAX - 1 */
    int x[4], y[4];             /* corners: top-left, top-right, bottom-right, bottom-left */
} scan_result_t;

typedef struct {
    uint32_t formats;           /* SCAN_* (0 = SCAN_ALL) */
    bool try_harder;            /* slower, finds more (blurred, small, rotated) */
    bool try_invert;            /* also light-on-dark codes */
    int max_codes;              /* stop after this many (0 = up to `max` of the call) */
    bool (*give_up)(void *);    /* QR codes only: asked between two steps (some 10 ms apart); true ends the call with what was found. May be */
    void *give_up_arg;          /* NULL. A picture full of the squares in a QR code's corners keeps the decoder for a minute without it */
} scan_opts_t;

/*
 * Read the codes in a grey picture: `width` x `height` bytes, rows `stride` bytes apart (0 =
 * width). Up to `max` results go to `out`. Returns how many were found, or -1 on bad arguments or
 * when out of memory.
 */
int scan_grey(const uint8_t *grey, int width, int height, int stride, const scan_opts_t *opts,
              scan_result_t *out, int max);
/* The same on a YUYV (Y0 U Y1 V) frame, reading its luma in place. For UYVY (U Y0 V Y1, what
 * tab5_camera's CAMERA_UYVY gives) pass the frame's address + 1. */
int scan_yuyv(const uint8_t *yuyv, int width, int height, int stride, const scan_opts_t *opts,
              scan_result_t *out, int max);

/* The upstream version of the decoder ("zxing-cpp 3.2.1"). */
const char *scan_version(void);

#ifdef __cplusplus
}
#endif
