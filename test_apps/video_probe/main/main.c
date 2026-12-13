/*
 * Video window probe for device tests of sapp_gfx's video window (gfx_video_*, test_video.sh).
 *
 * Not an app for people. A screen laid out like a camera viewer's: a header (a title, a counter
 * that changes four times a second, a Back button marked as the way out with the Tab5 Keyboard's
 * Esc) above a dark blue picture area. Driven from the console:
 *
 *   vopen [x y w h]        open the video window (default: the picture area, 0 56 1280x664)
 *   vclose                 close it
 *   vplay <s> [fmt] [w h] [fill]
 *                          pictures for s seconds from a task, as fast as they go: a test
 *                          pattern with a box that moves (4 pictures made up front, so the
 *                          timing is the window's), fmt rgb565, rgb888 or yuv420 (default), w x h
 *                          default 640x360. While the window has stepped aside the picture area
 *                          turns dark red instead (the "LVGL way").
 *   vstop                  stop playing
 *   vdialog on|off         a dialog over the middle of the screen (Close marked as the way out)
 *   vback                  as if Back were tapped (for a Tab5 without the keyboard)
 *   vstat                  playing, shown / aside / failed, fps, Back presses, dialog open, and for
 *                          the full-screen view: header shown, leaves
 *   vfull on|off           a full-screen view on a screen of its own, with the video window over all of
 *                          it and the full-screen header (gfx_fullscreen_bar): a tap or Esc shows the
 *                          header for 3 s, Esc again (or Return to Sentinel) leaves back to this screen.
 *                          vplay draws into it; while the header shows the window steps aside.
 *   vfull paused           the same view drawn the paused way: gfx_pause(true) and solid green frames
 *                          from a task, as a game or a mirror draws
 *   vpeek [hold]           what such an app does on a tap or Esc it reads itself: gfx_fullscreen_peek()
 *                          (its change callback stops the drawing and unpauses LVGL; when the header hides
 *                          the task pauses LVGL and draws again). "hold": a finger is down for 600 ms
 *                          from just before the peek, whose lift must not hide the header.
 *
 * plus sapp_gfx's commands (video, shot, kbd, tap, perf...).
 */
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "board.h"
#include "gfx.h"
#include "gfx_theme.h"
#include "sapp.h"
#include "sapp_console.h"

static const char *TAG = "vprobe";

#define HDR_H 56
#define C_AREA 0x102040         /* the picture area when LVGL draws it */
#define C_ASIDE 0x401010        /* ... after a picture that could not go to the window */
#define NPIC 4

static lv_obj_t *s_area, *s_count, *s_dialog, *s_back;
static lv_obj_t *s_main, *s_full, *s_full_bar;  /* vfull: the probe's screen, the full-screen view and its header */
static lv_obj_t *volatile s_pic;                /* where the LVGL way draws: s_area, or s_full */
static volatile uint32_t s_backs, s_leaves;
static volatile bool s_pmode, s_pdraw, s_pbusy, s_presume;   /* vfull paused */
static volatile uint32_t s_pframes;

static struct {
    volatile bool run, stop;
    gfx_video_fmt_t fmt;
    int w, h, secs;
    unsigned flags;
    uint8_t *pic[NPIC];
    size_t bytes;
    uint32_t shown, aside, failed;
    esp_err_t last_err;
    int64_t t0, t1;
} s_play;

/* ------------------------------------------------------------ the screen */

static void on_back(lv_event_t *e)
{
    (void)e;
    s_backs++;
    s_play.stop = true;
    gfx_video_close();
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    static unsigned n;
    lv_label_set_text_fmt(s_count, "%u", ++n);
}

static void on_dialog_close(lv_event_t *e)
{
    (void)e;
    if (s_dialog) {
        lv_obj_delete(s_dialog);
        s_dialog = NULL;
    }
}

