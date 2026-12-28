#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl_private.h"           /* the display's invalidated areas, read at render start */
#include "board.h"
#include "sapp_console.h"
#include "gfx.h"
#include "gfx_theme.h"
#include "gfx_kbd.h"
#include "gfx_priv.h"
#include "vid_geom.h"

static const char *TAG = "gfx";

/*
 * Draw buffers ("bands"), two of each kind, in lines of full landscape width.
 * Normally they are in PSRAM. While something scrolls - every frame redraws most
 * of the screen - the UI switches to internal-RAM bands: the accelerator reads
 * those 2.5x faster (47 vs 19 Mpixel/s) and LVGL renders into them faster too.
 * They are not kept: 80 KiB of internal RAM is more than the largest block an
 * install or a download needs (64 KiB) can spare, and those run behind dialogs,
 * never during a scroll.
 */
#define BAND_LINES_PSRAM    40
#define BAND_LINES_INTERNAL CONFIG_SAPP_GFX_BAND_LINES      /* 0: never */
/* The accelerator does not take a turned band this thin (board_framebuffer_put_part), so the CPU would rotate
 * every chunk: slower than the PSRAM bands. */
_Static_assert(BAND_LINES_INTERNAL == 0 || BAND_LINES_INTERNAL >= 16, "CONFIG_SAPP_GFX_BAND_LINES is 0 or 16 to 40");

static SemaphoreHandle_t s_lock;
static lv_display_t *s_disp;
static lv_indev_t *s_indev;
static int s_rot = 1;
static SemaphoreHandle_t s_put_sem;     /* a background copy into the frame buffer finished */
static volatile bool s_put_busy;        /* ... is still running */
static bool s_ppa_failed;               /* the accelerator stopped answering: rotate in software */
static bool s_repaint;                  /* paint everything again after the current refresh */
static bool s_two_buffers;
static void *s_bands_psram[2], *s_bands_internal[2];
static bool s_scroll_tried;             /* tried internal bands for this scroll */
static int64_t s_scroll_seen_us;
static int s_put_geom[5];               /* the copy in flight: w h rotation x y */

/* Injected pointer path, in logical coordinates: one or two fingers that rest where they
 * are for hold_us, then move in a straight line to their end points over dur_us. */
static struct {
    volatile bool active;
    bool seen_down;             /* gfx_inject_points() reported a contact */
    bool lv_down;               /* LVGL's touch read reported the press: only then may the release come */
    bool end_seen;              /* ... at the end positions */
    int nf;
    int x0[2], y0[2], x1[2], y1[2];
    int64_t up_us[2];
    int64_t start_us, hold_us, dur_us;
} s_inj;

static void inj_finger(int i, int64_t t, int *x, int *y)
{
    int64_t m = t - s_inj.hold_us;
    if (m <= 0) {
        *x = s_inj.x0[i];
        *y = s_inj.y0[i];
    } else if (m >= s_inj.dur_us) {
        *x = s_inj.x1[i];
        *y = s_inj.y1[i];
    } else {
        *x = s_inj.x0[i] + (int)((s_inj.x1[i] - s_inj.x0[i]) * m / s_inj.dur_us);
        *y = s_inj.y0[i] + (int)((s_inj.y1[i] - s_inj.y0[i]) * m / s_inj.dur_us);
    }
}

/* The lock exists before anything can ask for it: the console starts before the display
 * does, and stays up when the panel is not found. */
static StaticSemaphore_t s_lock_buf;
static bool s_ui_running;               /* the UI task exists: injected input will be consumed */

void gfx_early_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateRecursiveMutexStatic(&s_lock_buf);
    }
}

bool gfx_ready(void) { return s_disp != NULL && s_ui_running; }
/* Tasks blocked in gfx_lock(): gfx_video_show() lets them in before it takes the lock again. */
static volatile uint32_t s_lock_waiting;

void gfx_lock(void)
{
    if (xSemaphoreTakeRecursive(s_lock, 0) == pdTRUE) {
        return;
    }
    __atomic_fetch_add(&s_lock_waiting, 1, __ATOMIC_RELAXED);
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    __atomic_fetch_sub(&s_lock_waiting, 1, __ATOMIC_RELAXED);
}

bool gfx_lock_timeout(uint32_t ms)
{
    if (xSemaphoreTakeRecursive(s_lock, 0) == pdTRUE) {
        return true;
    }
    __atomic_fetch_add(&s_lock_waiting, 1, __ATOMIC_RELAXED);
    bool got = xSemaphoreTakeRecursive(s_lock, pdMS_TO_TICKS(ms)) == pdTRUE;
    __atomic_fetch_sub(&s_lock_waiting, 1, __ATOMIC_RELAXED);
    return got;
}

/* The UI task draws and flushes only under the lock. A caller that is the UI task, or holds the lock, has it
 * already; one that another holder waits for gives up, and the restart goes on as it did without this. */
#define EXIT_HOLD_MS 500
void gfx_exit_hold(void)
{
    if (gfx_ready() && !gfx_lock_timeout(EXIT_HOLD_MS)) {
        ESP_LOGW(TAG, "the UI is still busy; restarting anyway");
    }
}

