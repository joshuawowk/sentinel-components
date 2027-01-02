/* CONFIG_SAPP_QRSCAN_TEST: the console command `qrscan`. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "qrscan_priv.h"
#include "sapp_console.h"
#include "sapp_qrscan.h"
#include "test_codes.h"

#define W 1280
#define H 720
#define N_CODES (int)(sizeof(TEST_CODES) / sizeof(TEST_CODES[0]))

/* In the image of a test build and of no other: an app's release check looks for it */
static const char MARK[] = "TEST BUILD: the console can put pictures in place of the camera's";
static uint16_t *volatile s_pic;        /* what goes over the camera's frames; one buffer, drawn again for the next */
static uint16_t *s_buf;

void qrscan_test_frame(camera_frame_t *f)
{
    const uint16_t *p = s_pic;
    for (int y = 0; p && y < H; y++) {
        memcpy(f->data + (size_t)y * (size_t)f->stride, p + (size_t)y * W, W * 2);
    }
    if (p) {
        vTaskDelay(pdMS_TO_TICKS(30));  /* this copy takes longer than a frame lasts: the decoder, below us, needs the core too */
    }
}

static uint16_t rgb(int g) { return (uint16_t)((g >> 3) << 11 | (g >> 2) << 5 | g >> 3); }

static bool code(const char *name, int px, int shift)
{
    const test_code_t *c = NULL;
    for (int i = 0; i < N_CODES; i++) {
        c = strcmp(TEST_CODES[i].name, name) ? c : &TEST_CODES[i];
    }
    if (!c || px < 1 || px > 40) {
        return false;
    }
    int w = (c->n + 3) / 4, x0 = W / 2 - c->n * px / 2 + shift, y0 = H / 2 - c->n * px / 2;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int mx = x - x0 < 0 ? -1 : (x - x0) / px, my = y - y0 < 0 ? -1 : (y - y0) / px, g = 220;
            if (mx >= 0 && my >= 0 && mx < c->n && my < c->n) {
                char h = c->rows[my * w + mx / 4];
                g = (h <= '9' ? h - '0' : h - 'a' + 10) >> (3 - mx % 4) & 1 ? 40 : 220;
            } else if (mx < -4 || my < -4 || mx >= c->n + 4 || my >= c->n + 4) {
                g = 140;
            }
            if (shift <= 0 || x >= x0 - 4 * px) {       /* a second code to the right leaves the first */
                s_buf[y * W + x] = rgb(g);
            }
        }
    }
    return true;
}

/* The squares of a QR code's corners all over the picture, px pixels a module: each three of them could be a code */
static void sheet(int px)
{
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int u = x / px % 8, v = y / px % 8;
            bool ring = u < 7 && v < 7 && (u == 0 || u == 6 || v == 0 || v == 6), dot = u >= 2 && u <= 4 && v >= 2 && v <= 4;
            s_buf[y * W + x] = rgb(ring || dot ? 40 : 220);
        }
    }
}

/* Returns while a picture is being read, `ms` after it was begun, so that the next command comes in the middle of it */
static bool mid_read(int ms)
{
    for (int i = 0; i < 1000; i++) {
        int64_t t = qrscan_stats.reading_since;
        if (t && esp_timer_get_time() - t >= ms * 1000) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}

static void cmd(int argc, char **argv)
{
    const char *sub = argc >= 2 ? argv[1] : "";
    if (!strcmp(sub, "off")) {
        s_pic = NULL;
        console_ok("qrscan");
        return;
    }
    if (!strcmp(sub, "mid")) {
        mid_read(argc >= 3 ? atoi(argv[2]) : 100) ? console_ok("reading") : console_err("no picture is being read");
        return;
    }
    if (argc >= 3 && (!strcmp(sub, "code") || !strcmp(sub, "pic") || !strcmp(sub, "sheet"))) {
        s_buf = s_buf ? s_buf : heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
        bool ok = false;
        s_pic = NULL;                       /* not while it is drawn: of two codes the scan would see one alone */
        vTaskDelay(pdMS_TO_TICKS(50));
        if (s_buf && !strcmp(sub, "code")) {
            int px = argc >= 4 ? atoi(argv[3]) : 8;
            ok = code(argv[2], px, argc >= 5 ? -320 : 0) && (argc < 5 || code(argv[4], px, 320));
        } else if (s_buf && !strcmp(sub, "sheet")) {
            int px = atoi(argv[2]);
            ok = px >= 1 && px <= 20;
            if (ok) {
                sheet(px);
            }
        } else if (s_buf) {             /* raw grey, 1280 x 720 bytes */
            static uint8_t row[W];
            FILE *f = fopen(argv[2], "rb");
            for (int y = 0; f && y < H; y++) {
                ok = fread(row, 1, W, f) == W;
                for (int x = 0; ok && x < W; x++) {
                    s_buf[y * W + x] = rgb(row[x]);
                }
            }
            if (f) {
                fclose(f);
            }
        }
        if (!ok) {
            console_err("no such code, or not a raw grey picture of 1280 x 720");
            return;
        }
        s_pic = s_buf;
        console_ok("qrscan");
        return;
    }
    const qrscan_stats_t *q = &qrscan_stats;
    console_line("%s", MARK);
    console_line("running %d, opened %u, camera error %d, frames %u, shown %u", qrscan_running(), (unsigned)q->opens, q->err,
                 (unsigned)q->frames, (unsigned)q->shown);
    console_line("read %u, with a code %u, last %u ms, longest %u ms, reading %d", (unsigned)q->reads, (unsigned)q->found,
                 (unsigned)q->read_ms, (unsigned)q->read_max_ms, q->reading_since != 0);
    console_line("end: UI busy %u ms, all over after %u ms, thrown away %u, given up %u, camera off %d", (unsigned)q->stop_ms, (unsigned)q->end_ms,
                 (unsigned)q->discarded, (unsigned)q->given_up, !camera_is_open());
    console_line("stack free: decoder %u, camera %u", (unsigned)q->dec_stack_free, (unsigned)q->cam_stack_free);
    console_line("internal: least %u (largest block then %u), now %u, psram now %u, tasks %u", (unsigned)q->internal_min,
                 (unsigned)q->internal_block, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)uxTaskGetNumberOfTasks());
    console_ok("qrscan");
}

void qrscan_test_register(void)
{
    console_register("qrscan", "qrscan [code NAME [PX [NAME2]] | pic FILE | sheet PX | off | mid [MS]]: the last scan's numbers; a made-up code or a "
                     "picture from the card in place of the camera's; wait until a picture is being read", cmd);
}