static void dialog(bool on)
{
    if (on && !s_dialog) {
        s_dialog = lv_obj_create(lv_layer_top());
        lv_obj_set_size(s_dialog, 500, 300);
        lv_obj_center(s_dialog);
        lv_obj_set_style_bg_color(s_dialog, lv_color_hex(0x404040), 0);
        lv_obj_t *l = lv_label_create(s_dialog);
        lv_label_set_text(l, "Dialog");
        lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 10);
        lv_obj_t *b = lv_button_create(s_dialog);
        lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, -10);
        lv_obj_add_event_cb(b, on_dialog_close, LV_EVENT_CLICKED, NULL);
        lv_label_set_text(lv_label_create(b), "Close");
        gfx_kbd_mark_escape(b);
    } else if (!on && s_dialog) {
        lv_obj_delete(s_dialog);
        s_dialog = NULL;
    }
}

static void ui_build(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *hdr = lv_obj_create(scr);
    lv_obj_remove_style_all(hdr);
    lv_obj_set_size(hdr, GFX_W, HDR_H);
    lv_obj_set_style_bg_color(hdr, lv_color_hex(0x303030), 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    lv_obj_t *t = lv_label_create(hdr);
    lv_label_set_text(t, "Video probe");
    lv_obj_set_style_text_color(t, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 16, 0);
    s_count = lv_label_create(hdr);
    lv_obj_set_style_text_color(s_count, lv_color_hex(0xFFFF00), 0);
    lv_obj_align(s_count, LV_ALIGN_CENTER, 0, 0);
    lv_label_set_text(s_count, "0");
    lv_obj_t *back = s_back = lv_button_create(hdr);
    lv_obj_set_size(back, 120, 44);
    lv_obj_align(back, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    lv_label_set_text(lv_label_create(back), "Back");
    gfx_kbd_mark_escape(back);
    s_area = lv_obj_create(scr);
    lv_obj_remove_style_all(s_area);
    lv_obj_set_pos(s_area, 0, HDR_H);
    lv_obj_set_size(s_area, GFX_W, GFX_H - HDR_H);
    lv_obj_set_style_bg_color(s_area, lv_color_hex(C_AREA), 0);
    lv_obj_set_style_bg_opa(s_area, LV_OPA_COVER, 0);
    lv_timer_create(tick_cb, 250, NULL);
    s_main = scr;
    s_pic = s_area;
}

/* ------------------------------------------------------------ the full-screen view (vfull) */

static void full_off(void)
{
    if (!s_full) {
        return;
    }
    if (s_pmode) {
        s_pmode = s_pdraw = false;          /* the drawing task ends */
        while (s_pbusy) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        gfx_pause(false);
    }
    gfx_video_close();
    lv_screen_load(s_main);
    lv_obj_t *scr = lv_obj_get_screen(s_full);
    s_full = s_full_bar = NULL;                 /* the header goes with the view */
    s_pic = s_area;
    lv_obj_delete(scr);
}

/* Return to Sentinel on the full-screen header: back to the probe's screen (an app would leave). */
static void on_full_leave(lv_event_t *e)
{
    (void)e;
    s_leaves++;
    full_off();
}

/* vfull paused: the frames, drawn by the CPU into the back buffer while LVGL is paused. */
static void paused_task(void *arg)
{
    (void)arg;
    while (s_pmode) {
        if (s_presume) {
            s_presume = false;
            gfx_pause(true);
            s_pdraw = true;
        }
        if (s_pdraw) {
            s_pbusy = true;
            if (s_pdraw) {
                board_framebuffer_wait();
                uint16_t *fb = board_framebuffer_back();
                for (int i = 0; i < BOARD_LCD_W * BOARD_LCD_H; i++) {
                    fb[i] = 0x07E0;         /* green */
                }
                board_framebuffer_commit(0, BOARD_LCD_H);
                board_framebuffer_swap();
                s_pframes++;
            }
            s_pbusy = false;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    vTaskDelete(NULL);
}

/* The header's change callback for the paused view (recipe B). */
static void on_paused_bar(bool shown, void *user)
{
    (void)user;
    if (shown) {
        s_pdraw = false;                    /* stop drawing, then give LVGL the panel */
        while (s_pbusy) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        gfx_pause(false);
    } else if (s_pmode) {
        s_presume = true;                   /* the drawing task pauses LVGL and draws again */
    }
}

static esp_err_t full_on(void)
{
    if (s_full) {
        return ESP_OK;
    }
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s_full = lv_obj_create(scr);
    lv_obj_remove_style_all(s_full);
    lv_obj_set_size(s_full, GFX_W, GFX_H);
    lv_obj_set_style_bg_color(s_full, lv_color_hex(C_AREA), 0);
    lv_obj_set_style_bg_opa(s_full, LV_OPA_COVER, 0);
    s_full_bar = gfx_fullscreen_bar(s_full, "Video probe, full screen", NULL, on_full_leave, NULL);
    lv_screen_load(scr);
    s_pic = s_full;
    return gfx_video_open(0, 0, GFX_W, GFX_H);
}

static esp_err_t full_on_paused(void)
{
    if (s_full) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = full_on();
    gfx_video_close();
    if (err != ESP_OK) {
        return err;
    }
    gfx_fullscreen_on_change(s_full_bar, on_paused_bar, NULL);
    s_pframes = 0;
    s_pmode = true;
    s_presume = true;
    if (xTaskCreate(paused_task, "vpaused", 4096, NULL, 4, NULL) != pdPASS) {
        s_pmode = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------ pictures */

static void bar_rgb(int i, uint8_t *r, uint8_t *g, uint8_t *b)
{
    static const uint8_t BARS[8][3] = {{235, 235, 235}, {235, 235, 16}, {16, 235, 235}, {16, 235, 16},
                                       {235, 16, 235},  {235, 16, 16},  {16, 16, 235},  {16, 16, 16}};
    *r = BARS[i & 7][0];
    *g = BARS[i & 7][1];
    *b = BARS[i & 7][2];
}

/* Eight colour bars, a white box at column `box` of 64 (8 wide, the middle third high). */
static void draw(uint8_t *buf, gfx_video_fmt_t fmt, int w, int h, int box)
{
    int bx0 = box * w / 64, bx1 = (box + 8) * w / 64, by0 = h / 3, by1 = h * 2 / 3;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t r, g, b;
            if (x >= bx0 && x < bx1 && y >= by0 && y < by1) {
                r = g = b = 255;
            } else {
                bar_rgb(x * 8 / w, &r, &g, &b);
            }
            if (fmt == GFX_VIDEO_RGB565) {
                ((uint16_t *)buf)[(size_t)y * w + x] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            } else if (fmt == GFX_VIDEO_RGB888) {
                uint8_t *o = buf + ((size_t)y * w + x) * 3;
                o[0] = b;
                o[1] = g;
                o[2] = r;
            } else {
                uint8_t *row = buf + (size_t)y * w * 3 / 2;
                row[(x / 2) * 3 + 1 + (x & 1)] = (uint8_t)(16 + ((66 * r + 129 * g + 25 * b + 128) >> 8));
                if (!(x & 1)) {
                    int c = (y & 1) ? 128 + ((112 * r - 94 * g - 18 * b + 128) >> 8)
                                    : 128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8);
                    row[(x / 2) * 3] = (uint8_t)c;
                }
            }
        }
    }
}

static void free_pics(void)
{
    for (int i = 0; i < NPIC; i++) {
        heap_caps_free(s_play.pic[i]);
        s_play.pic[i] = NULL;
    }
}

static void play_task(void *arg)
{
    (void)arg;
    gfx_video_pic_t pic = {.fmt = s_play.fmt, .w = s_play.w, .h = s_play.h, .flags = s_play.flags};
    bool was_aside = false;
    int64_t end = esp_timer_get_time() + (int64_t)s_play.secs * 1000000;
    s_play.t0 = esp_timer_get_time();
    for (int i = 0; !s_play.stop && esp_timer_get_time() < end; i = (i + 1) % NPIC) {
        pic.data = s_play.pic[i];
        esp_err_t err = gfx_video_show(&pic);
        s_play.last_err = err;
        if (err == ESP_OK) {
            s_play.shown++;
            s_play.t1 = esp_timer_get_time();
            was_aside = false;
        } else if (err == ESP_ERR_INVALID_STATE) {
            s_play.aside++;
            if (!was_aside) {
                /* the LVGL way, as an app would draw its own image of the picture */
                gfx_lock();
                lv_obj_set_style_bg_color(s_pic, lv_color_hex(C_ASIDE), 0);
                gfx_unlock();
                was_aside = true;
            }
            vTaskDelay(pdMS_TO_TICKS(40));
        } else {
            s_play.failed++;
            vTaskDelay(pdMS_TO_TICKS(40));
        }
    }
    gfx_lock();
    lv_obj_set_style_bg_color(s_pic, lv_color_hex(C_AREA), 0);
    gfx_unlock();
    free_pics();
    s_play.run = false;
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------ console */

static void cmd_vopen(int argc, char **argv)
{
    int x = 0, y = HDR_H, w = GFX_W, h = GFX_H - HDR_H;
    if (argc >= 5) {
        x = atoi(argv[1]);
        y = atoi(argv[2]);
        w = atoi(argv[3]);
        h = atoi(argv[4]);
    }
    esp_err_t err = gfx_video_open(x, y, w, h);
    if (err != ESP_OK) {
        console_err("vopen %s", esp_err_to_name(err));
        return;
    }
    console_ok("vopen %d %d %dx%d", x, y, w, h);
}

static void cmd_vclose(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    gfx_video_close();
    console_ok("vclose");
}

static void cmd_vplay(int argc, char **argv)
{
    if (s_play.run) {
        console_err("already playing");
        return;
    }
    int secs = argc > 1 ? atoi(argv[1]) : 5;
    gfx_video_fmt_t fmt = GFX_VIDEO_YUV420;
    if (argc > 2) {
        fmt = !strcmp(argv[2], "rgb565") ? GFX_VIDEO_RGB565 : !strcmp(argv[2], "rgb888") ? GFX_VIDEO_RGB888 : GFX_VIDEO_YUV420;
    }
    int w = argc > 4 ? atoi(argv[3]) : 640, h = argc > 4 ? atoi(argv[4]) : 360;
    if (fmt == GFX_VIDEO_YUV420) {
        w &= ~1;
        h &= ~1;
    }
    if (secs < 1 || secs > 600 || w < 16 || h < 16 || w > 2560 || h > 1600) {
        console_err("usage: vplay <1-600 s> [rgb565|rgb888|yuv420] [w h] [fill]");
        return;
    }
    size_t bpp2 = fmt == GFX_VIDEO_RGB565 ? 4 : fmt == GFX_VIDEO_RGB888 ? 6 : 3;
    s_play.bytes = ((size_t)w * h * bpp2 / 2 + 127) & ~(size_t)127;
    for (int i = 0; i < NPIC; i++) {
        s_play.pic[i] = heap_caps_aligned_calloc(128, 1, s_play.bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_play.pic[i]) {
            free_pics();
            console_err("no memory for %d pictures of %dx%d", NPIC, w, h);
            return;
        }
        draw(s_play.pic[i], fmt, w, h, i * 56 / NPIC);
    }
    s_play.fmt = fmt;
    s_play.w = w;
    s_play.h = h;
    s_play.secs = secs;
    s_play.flags = argc > 5 && !strcmp(argv[5], "fill") ? GFX_VIDEO_FILL : 0;
    s_play.shown = s_play.aside = s_play.failed = 0;
    s_play.last_err = ESP_OK;
    s_play.t0 = s_play.t1 = 0;
    s_play.stop = false;
    s_play.run = true;
    /* Not pinned: the UI task moves between the cores. */
    if (xTaskCreate(play_task, "vplay", 4096, NULL, 5, NULL) != pdPASS) {
        s_play.run = false;
        free_pics();
        console_err("no task");
        return;
    }
    console_ok("vplay %d s %dx%d", secs, w, h);
}

static void cmd_vstop(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    s_play.stop = true;
    for (int i = 0; i < 100 && s_play.run; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    console_ok("vstop");
}

static void cmd_vdialog(int argc, char **argv)
{
    bool on = argc > 1 && !strcmp(argv[1], "on");
    gfx_lock();
    dialog(on);
    gfx_unlock();
    console_ok("vdialog %s", on ? "on" : "off");
}

static void cmd_vback(int argc, char **argv)
{
    /* A tap on Back, for a Tab5 without the keyboard (its Esc is tested with "kbd key 0x29"). */
    (void)argc;
    (void)argv;
    gfx_lock();
    lv_obj_send_event(s_back, LV_EVENT_CLICKED, NULL);
    gfx_unlock();
    console_ok("vback");
}

static void cmd_vfull(int argc, char **argv)
{
    const char *how = argc > 1 ? argv[1] : "off";
    gfx_lock();
    esp_err_t err = ESP_OK;
    if (!strcmp(how, "on")) {
        err = full_on();
    } else if (!strcmp(how, "paused")) {
        err = full_on_paused();
    } else {
        how = "off";
        full_off();
    }
    gfx_unlock();
    if (err != ESP_OK) {
        console_err("vfull %s", esp_err_to_name(err));
        return;
    }
    console_ok("vfull %s", how);
}

static void cmd_vpeek(int argc, char **argv)
{
    if (!s_full) {
        console_err("no full-screen view (vfull on|paused)");
        return;
    }
    if (argc > 1 && !strcmp(argv[1], "hold")) {
        gfx_inject_start(640, 500, 640, 500, 600);  /* a finger down for 600 ms, still down at the peek */
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    gfx_lock();
    gfx_fullscreen_peek(s_full_bar);
    gfx_unlock();
    console_ok("vpeek");
}

/* The console answers from sapp_init() on, before the display and LVGL are up: test scripts wait for this. */
static volatile bool s_ready;

static void cmd_vstat(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint32_t span = (uint32_t)(s_play.t1 - s_play.t0);
    unsigned fps10 = s_play.shown > 1 && span ? (unsigned)((uint64_t)(s_play.shown - 1) * 10000000ull / span) : 0;
    gfx_lock();
    bool dlg = s_dialog != NULL;
    bool full = s_full != NULL, bar = full && gfx_fullscreen_shown(s_full_bar);
    gfx_unlock();
    console_ok("vstat playing=%d shown=%u aside=%u failed=%u fps=%u.%u last=%s backs=%u dialog=%d showing=%d "
               "full=%d bar=%d leaves=%u paused=%d pframes=%u ready=%d",
               s_play.run, (unsigned)s_play.shown, (unsigned)s_play.aside, (unsigned)s_play.failed, fps10 / 10,
               fps10 % 10, esp_err_to_name(s_play.last_err), (unsigned)s_backs, dlg, gfx_video_showing(), full, bar,
               (unsigned)s_leaves, gfx_paused(), (unsigned)s_pframes, s_ready && gfx_ready());
}

void app_main(void)
{
    static const sapp_info_t info = {.name = "Video probe", .id = "vprobe"};
    gfx_early_init();
    sapp_init(&info);
    gfx_register_cmds();
    console_register("vopen", "vopen [x y w h]: open the video window", cmd_vopen);
    console_register("vclose", "vclose: close the video window", cmd_vclose);
    console_register("vplay", "vplay <s> [rgb565|rgb888|yuv420] [w h] [fill]: test pictures", cmd_vplay);
    console_register("vstop", "vstop: stop playing", cmd_vstop);
    console_register("vdialog", "vdialog on|off: a dialog over the screen", cmd_vdialog);
    console_register("vback", "vback: as if Back were tapped", cmd_vback);
    console_register("vstat", "vstat: playing state and counts", cmd_vstat);
    console_register("vfull", "vfull on|paused|off: a full-screen view with the full-screen header", cmd_vfull);
    console_register("vpeek", "vpeek [hold]: show the full-screen header as a paused app does", cmd_vpeek);
    esp_err_t err = board_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "board init failed: %s", esp_err_to_name(err));
        return;
    }
    err = board_display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
        return;
    }
    board_touch_init();
    gfx_init();
    gfx_lock();
    ui_build();
    gfx_unlock();
    vTaskDelay(pdMS_TO_TICKS(120));
    board_backlight(50);
    s_ready = gfx_ready();
    ESP_LOGI(TAG, "ready");
}