bool gfx_priv_lock_wanted(void) { return __atomic_load_n(&s_lock_waiting, __ATOMIC_RELAXED) != 0; }
void gfx_unlock(void) { xSemaphoreGiveRecursive(s_lock); }
int gfx_rotation(void) { return s_rot; }
uint32_t gfx_idle_ms(void) { return s_disp ? lv_display_get_inactive_time(s_disp) : 0; }

static uint32_t tick_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/*
 * Frame statistics for the "perf" console command. One record per refresh that
 * put pixels on the panel; written on the UI task, read under gfx_lock. The
 * records (24 KB) are in PSRAM: internal RAM before the scheduler starts is
 * about 70 KB, and an app whose Wi-Fi driver starts then (esp_hosted does) had
 * none left for the idle tasks.
 */
#define PERF_N 512
typedef struct {
    int64_t start_us, end_us;   /* LV_EVENT_REFR_START .. LV_EVENT_REFR_READY */
    uint32_t flush_us;          /* moving rendered chunks into the back buffer (all of it) */
    uint32_t commit_us;         /*   of which: writing the back buffer out of the CPU cache */
    uint16_t chunks;            /* flush calls */
    uint16_t cpu_chunks;        /*   of which rotated by the CPU */
    bool internal_bands;        /* rendered into internal-RAM draw buffers */
    uint32_t swap_us;           /* waiting for the frame boundary before writing the back buffer */
    uint32_t sync_us;           /* copying areas the back buffer lacks */
    uint32_t px;                /* pixels rendered */
    int32_t scroll_y;           /* scroll position of the object being scrolled, or INT32_MIN */
} perf_frame_t;
static perf_frame_t *s_perf;      /* PERF_N records, or NULL when PSRAM was short */
static uint32_t s_perf_count;   /* frames recorded since the last reset */
static perf_frame_t s_perf_cur;
static uint32_t s_perf_lock_max_us, s_perf_handler_max_us;

static inline uint32_t us_since(int64_t t0)
{
    return (uint32_t)(esp_timer_get_time() - t0);
}

static void perf_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
        memset(&s_perf_cur, 0, sizeof(s_perf_cur));
        s_perf_cur.start_us = esp_timer_get_time();
        s_perf_cur.internal_bands = s_bands_internal[0] != NULL;
        lv_obj_t *so = s_indev ? lv_indev_get_scroll_obj(s_indev) : NULL;
        s_perf_cur.scroll_y = so ? lv_obj_get_scroll_y(so) : INT32_MIN;
        return;
    }
    if (!s_perf_cur.px || !s_perf) {
        return;                 /* nothing was drawn, or nowhere to keep it */
    }
    s_perf_cur.end_us = esp_timer_get_time();
    s_perf[s_perf_count % PERF_N] = s_perf_cur;
    s_perf_count++;
}

/*
 * The panel only scans portrait. LVGL renders the landscape UI into a draw
 * buffer; each rendered area is rotated into the back frame buffer. When LVGL
 * has finished a refresh the back buffer is handed to the panel, which starts
 * scanning it at the next frame boundary. Nothing is ever drawn into a buffer
 * that is on screen, so the panel never shows a half-drawn frame.
 *
 * The frame buffers take turns, so the one about to be drawn lacks what the
 * refreshes since its own last turn drew into the others. Those areas are
 * remembered per buffer and copied across from the latest frame just before the
 * next refresh writes to it - except where that refresh redraws them completely
 * anyway, which while scrolling is all of them.
 */
#define MAX_AREAS 96
static lv_area_t s_drawn[MAX_AREAS];    /* native areas this refresh draws (its invalidated areas) */
static int s_ndrawn;
static lv_area_t s_stale[BOARD_FB_COUNT][MAX_AREAS];   /* native areas each buffer lacks */
static int s_nstale[BOARD_FB_COUNT];

static const lv_area_t FULL_SCREEN = {0, 0, BOARD_LCD_W - 1, BOARD_LCD_H - 1};

static void add_area(lv_area_t *list, int *n, const lv_area_t *a)
{
    for (int i = 0; i < *n; i++) {
        if (lv_area_is_in(a, &list[i], 0)) {
            return;                     /* already covered */
        }
    }
    if (*n < MAX_AREAS) {
        list[(*n)++] = *a;
    } else {
        list[0] = FULL_SCREEN;          /* too many to track: treat as everything */
        *n = 1;
    }
}

/* The parts of a outside hole (see vid_rect_minus): 0 to 4 of them. */
static int area_minus(const lv_area_t *a, const lv_area_t *hole, lv_area_t out[4])
{
    vid_rect_t ra = {a->x1, a->y1, a->x2, a->y2}, rh = {hole->x1, hole->y1, hole->x2, hole->y2}, p[4];
    int n = vid_rect_minus(&ra, &rh, p);
    for (int i = 0; i < n; i++) {
        out[i] = (lv_area_t){p[i].x1, p[i].y1, p[i].x2, p[i].y2};
    }
    return n;
}

