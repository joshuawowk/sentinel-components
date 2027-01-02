#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "board.h"
#include "gfx.h"
#include "gfx_priv.h"
#include "sapp_console.h"

/* Screenshot, input injection and UI-settle commands; the protocol matches Sentinel's, so
 * tools/sappctl.py decodes "shot" the same way sentinelctl.py does. */

/* Run-length encode RGB565: (count-1) as u16 LE, then the pixel as u16 LE. */
static size_t rle16(const uint16_t *px, size_t n, uint8_t *out, size_t cap)
{
    size_t o = 0, i = 0;
    while (i < n) {
        uint16_t c = px[i];
        size_t run = 1;
        while (i + run < n && px[i + run] == c && run < 65536) {
            run++;
        }
        if (o + 4 > cap) {
            return 0;
        }
        out[o++] = (uint8_t)(run - 1);
        out[o++] = (uint8_t)((run - 1) >> 8);
        out[o++] = (uint8_t)c;
        out[o++] = (uint8_t)(c >> 8);
        i += run;
    }
    return o;
}

static void send_image(const uint16_t *px, int w, int h, const char *what, int rot)
{
    size_t n = (size_t)w * h, cap = n * 4 / 3 + 64;
    uint8_t *enc = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!enc) {
        console_err("no memory");
        return;
    }
    size_t len = rle16(px, n, enc, cap);
    if (!len) {
        heap_caps_free(enc);
        console_err("image too noisy to encode");
        return;
    }
    console_line("image %s %d %d rle16 %u %d", what, w, h, (unsigned)len, rot);
    console_send_blob(enc, len);
    heap_caps_free(enc);
    console_ok("shot");
}

/* shot      - the frame buffer the panel is scanning; the host turns it upright
 * shot ui   - LVGL's own render of the active screen (no dialogs: they live on the top layer) */
static void cmd_shot(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "ui")) {
        if (!board_framebuffer()) {
            console_err("no display");
            return;
        }
        /* Copy the front buffer while the UI task is parked: the buffers swap on every
         * refresh, and reading one in place would stitch several frames together. */
        size_t bytes = (size_t)BOARD_LCD_W * BOARD_LCD_H * 2;
        uint16_t *copy = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
        if (!copy) {
            console_err("no memory");
            return;
        }
        gfx_lock();
        memcpy(copy, board_framebuffer(), bytes);
        gfx_private_blank(copy, BOARD_LCD_W, BOARD_LCD_H, true);
        gfx_unlock();
        send_image(copy, BOARD_LCD_W, BOARD_LCD_H, "fb", gfx_rotation());
        heap_caps_free(copy);
        return;
    }
    if (!gfx_ready()) {
        console_err("no display");
        return;
    }
    gfx_lock();
    lv_draw_buf_t *snap = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    if (!snap) {
        gfx_unlock();
        console_err("snapshot failed");
        return;
    }
    /* The snapshot stride may be padded; pack rows if so. */
    int w = (int)snap->header.w, h = (int)snap->header.h;
    if (snap->header.stride != (uint32_t)w * 2) {
        for (int y = 1; y < h; y++) {
            memmove(snap->data + (size_t)y * w * 2, snap->data + (size_t)y * snap->header.stride, (size_t)w * 2);
        }
    }
    gfx_private_blank((uint16_t *)snap->data, w, h, false);
    gfx_unlock();
    send_image((const uint16_t *)snap->data, w, h, "ui", 0);
    gfx_lock();
    lv_draw_buf_destroy(snap);
    gfx_unlock();
}

static void cmd_tap(int argc, char **argv)
{
    if (argc < 3) {
        console_err("usage: tap <x> <y> [ms]");
        return;
    }
    if (!gfx_ready()) {
        console_err("no display");
        return;
    }
    gfx_inject_tap(atoi(argv[1]), atoi(argv[2]), argc > 3 ? atoi(argv[3]) : 80);
    console_ok("tap");
}

