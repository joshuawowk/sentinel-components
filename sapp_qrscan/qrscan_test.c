/* CONFIG_SAPP_QRSCAN_TEST: the console command `qrscan`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "qrscan_priv.h"
#include "sapp_console.h"
#include "sapp_qrscan.h"

#define W 1280
#define H 720

/* In the image of a test build and of no other: an app's release check looks for it */
static const char MARK[] = "TEST BUILD: the console can put pictures in place of the camera's";
static uint8_t *volatile s_pic;

void qrscan_test_frame(camera_frame_t *f)
{
    const uint8_t *p = s_pic;
    if (p) {
        vTaskDelay(pdMS_TO_TICKS(100));         /* drawing takes longer than a frame: the decoder below us needs the core too */
    }
    for (int y = 0; p && y < H; y++) {
        uint16_t *row = (uint16_t *)(void *)(f->data + (size_t)y * (size_t)f->stride);
        for (int x = 0; x < W; x++) {
            uint8_t g = p[(size_t)y * W + (size_t)x];
            row[x] = (uint16_t)((g >> 3) << 11 | (g >> 2) << 5 | g >> 3);
        }
    }
}

static void cmd(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "pic")) {
        /* A raw grey picture of 1280 x 720 bytes, or "off". One buffer, filled again: a frame may show a mix for a moment. */
        if (!strcmp(argv[2], "off")) {
            s_pic = NULL;           /* kept allocated: the camera task may be reading it */
            console_ok("qrscan");
            return;
        }
        static uint8_t *buf;
        buf = buf ? buf : heap_caps_malloc((size_t)W * H, MALLOC_CAP_SPIRAM);
        FILE *f = fopen(argv[2], "rb");
        size_t n = f && buf ? fread(buf, 1, (size_t)W * H, f) : 0;
        if (f) {
            fclose(f);
        }
        if (n != (size_t)W * H) {
            console_err("not a raw grey picture of 1280 x 720");
            return;
        }
        s_pic = buf;
        console_ok("qrscan");
        return;
    }
    const qrscan_stats_t *q = &qrscan_stats;
    console_line("%s", MARK);
    console_line("running %d, opened %u, camera error %d, frames %u, shown %u", qrscan_running(), (unsigned)q->opens, q->err,
                 (unsigned)q->frames, (unsigned)q->shown);
    console_line("read %u, with a code %u, last %u ms, longest %u ms, last stop %u ms", (unsigned)q->reads, (unsigned)q->found,
                 (unsigned)q->read_ms, (unsigned)q->read_max_ms, (unsigned)q->stop_ms);
    console_line("stack free: decoder %u, camera %u", (unsigned)q->dec_stack_free, (unsigned)q->cam_stack_free);
    console_line("internal: least %u (largest block then %u), now %u, psram now %u", (unsigned)q->internal_min,
                 (unsigned)q->internal_block, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    console_ok("qrscan");
}

void qrscan_test_register(void) { console_register("qrscan", "qrscan [pic FILE|pic off]: the last scan's numbers; a picture from the card", cmd); }