/* LV_EVENT_RENDER_START: the areas this refresh will draw are now final. Drop the
 * stale areas they cover; the rest is copied before the first write (back_buffer_ready).
 * While the video window shows pictures nothing LVGL draws inside it is shown (flush_cb leaves
 * it out): areas wholly inside it are not rendered at all, areas that leave one rectangle
 * outside it are cut down to that, and the window is never anyone's stale area - every picture
 * fills it, and a buffer LVGL swaps gets the latest picture's (vid_lvgl_done). */
static void plan_sync_cb(lv_event_t *e)
{
    (void)e;
    vid_render_start();
    lv_area_t win;
    bool clip = vid_clip(&win);
    lv_area_t parts[4];
    if (clip) {
        for (uint32_t j = 0; j < s_disp->inv_p; j++) {
            if (s_disp->inv_area_joined[j]) {
                continue;
            }
            int n = area_minus(&s_disp->inv_areas[j], &win, parts);
            if (n == 0) {
                s_disp->inv_area_joined[j] = 1;     /* LVGL skips joined areas */
            } else if (n == 1) {
                s_disp->inv_areas[j] = parts[0];
            }
        }
    }
    int b = board_framebuffer_back_index();
    s_ndrawn = 0;
    for (uint32_t j = 0; j < s_disp->inv_p; j++) {
        if (!s_disp->inv_area_joined[j]) {
            int n = 1;
            parts[0] = s_disp->inv_areas[j];
            if (clip) {
                n = area_minus(&s_disp->inv_areas[j], &win, parts);
            }
            for (int i = 0; i < n; i++) {
                lv_display_rotate_area(s_disp, &parts[i]);
                add_area(s_drawn, &s_ndrawn, &parts[i]);
            }
        }
    }
    int k = 0;
    for (int i = 0; i < s_nstale[b]; i++) {
        bool redrawn = false;
        for (uint32_t j = 0; j < s_disp->inv_p && !redrawn; j++) {
            if (s_disp->inv_area_joined[j]) {
                continue;
            }
            lv_area_t a = s_disp->inv_areas[j];
            lv_display_rotate_area(s_disp, &a);
            redrawn = lv_area_is_in(&s_stale[b][i], &a, 0);
        }
        if (!redrawn) {
            s_stale[b][k++] = s_stale[b][i];
        }
    }
    s_nstale[b] = k;
}

/* Called before anything is written to the back buffer. */
static void back_buffer_ready(void)
{
    int64_t t0 = esp_timer_get_time();
    board_framebuffer_wait();           /* it may still be on the wire */
    int64_t t1 = esp_timer_get_time();
    s_perf_cur.swap_us += (uint32_t)(t1 - t0);
    int b = board_framebuffer_back_index();
    if (!s_nstale[b]) {
        return;
    }
    const uint16_t *front = board_framebuffer();
    uint16_t *back = board_framebuffer_back();
    board_framebuffer_invalidate_front();   /* read what the accelerator wrote, not stale cache lines */
    for (int i = 0; i < s_nstale[b]; i++) {
        const lv_area_t *r = &s_stale[b][i];
        size_t n = (size_t)(r->x2 - r->x1 + 1) * 2;
        for (int32_t y = r->y1; y <= r->y2; y++) {
            memcpy(back + (size_t)y * BOARD_LCD_W + r->x1, front + (size_t)y * BOARD_LCD_W + r->x1, n);
        }
        board_framebuffer_commit(r->y1, r->y2 + 1);
    }
    s_nstale[b] = 0;
    s_perf_cur.sync_us += us_since(t1);
}

static void put_wait(void);

void gfx_priv_back_ready(void)
{
    put_wait();
    back_buffer_ready();
}

/* A background copy has finished (interrupt context). */
static void put_done(void *arg)
{
    (void)arg;
    s_put_busy = false;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_put_sem, &woken);
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

/*
 * Wait for the copy in flight. A copy takes a few milliseconds. If its completion
 * never arrives - the accelerator's DIG-734 bug does that for some block shapes;
 * board_framebuffer_put() refuses the known ones - stop using it: the rest is
 * rotated in software and the whole screen is painted again after this refresh.
 */
static void put_wait(void)
{
    int64_t t0 = esp_timer_get_time();
    while (s_put_busy) {
        xSemaphoreTake(s_put_sem, pdMS_TO_TICKS(5));
        if (s_put_busy && esp_timer_get_time() - t0 > 200000) {
            ESP_LOGE(TAG, "frame buffer copy %dx%d rot %d to (%d,%d) did not complete; rotating in software from now on",
                     s_put_geom[0], s_put_geom[1], s_put_geom[2], s_put_geom[3], s_put_geom[4]);
            s_put_busy = false;
            s_ppa_failed = true;
            s_repaint = true;
        }
    }
    s_perf_cur.flush_us += us_since(t0);
}

/* LVGL wants the other draw buffer back. */
static void flush_wait_cb(lv_display_t *disp)
{
    put_wait();
    lv_display_flush_ready(disp);
}

/*
 * Copies `part` of a rendered chunk (`area`, w pixels wide, at px) into the back buffer: by the
 * accelerator when it takes the shape, else rotated by the CPU. With `may_leave` an accelerator
 * copy is left running (flush_wait_cb collects it) and true is returned.
 */