static void cmd_drag(int argc, char **argv)
{
    if (argc < 5) {
        console_err("usage: drag <x0> <y0> <x1> <y1> [ms] [nowait]");
        return;
    }
    if (!gfx_ready()) {
        console_err("no display");
        return;
    }
    int ms = argc > 5 ? atoi(argv[5]) : 300;
    if (argc > 6 && !strcmp(argv[6], "nowait")) {
        gfx_inject_start(atoi(argv[1]), atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), ms);
    } else {
        gfx_inject_drag(atoi(argv[1]), atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), ms);
    }
    console_ok("drag");
}

/* touch2 ax ay bx by dx dy ms [scale_pct] [nowait] */
static void cmd_touch2(int argc, char **argv)
{
    if (argc < 8) {
        console_err("usage: touch2 <ax> <ay> <bx> <by> <dx> <dy> <ms> [scale_pct] [nowait]");
        return;
    }
    if (!gfx_ready()) {
        console_err("no display");
        return;
    }
    int ax = atoi(argv[1]), ay = atoi(argv[2]), bx = atoi(argv[3]), by = atoi(argv[4]);
    int dx = atoi(argv[5]), dy = atoi(argv[6]), ms = atoi(argv[7]);
    int pct = argc > 8 && strcmp(argv[8], "nowait") ? atoi(argv[8]) : 100;
    /* Both fingers travel by (dx,dy); the distance between them goes to pct % about the midpoint. */
    int mx = (ax + bx) / 2 + dx, my = (ay + by) / 2 + dy;
    int vx = (bx - ax) * pct / 100, vy = (by - ay) * pct / 100;
    gfx_finger_t f[2] = {{ax, ay, mx - vx / 2, my - vy / 2, 0}, {bx, by, mx + vx / 2, my + vy / 2, 0}};
    /* The fingers rest 80 ms where they land before moving, as real ones do (see gfx.c,
     * INJ_REST_MS): a 220 px scroll that moved at once came out a notch short. */
    gfx_inject_play(f, 2, 80, ms, !(strcmp(argv[argc - 1], "nowait") == 0));
    console_ok("touch2");
}

/* hold x y ms: one finger down and still. holddrag: still for hold_ms, then it moves. */
static void cmd_hold(int argc, char **argv)
{
    if (argc < 4) {
        console_err("usage: hold <x> <y> <ms>");
        return;
    }
    if (!gfx_ready()) {
        console_err("no display");
        return;
    }
    gfx_finger_t f = {atoi(argv[1]), atoi(argv[2]), atoi(argv[1]), atoi(argv[2]), 0};
    gfx_inject_play(&f, 1, atoi(argv[3]), 0, true);
    console_ok("hold");
}

/* rest2 ax ay bx by a_up_ms b_up_ms: two fingers rest; each lifts at its own time. */
static void cmd_rest2(int argc, char **argv)
{
    if (argc < 7) {
        console_err("usage: rest2 <ax> <ay> <bx> <by> <a_up_ms> <b_up_ms>");
        return;
    }
    if (!gfx_ready()) {
        console_err("no display");
        return;
    }
    int ua = atoi(argv[5]), ub = atoi(argv[6]);
    gfx_finger_t f[2] = {{atoi(argv[1]), atoi(argv[2]), atoi(argv[1]), atoi(argv[2]), ua},
                         {atoi(argv[3]), atoi(argv[4]), atoi(argv[3]), atoi(argv[4]), ub}};
    gfx_inject_play(f, 2, 0, ua > ub ? ua : ub, true);
    console_ok("rest2");
}

static void cmd_holddrag(int argc, char **argv)
{
    if (argc < 7) {
        console_err("usage: holddrag <x0> <y0> <x1> <y1> <hold_ms> <move_ms>");
        return;
    }
    if (!gfx_ready()) {
        console_err("no display");
        return;
    }
    gfx_finger_t f = {atoi(argv[1]), atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), 0};
    gfx_inject_play(&f, 1, atoi(argv[5]), atoi(argv[6]), true);
    console_ok("holddrag");
}

static void cmd_touch(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint16_t x = 0, y = 0;
    bool down = board_touch_read(&x, &y);
    console_ok("touch %d %u %u", down, x, y);
}

