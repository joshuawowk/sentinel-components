/*
 * Two repairs of the camera stack under tab5_camera (cam_fix.c). Both are on by default; the switches and the
 * counters are for A/B tests on a device (test_apps/camera_flash_stress).
 *
 *  - late:  a frame that ends while flash is being written or read is handled when that is over, not in the
 *           interrupt. The cache is off during a flash operation, and the frame interrupt reads flash and PSRAM: it
 *           could stall for good, and the watchdog reset the chip without a word (#83).
 *  - clamp: a color matrix with an element beyond what the ISP takes is scaled down instead of refused. A refused one
 *           stayed with esp_video, and from then on the camera did not start again until the app restarted.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t direct;        /* frames handled in the interrupt */
    uint32_t late;          /* frames handled after a flash operation */
    uint32_t clamped;       /* color matrices that had to be scaled down */
} camera_fix_stats_t;

void camera_fix_stats(camera_fix_stats_t *st);
void camera_fix_set(bool late, bool clamp);

#ifdef __cplusplus
}
#endif