static bool put_part(const uint8_t *px, int32_t w, const lv_area_t *area, const lv_area_t *part,
                     lv_display_rotation_t rot, bool may_leave)
{
    lv_area_t dst = *part;
    lv_display_rotate_area(s_disp, &dst);
    int32_t sx = part->x1 - area->x1, sy = part->y1 - area->y1;
    int32_t pw = lv_area_get_width(part), ph = lv_area_get_height(part);
    s_put_busy = true;
    s_put_geom[0] = (int)pw, s_put_geom[1] = (int)ph, s_put_geom[2] = (int)rot, s_put_geom[3] = (int)dst.x1;
    s_put_geom[4] = (int)dst.y1;
    if (!s_ppa_failed &&
        board_framebuffer_put_part((const uint16_t *)px, w, sx, sy, pw, ph, rot, dst.x1, dst.y1, put_done, NULL)) {
        if (may_leave) {
            return true;
        }
        put_wait();
        return false;
    }
    s_put_busy = false;
    s_perf_cur.cpu_chunks++;
    const uint8_t *src = px + ((size_t)sy * (size_t)w + (size_t)sx) * 2;
    uint16_t *out = board_framebuffer_back() + (size_t)dst.y1 * BOARD_LCD_W + dst.x1;
    if (rot == LV_DISPLAY_ROTATION_0) {
        for (int32_t y = 0; y < ph; y++) {
            memcpy(out + (size_t)y * BOARD_LCD_W, src + (size_t)y * w * 2, (size_t)pw * 2);
        }
    } else {
        lv_draw_sw_rotate(src, out, pw, ph, w * 2, BOARD_LCD_W * 2, rot, LV_COLOR_FORMAT_RGB565);
    }
    int64_t tc = esp_timer_get_time();
    board_framebuffer_commit(dst.y1, dst.y2 + 1);
    s_perf_cur.commit_us += us_since(tc);
    return false;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    /* LVGL has collected the previous chunk's copy already (flush_wait_cb); make sure,
     * because the CPU must never write the frame buffer next to a copy in flight -
     * they share cache lines. */
    put_wait();
    back_buffer_ready();
    int64_t t0 = esp_timer_get_time();
    lv_display_rotation_t rot = lv_display_get_rotation(disp);
    int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
    s_perf_cur.chunks++;
    s_perf_cur.px += (uint32_t)(w * h);
    bool last = lv_display_flush_is_last(disp);

    /* The parts outside the video window, while it shows pictures (usually all of the chunk). */
    lv_area_t parts[4], win;
    int n = 1;
    parts[0] = *area;
    if (vid_clip(&win)) {
        n = area_minus(area, &win, parts);
    }
    /* Copied in the background while LVGL renders the next chunk into the other draw
     * buffer; flush_wait_cb() collects it. The last must be in place before the swap. */
    for (int i = 0; i < n; i++) {
        if (put_part(px, w, area, &parts[i], rot, i == n - 1 && !last && s_two_buffers)) {
            s_perf_cur.flush_us += us_since(t0);
            return;
        }
    }
    s_perf_cur.flush_us += us_since(t0);

    if (last) {
        /* Every other buffer now lacks what this refresh drew. Show this one from
         * the next frame boundary on - or, while the video window shows pictures, with
         * the next picture, which goes into this same buffer. */
        int b = board_framebuffer_back_index();
        for (int i = 0; i < BOARD_FB_COUNT; i++) {
            for (int j = 0; i != b && j < s_ndrawn; j++) {
                add_area(s_stale[i], &s_nstale[i], &s_drawn[j]);
            }
        }
        s_ndrawn = 0;
        if (!vid_lvgl_done()) {
            board_framebuffer_swap();
        }
    }
    lv_display_flush_ready(disp);
}

/* Logical (rotated) point -> the native panel coordinates LVGL expects from an indev. */
static void logical_to_native(int lx, int ly, int32_t *nx, int32_t *ny)
{
    switch (s_rot) {
    case 1: *nx = ly; *ny = BOARD_LCD_H - 1 - lx; break;
    case 2: *nx = BOARD_LCD_W - 1 - lx; *ny = BOARD_LCD_H - 1 - ly; break;
    case 3: *nx = BOARD_LCD_W - 1 - ly; *ny = lx; break;
    default: *nx = lx; *ny = ly; break;
    }
}