static void cmd_rot(int argc, char **argv)
{
    if (argc > 1) {
        gfx_set_rotation(atoi(argv[1]));
    }
    console_ok("rotation %d", gfx_rotation());
}

/*
 * settle [ms]
 *
 * Wait until the UI has stopped changing, so a scripted tap/shot sequence does not have
 * to sleep: no LVGL animation is running and the display has nothing left to render
 * (LVGL pauses its refresh timer after each refresh and resumes it on invalidation).
 * Both must hold on two samples at least one refresh period apart. Default timeout 2000 ms.
 * The lock is held only while sampling; sleeping with it held would starve the UI task.
 * A spinner or any other endless animation never settles, so it ends in "err timeout".
 */
#define SETTLE_DEFAULT_MS 2000
#define SETTLE_MAX_MS 60000

static void cmd_settle(int argc, char **argv)
{
    long timeout_ms = SETTLE_DEFAULT_MS;
    if (argc > 1) {
        char *end = NULL;
        timeout_ms = strtol(argv[1], &end, 10);
        if (end == argv[1] || *end || timeout_ms < 1 || timeout_ms > SETTLE_MAX_MS) {
            console_err("usage: settle [timeout_ms 1-%d]", SETTLE_MAX_MS);
            return;
        }
    }
    if (!gfx_ready()) {
        console_err("no display");
        return;
    }
    const int64_t start_us = esp_timer_get_time();
    const int64_t period_us = (int64_t)LV_DEF_REFR_PERIOD * 1000;
    int64_t first_idle_us = -1;             /* time of the first sample of the current idle run */
    while (1) {
        gfx_lock();
        lv_display_t *disp = lv_display_get_default();
        lv_timer_t *refr = disp ? lv_display_get_refr_timer(disp) : NULL;
        bool idle = lv_anim_count_running() == 0 && (!refr || lv_timer_get_paused(refr));
        gfx_unlock();
        int64_t now_us = esp_timer_get_time();
        if (!idle) {
            first_idle_us = -1;
        } else if (first_idle_us < 0) {
            first_idle_us = now_us;
        } else if (now_us - first_idle_us >= period_us) {
            console_ok("settled %lld ms", (long long)((now_us - start_us) / 1000));
            return;
        }
        if (now_us - start_us >= (int64_t)timeout_ms * 1000) {
            console_err("timeout");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void cmd_bl(int argc, char **argv)
{
    if (argc < 2) {
        console_err("usage: bl <0-100>");
        return;
    }
    board_backlight(atoi(argv[1]));
    console_ok("bl %d", atoi(argv[1]));
}

void gfx_register_cmds(void)
{
    console_register("shot", "shot [ui]: screenshot of the panel frame buffer (or LVGL's render)", cmd_shot);
    console_register("tap", "tap <x> <y> [ms]: inject a touch", cmd_tap);
    console_register("drag", "drag <x0> <y0> <x1> <y1> [ms] [nowait]", cmd_drag);
    console_register("touch2", "touch2 <ax> <ay> <bx> <by> <dx> <dy> <ms> [scale_pct] [nowait]: two fingers move by dx,dy; their distance goes to scale_pct %", cmd_touch2);
    console_register("rest2", "rest2 <ax> <ay> <bx> <by> <a_up_ms> <b_up_ms>: two fingers rest, each lifts at its time", cmd_rest2);
    console_register("hold", "hold <x> <y> <ms>: one finger down and still", cmd_hold);
    console_register("holddrag", "holddrag <x0> <y0> <x1> <y1> <hold_ms> <move_ms>: still, then drags", cmd_holddrag);
    console_register("touch", "touch: read the touch controller once", cmd_touch);
    console_register("rot", "rot [0-3]: display rotation in quarter turns", cmd_rot);
    console_register("settle", "settle [ms]: wait until animations and redraws are done (default 2000)", cmd_settle);
    console_register("bl", "bl <0-100>: backlight", cmd_bl);
    gfx_video_register_cmd();
}
