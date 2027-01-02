#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "tab5_camera.h"

typedef struct {
    uint32_t opens, frames, reads, found;       /* pictures read, and those with a code */
    uint32_t read_ms, read_max_ms;              /* the last picture, the longest */
    uint32_t stop_ms;                           /* how long the last stop took */
    uint32_t shown;                             /* preview pictures */
    uint32_t dec_stack_free, cam_stack_free;    /* least, in bytes */
    uint32_t internal_min;                      /* least free internal memory seen while a scan ran */
    uint32_t internal_block;                    /* the largest free block at that time */
    int err;                                    /* of the last camera_open() */
} qrscan_stats_t;
extern qrscan_stats_t qrscan_stats;

#if CONFIG_SAPP_QRSCAN_TEST
/* Puts the picture chosen with `qrscan pic` over a frame (RGB565). */
void qrscan_test_frame(camera_frame_t *f);
#endif