static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    if (s_inj.active) {
        /* LVGL's pointer is one finger: the first */
        int64_t t = esp_timer_get_time() - s_inj.start_us;
        int64_t total = s_inj.hold_us + s_inj.dur_us;
        int x, y;
        if (t >= total && s_inj.lv_down) {
            s_inj.active = false;
            inj_finger(0, total, &x, &y);
            data->state = LV_INDEV_STATE_RELEASED;
        } else {
            /* The first read is always a press, even when the UI task was busy for longer than
             * the whole gesture: a release with no press before it was a lost tap. */
            s_inj.lv_down = true;
            inj_finger(0, t < total ? t : total, &x, &y);
            data->state = LV_INDEV_STATE_PRESSED;
        }
        logical_to_native(x, y, &data->point.x, &data->point.y);
        return;
    }
    uint16_t x, y;
    if (board_touch_read(&x, &y)) {
        data->point.x = x;
        data->point.y = y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

int gfx_inject_points(gfx_pt_t *pts, int max)
{
    if (!s_inj.active) {
        return -1;
    }
    int64_t total = s_inj.hold_us + s_inj.dur_us;
    int64_t t = esp_timer_get_time() - s_inj.start_us;
    if (t >= total && s_inj.end_seen) {
        s_inj.active = false;           /* the release: no contact, once */
        return 0;
    }
    /* The reader sees every finger at its end point before the release, however slow it is:
     * the travel it adds up is the commanded one. */
    s_inj.seen_down = true;
    s_inj.end_seen = t >= total;
    int64_t te = t < total ? t : total;
    int n = 0;
    for (int i = 0; i < s_inj.nf && n < max; i++) {
        if (s_inj.up_us[i] > 0 && s_inj.up_us[i] < te) {
            continue;           /* lifted: the others close up, as the touch controller's list does */
        }
        int x, y;
        int32_t nx, ny;
        inj_finger(i, te, &x, &y);
        logical_to_native(x, y, &nx, &ny);
        pts[n++] = (gfx_pt_t){.x = (uint16_t)nx, .y = (uint16_t)ny};
    }
    return n;
}

void gfx_inject_cancel(void)
{
    s_inj.active = false;
}

void gfx_inject_play(const gfx_finger_t *f, int n, int hold_ms, int move_ms, bool wait)
{
    if (!gfx_ready() || n < 1) {
        return;                 /* nothing would ever consume it */
    }
    s_inj.active = false;
    s_inj.nf = n > 2 ? 2 : n;
    for (int i = 0; i < s_inj.nf; i++) {
        s_inj.x0[i] = f[i].x0;
        s_inj.y0[i] = f[i].y0;
        s_inj.x1[i] = f[i].x1;
        s_inj.y1[i] = f[i].y1;
        s_inj.up_us[i] = (int64_t)f[i].up_ms * 1000;
    }
    s_inj.hold_us = (int64_t)hold_ms * 1000;
    s_inj.dur_us = (int64_t)move_ms * 1000;
    s_inj.start_us = esp_timer_get_time();
    s_inj.seen_down = s_inj.end_seen = s_inj.lv_down = false;
    s_inj.active = true;
    if (!wait) {
        return;
    }
    /* The reader ends the gesture; never wait for it longer than the gesture plus a margin. */
    int64_t deadline = esp_timer_get_time() + ((int64_t)hold_ms + move_ms + 2000) * 1000;
    while (s_inj.active && esp_timer_get_time() < deadline) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_inj.active = false;
    vTaskDelay(pdMS_TO_TICKS(60));      /* let the release be processed */
}

/* An injected drag rests this long where it lands before it moves, as a real finger does. The
 * KVM's local view polls touch every ~30 ms (longer while it decodes a frame): a move that starts
 * at once had up to 15 px of its travel done before the view first saw the finger. */
#define INJ_REST_MS 80

void gfx_inject_start(int x0, int y0, int x1, int y1, int ms)
{
    gfx_finger_t f = {x0, y0, x1, y1, 0};
    gfx_inject_play(&f, 1, INJ_REST_MS, ms, false);
}

void gfx_inject_drag(int x0, int y0, int x1, int y1, int ms)
{
    gfx_finger_t f = {x0, y0, x1, y1, 0};
    gfx_inject_play(&f, 1, INJ_REST_MS, ms, true);
}

void gfx_inject_tap(int x, int y, int ms)
{
    gfx_inject_drag(x, y, x, y, ms);
}

void gfx_set_rotation(int quarter_turns)
{
    s_rot = quarter_turns & 3;
    if (!s_disp) {
        return;                 /* kept for when the display starts */
    }
    gfx_lock();
    lv_display_set_rotation(s_disp, (lv_display_rotation_t)s_rot);
    gfx_unlock();
}

/*
 * How long after the last frame with an active scroll object the screen is still treated
 * as "in motion": long enough to cover the fling's momentum tail and the snap-back. Both
 * the full-redraw decision (ui_task) and the internal-band draw buffers (bands_update)
 * use it, so the fast draw buffers stay in place for exactly as long as the full redraws
 * need them.
 */
#define SCROLL_SETTLE_US 400000

static volatile bool s_live;            /* gfx_live_view(): an image is redrawn every frame */

void gfx_live_view(bool on)
{
    s_live = on;
}

/* Between refreshes, on the UI task: internal bands while scrolling or showing a live picture,
 * PSRAM otherwise. */
static void bands_update(void)
{
    bool scrolling = s_indev && lv_indev_get_scroll_obj(s_indev);
    int64_t now = esp_timer_get_time();
    if (scrolling) {
        s_scroll_seen_us = now;
    }
    if (scrolling || s_live) {
        if (BAND_LINES_INTERNAL > 0 && !s_bands_internal[0] && !s_scroll_tried && s_two_buffers) {
            s_scroll_tried = true;          /* once per scroll or live view: memory will not appear mid-gesture */
            size_t n = (size_t)GFX_W * BAND_LINES_INTERNAL * 2;
            void *a = heap_caps_aligned_alloc(64, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
            void *b = a ? heap_caps_aligned_alloc(64, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) : NULL;
            if (b) {
                s_bands_internal[0] = a;
                s_bands_internal[1] = b;
                lv_display_set_buffers(s_disp, a, b, n, LV_DISPLAY_RENDER_MODE_PARTIAL);
            } else {
                heap_caps_free(a);
            }
        }
    } else if (now - s_scroll_seen_us > SCROLL_SETTLE_US) {
        s_scroll_tried = false;
        if (s_bands_internal[0]) {
            lv_display_set_buffers(s_disp, s_bands_psram[0], s_bands_psram[1], (size_t)GFX_W * BAND_LINES_PSRAM * 2,
                                   LV_DISPLAY_RENDER_MODE_PARTIAL);
            heap_caps_free(s_bands_internal[0]);
            heap_caps_free(s_bands_internal[1]);
            s_bands_internal[0] = s_bands_internal[1] = NULL;
        }
    }
}

/*
 * While the screen is in motion - a drag, and the fling that follows it - redraw the
 * whole screen every frame instead of only the invalidated areas.
 *
 * The partial-refresh path reconstructs the parts of a frame buffer a refresh did not
 * draw by copying them from the latest frame buffer (back_buffer_ready). In steady
 * state each frame changes about the same region and that copy is tiny. But at the
 * start and end of a fling a few frames change large, different regions, so each of the
 * three buffers is missing a large, different area; the per-buffer copy then spikes to
 * tens of milliseconds (measured 40+ ms on frames that drew almost nothing) and can
 * momentarily present a buffer stitched from two scroll positions - seen as a flicker or
 * a black flash in the motion. Drawing the whole screen keeps every buffer complete and
 * self-contained, so there is nothing to reconstruct and nothing to spike on. The extra
 * render cost (full screen instead of ~83%) is a few ms a frame and only while moving.
 *
 * The window outlasts the last frame the input device reported a scroll object by this
 * much, to cover the momentum tail and the snap-back after the finger is up (SCROLL_SETTLE_US).
 */
static volatile bool s_paused;           /* gfx_pause(): someone else owns the panel */

void gfx_pause(bool pause)
{
    gfx_lock();
    vid_pause(pause);
    s_paused = pause;
    if (!pause) {
        /* Whatever was drawn meanwhile is in none of LVGL's books: paint everything. */
        for (int i = 0; i < BOARD_FB_COUNT; i++) {
            s_nstale[i] = 0;
        }
        s_repaint = true;
        gfx_kbd_flush();                /* keys pressed meanwhile were not meant for the UI */
    }
    gfx_unlock();
}

bool gfx_paused(void)
{
    return s_paused;
}

lv_display_t *gfx_display(void)
{
    return s_disp;
}

static void ui_task(void *arg)
{
    (void)arg;
    while (1) {
        int64_t t0 = esp_timer_get_time();
        gfx_lock();
        if (s_paused) {
            gfx_unlock();
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        vid_ui_tick();
        int64_t t1 = esp_timer_get_time();
        int64_t now = t1;
        if (s_indev && lv_indev_get_scroll_obj(s_indev)) {
            s_scroll_seen_us = now;
        }
        bool motion = (uint64_t)(now - s_scroll_seen_us) < SCROLL_SETTLE_US;
        if (motion || s_repaint) {
            s_repaint = false;
            lv_obj_invalidate(lv_screen_active());
            lv_obj_invalidate(lv_layer_top());
        }
        uint32_t wait = lv_timer_handler();
        bands_update();
        if (motion) {
            wait = 0;
        }
        uint32_t busy = us_since(t1);
        gfx_unlock();
        if ((uint32_t)(t1 - t0) > s_perf_lock_max_us) {
            s_perf_lock_max_us = (uint32_t)(t1 - t0);
        }
        if (busy > s_perf_handler_max_us) {
            s_perf_handler_max_us = busy;
        }
        if (wait > 20) {
            wait = 20;
        }
        if (wait < 2) {
            wait = 2;
        }
        vTaskDelay(pdMS_TO_TICKS(wait));
    }
}

/* ------------------------------------------------------------ perf command */

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* Microseconds as "ms.t" (tenths). */
#define MS(us) (unsigned)((us) / 1000), (unsigned)((us) / 100 % 10)

static void perf_summary(perf_frame_t *f, int n)
{
    if (n == 0) {
        console_ok("perf no frames since reset");
        return;
    }
    /* While something scrolls, judge only those frames: idle ticks of the clock
     * before or after the gesture say nothing about smoothness. */
    int all = n, scrolling = 0;
    for (int i = 0; i < n; i++) {
        scrolling += f[i].scroll_y != INT32_MIN;
    }
    if (scrolling >= 2) {
        int k = 0;
        for (int i = 0; i < n; i++) {
            if (f[i].scroll_y != INT32_MIN) {
                f[k++] = f[i];
            }
        }
        n = k;
    }
    uint32_t *iv = malloc(sizeof(uint32_t) * (size_t)n);
    if (!iv) {
        console_err("no memory");
        return;
    }
    int niv = 0, gaps = 0;
    uint64_t sum_iv = 0, sum_tot = 0, sum_fl = 0, sum_cm = 0, sum_sw = 0, sum_sy = 0, sum_px = 0, sum_ch = 0, sum_cpu = 0;
    uint32_t max_tot = 0, max_fl = 0, max_cm = 0, max_sw = 0, max_sy = 0, max_rn = 0;
    uint64_t sum_rn = 0;
    int steps = 0, still = 0, internal = 0;
    uint64_t sum_step = 0;
    uint32_t max_step = 0;
    for (int i = 0; i < n; i++) {
        uint32_t tot = (uint32_t)(f[i].end_us - f[i].start_us);
        uint32_t rn = tot - f[i].flush_us - f[i].swap_us - f[i].sync_us;
        sum_tot += tot;
        sum_fl += f[i].flush_us;
        sum_cm += f[i].commit_us;
        sum_ch += f[i].chunks;
        sum_cpu += f[i].cpu_chunks;
        internal += f[i].internal_bands;
        sum_sw += f[i].swap_us;
        sum_sy += f[i].sync_us;
        sum_rn += rn;
        sum_px += f[i].px;
        max_tot = tot > max_tot ? tot : max_tot;
        max_fl = f[i].flush_us > max_fl ? f[i].flush_us : max_fl;
        max_cm = f[i].commit_us > max_cm ? f[i].commit_us : max_cm;
        max_sw = f[i].swap_us > max_sw ? f[i].swap_us : max_sw;
        max_sy = f[i].sync_us > max_sy ? f[i].sync_us : max_sy;
        max_rn = rn > max_rn ? rn : max_rn;
        if (i == 0) {
            continue;
        }
        uint32_t d = (uint32_t)(f[i].end_us - f[i - 1].end_us);
        if (d > 500000) {
            gaps++;             /* idle between gestures, not a slow frame */
        } else {
            iv[niv++] = d;
            sum_iv += d;
        }
        if (f[i].scroll_y != INT32_MIN && f[i - 1].scroll_y != INT32_MIN) {
            uint32_t st = (uint32_t)abs(f[i].scroll_y - f[i - 1].scroll_y);
            steps++;
            sum_step += st;
            still += st == 0;
            max_step = st > max_step ? st : max_step;
        }
    }
    uint32_t span = (uint32_t)(f[n - 1].end_us - f[0].end_us);
    console_line("frames %d of %d (%s) over %u.%u ms", n, all, n == all ? "all" : "while scrolling", MS(span));
    if (niv) {
        qsort(iv, (size_t)niv, sizeof(uint32_t), cmp_u32);
        console_line("interval_ms mean %u.%u p50 %u.%u p90 %u.%u max %u.%u fps %u (idle gaps skipped %d)",
                     MS(sum_iv / niv), MS(iv[niv / 2]), MS(iv[niv * 9 / 10]), MS(iv[niv - 1]),
                     (unsigned)(1000000ull * niv / (sum_iv ? sum_iv : 1)), gaps);
    }
    console_line("frame_ms mean %u.%u max %u.%u", MS(sum_tot / n), MS(max_tot));
    console_line("render_ms mean %u.%u max %u.%u", MS(sum_rn / n), MS(max_rn));
    console_line("flush_ms mean %u.%u max %u.%u (cache commit mean %u.%u max %u.%u) chunks %u.%u cpu %u.%u%s",
                 MS(sum_fl / n), MS(max_fl), MS(sum_cm / n), MS(max_cm), (unsigned)(sum_ch / n),
                 (unsigned)(sum_ch * 10 / n % 10), (unsigned)(sum_cpu / n), (unsigned)(sum_cpu * 10 / n % 10),
                 s_ppa_failed ? " (accelerator stopped answering)" : "");
    console_line("swap_ms mean %u.%u max %u.%u", MS(sum_sw / n), MS(max_sw));
    console_line("sync_ms mean %u.%u max %u.%u", MS(sum_sy / n), MS(max_sy));
    console_line("draw_buffers internal %d of %d frames", internal, n);
    console_line("px_per_frame %u (%u%% of screen)", (unsigned)(sum_px / n),
                 (unsigned)(sum_px * 100 / n / (GFX_W * GFX_H)));
    if (steps) {
        console_line("scroll_steps %d mean_px %u.%u max_px %u still %d", steps, (unsigned)(sum_step / steps),
                     (unsigned)(sum_step * 10 / steps % 10), (unsigned)max_step, still);
    }
    console_line("ui_task lock_wait_max_ms %u.%u handler_max_ms %u.%u", MS(s_perf_lock_max_us),
                 MS(s_perf_handler_max_us));
    console_line("internal_ram free %u lowest %u largest_dma_block %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    free(iv);
    console_ok("perf");
}

/*
 * perf             statistics for the refreshes since the last reset
 * perf reset       start a new measurement
 * perf frames      one line per refresh: end time, interval, phases, chunks, pixels, scroll position
 *
 * While a scroll is in progress only the frames that moved it are summarised.
 */
static void cmd_perf(int argc, char **argv)
{
    gfx_lock();
    if (argc > 1 && !strcmp(argv[1], "reset")) {
        s_perf_count = 0;
        s_perf_lock_max_us = s_perf_handler_max_us = 0;
        gfx_unlock();
        console_ok("perf reset");
        return;
    }
    int n = s_perf_count < PERF_N ? (int)s_perf_count : PERF_N;
    perf_frame_t *f = malloc(sizeof(perf_frame_t) * (size_t)(n ? n : 1));
    if (!f) {
        gfx_unlock();
        console_err("no memory");
        return;
    }
    uint32_t first = s_perf_count - (uint32_t)n;
    for (int i = 0; i < n; i++) {
        f[i] = s_perf[(first + (uint32_t)i) % PERF_N];
    }
    gfx_unlock();
    if (argc > 1 && !strcmp(argv[1], "frames")) {
        for (int i = 0; i < n; i++) {
            uint32_t tot = (uint32_t)(f[i].end_us - f[i].start_us);
            console_line("%u %u %u %u %u %u %u %u %u %ld", (unsigned)((f[i].end_us - f[0].end_us) / 100),
                         (unsigned)(i ? (f[i].end_us - f[i - 1].end_us) / 100 : 0), (unsigned)(tot / 100),
                         (unsigned)(f[i].flush_us / 100), (unsigned)(f[i].commit_us / 100), (unsigned)(f[i].swap_us / 100),
                         (unsigned)(f[i].sync_us / 100), (unsigned)f[i].chunks, (unsigned)f[i].px, (long)f[i].scroll_y);
        }
        free(f);
        console_ok("frames %d (t dt frame flush commit swap sync in 0.1 ms; chunks; px; scroll_y)", n);
        return;
    }
    perf_summary(f, n);
    free(f);
}

esp_err_t gfx_init(void)
{
    if (!board_display_ready()) {
        ESP_LOGE(TAG, "gfx_init() before board_display_init() (or it failed): not starting the UI");
        return ESP_ERR_INVALID_STATE;
    }
    gfx_early_init();
    lv_init();
    lv_tick_set_cb(tick_cb);

    s_disp = lv_display_create(BOARD_LCD_W, BOARD_LCD_H);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    size_t buf_size = (size_t)GFX_W * BAND_LINES_PSRAM * 2;
    s_bands_psram[0] = heap_caps_aligned_alloc(64, buf_size, MALLOC_CAP_SPIRAM);
    s_bands_psram[1] = heap_caps_aligned_alloc(64, buf_size, MALLOC_CAP_SPIRAM);
    if (!s_bands_psram[0]) {
        ESP_LOGE(TAG, "no memory for the draw buffer");
        return ESP_ERR_NO_MEM;
    }
    s_two_buffers = s_bands_psram[1] != NULL;
    s_put_sem = xSemaphoreCreateBinary();
    lv_display_set_buffers(s_disp, s_bands_psram[0], s_bands_psram[1], buf_size, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_wait_cb(s_disp, flush_wait_cb);
    lv_display_set_flush_cb(s_disp, flush_cb);
    lv_display_add_event_cb(s_disp, plan_sync_cb, LV_EVENT_RENDER_START, NULL);
    s_perf = heap_caps_calloc(PERF_N, sizeof(perf_frame_t), MALLOC_CAP_SPIRAM);
    lv_display_add_event_cb(s_disp, perf_event_cb, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(s_disp, perf_event_cb, LV_EVENT_REFR_READY, NULL);
    lv_display_set_rotation(s_disp, (lv_display_rotation_t)s_rot);
#if CONFIG_SAPP_GFX_THEME
    /* Before the UI task draws and before any app builds a screen: lv_display_create() made the
     * default screen with LVGL's light theme, and gfx_theme_apply() restyles it. */
    gfx_theme_apply(s_disp);
#endif

    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_indev, touch_cb);
    lv_indev_set_display(s_indev, s_disp);

    console_register("perf", "perf [reset|frames]: display refresh timing", cmd_perf);
    gfx_kbd_init(s_disp);

    /* Pinned to core 0, where it ended up unpinned: gfx_init() runs there, and ESP-IDF ties a task to the core on
     * which it first uses floating point. Known to apps now, so that they can keep their heavy tasks off it
     * (issue 161). Not core 1: the UI there made other Tab5 firmware visibly less smooth. */
    s_ui_running = xTaskCreatePinnedToCore(ui_task, "ui", 16384, NULL, 5, NULL, 0) == pdPASS;
    return s_ui_running ? ESP_OK : ESP_ERR_NO_MEM;
}

/* ------------------------------------------------------------ LVGL's heap */

/*
 * LVGL allocates every object, style and label text separately, mostly well under
 * the 4 KiB below which the C library's malloc stays in internal RAM. A catalog
 * list of a hundred entries took 120 KiB of it - more than an install from that
 * list could then find for its SD/flash buffer. LVGL gets PSRAM instead; it is
 * read through the cache while rendering, at no measurable cost.
 */
#if LV_USE_STDLIB_MALLOC == LV_STDLIB_CUSTOM
void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    (void)mem;
    (void)bytes;
    return NULL;
}
void lv_mem_remove_pool(lv_mem_pool_t pool) { (void)pool; }

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(size);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *q = heap_caps_realloc(p, new_size, MALLOC_CAP_SPIRAM);
    return q ? q : realloc(p, new_size);
}

void lv_free_core(void *p) { free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t *mon) { (void)mon; }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
#endif
