/*
 * Geometry for the video window (gfx_video.c), kept free of LVGL and ESP-IDF so the host tests
 * can check it: cutting a rectangle out of another, fitting a picture into the window at the
 * scales the pixel-processing accelerator (PPA) can do, and steering clear of the block shapes
 * that hang it.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int32_t x1, y1, x2, y2;         /* inclusive, as LVGL's lv_area_t */
} vid_rect_t;

/* The parts of a outside hole, as up to four rectangles that do not overlap (above, below, then
 * left and right of the hole within its rows). Returns how many: 1 (a itself) when they do not
 * meet, 0 when hole covers a. */
int vid_rect_minus(const vid_rect_t *a, const vid_rect_t *hole, vid_rect_t out[4]);

/* The PPA scales by k/16 (1 <= k <= 255): a block of n pixels comes out n*k/16 pixels long. */
#define VID_K_MAX 255

/*
 * Whether the PPA finishes a scale (k/16) of an in_w x in_h block written as 16-bit pixels.
 * Hardware bug DIG-734 (esp-idf#19023): the engine cuts the block into units of 64 output
 * columns by one macro block (16 or 32 input rows, by chip revision); when there is more than
 * one unit and the leftover unit holds about one 2D-DMA FIFO (1536 bits) or less, the transfer
 * never completes. ESP-IDF 5.4 has no workaround; 6.x sets a bypass bit for leftovers strictly
 * below the FIFO. Refused here: leftovers within twice the FIFO, counted both as ESP-IDF counts
 * them and with the block's sides swapped (as tab5_board does for turned blocks).
 */
bool vid_ppa_safe(int32_t in_w, int32_t in_h, int32_t k);

enum {
    VID_FIT_FILL = 1 << 0,          /* cover the window, cropping the picture's edges, instead of fitting it */
    VID_FIT_EVEN = 1 << 1,          /* YUV 4:2:0: block width, height and offsets must be even */
};

typedef struct {
    int32_t k;                      /* scale k/16 */
    int32_t in_x, in_y, in_w, in_h; /* the block of the picture to scale (inside the one asked for) */
    int32_t out_x, out_y;           /* where it lands, relative to the window's top-left */
    int32_t out_w, out_h;           /* in_w*k/16 x in_h*k/16, never larger than the window */
} vid_fit_t;

/*
 * Fits the w x h block at (x, y) of a picture into a win_w x win_h window: the largest scale
 * that fits it whole (or with VID_FIT_FILL the smallest that covers the window, its edges
 * cropped evenly), centred. The block is trimmed by a few pixels where the full one would hang
 * the PPA (vid_ppa_safe). A picture under 1/16 of the window is shown at 16 times its size.
 * False when the picture is over 16 times the window (no k fits) or no safe block is found.
 */
bool vid_fit(int32_t x, int32_t y, int32_t w, int32_t h, int32_t win_w, int32_t win_h, unsigned flags,
             vid_fit_t *out);

/*
 * Leaves out the picture's top so that nothing of it lands above row `top` of the window (as when a
 * header covers the window's top rows): drops whole input rows from the top of f's block, keeps its
 * bottom edge where it was and its scale, so what is left of the picture does not move. Further rows
 * go when the shorter block would hang the PPA (vid_ppa_safe). Unchanged when the picture starts at
 * or below `top`. False when nothing would be left or no safe block is found.
 */
bool vid_crop_top(vid_fit_t *f, int32_t top, unsigned flags);
