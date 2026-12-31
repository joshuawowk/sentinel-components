/*
 * The video window (gfx.h, "Video window"): pictures scaled, turned and colour-converted by the
 * pixel-processing accelerator (PPA) straight into the back frame buffer, while LVGL draws
 * everything else.
 *
 * How it shares the frame buffers with LVGL (gfx.c):
 *   - While the window shows pictures ("live") LVGL renders nothing inside it and copies nothing
 *     of it (plan_sync_cb, flush_cb). The window is never a stale area: a picture fills all of it.
 *   - Every swap leaves the latest picture in the window. A picture goes into the back buffer
 *     (after the areas LVGL drew in the other buffers are copied in, as for any refresh) and is
 *     swapped at once. A refresh of LVGL's does not swap: the buffer waits for the next picture,
 *     which goes into the same buffer and takes LVGL's changes with it. When no picture comes
 *     within PENDING_US the window is copied in from the front buffer and the buffer swapped.
 *   - Letterbox bars are filled once per buffer and geometry (buf_key).
 *   - When the window stops showing pictures its place is invalidated, so LVGL draws it again
 *     in every buffer (by its usual stale-area copies).
 * All of this runs under gfx_lock: LVGL refreshes run whole under it on the UI task.
 */
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/ppa.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl_private.h"           /* the display's previous screen during a screen change */
#include "board.h"
#include "sapp_console.h"
#include "gfx.h"
#include "gfx_lock.h"
#include "gfx_priv.h"
#include "vid_geom.h"

static const char *TAG = "gfx_video";

#define FB_BYTES ((uint32_t)BOARD_LCD_W * BOARD_LCD_H * 2)
#define PENDING_US 80000        /* LVGL's changes wait this long for a picture to go out with */
#define REGROW_US 500000        /* rows a full-screen header gave back wait this long for a picture */
#define PPA_TIMEOUT_MS 500

typedef struct {
    int rot;
    lv_area_t win_n, out_n;     /* native: the window and where the picture lands */
} vid_key_t;

typedef struct {
    uint32_t frames, errors, covered, bad, fills, copies, deferred, merged;
    uint64_t blit_us, show_us;
    uint32_t blit_max, show_max;
    int64_t first_us, last_us;
} vid_stats_t;

static struct {
    bool open, live, broken, repaint, pending;
    lv_area_t app;              /* logical: the window as opened */
    lv_area_t win;              /* logical: the part that shows pictures, below a full-screen header's rows */
    int32_t header_h;           /* rows at the top of the screen left to LVGL: the larger of the next two */
    int32_t bar_h;              /* ... a full-screen header covers (vid_header) */
    int32_t top_h;              /* ... an indicator on the system layer asks for (gfx_video_top_rows) */
    lv_obj_t *screen;           /* the screen when opened: another one loaded steps the window aside */
    int64_t pending_us;         /* when an LVGL refresh started waiting for a picture */
    bool regrow;                /* the header gave rows back and no picture has filled them yet */
    int64_t regrow_us;
    vid_key_t key[BOARD_FB_COUNT];
    bool key_ok[BOARD_FB_COUNT];
    vid_key_t cur;              /* the latest picture's: what the front buffer's window holds */
    ppa_client_handle_t srm, fill;
    SemaphoreHandle_t done;
    vid_stats_t st;
    vid_fit_t fit;              /* the last picture's geometry, for the console */
    gfx_video_fmt_t fmt;
    int pic_w, pic_h;
} s_vid;

/* ------------------------------------------------------------ accelerator */

static bool on_ppa_done(ppa_client_handle_t client, ppa_event_data_t *event, void *user)
{
    (void)client;
    (void)event;
    (void)user;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_vid.done, &woken);
    return woken == pdTRUE;
}

static esp_err_t hw_init(void)
{
    if (s_vid.done) {
        return ESP_OK;
    }
    SemaphoreHandle_t sem = xSemaphoreCreateBinary();
    if (!sem) {
        return ESP_ERR_NO_MEM;
    }
    ppa_event_callbacks_t cbs = {.on_trans_done = on_ppa_done};
    ppa_client_config_t srm = {.oper_type = PPA_OPERATION_SRM};
    ppa_client_config_t fill = {.oper_type = PPA_OPERATION_FILL};
    esp_err_t err = ppa_register_client(&srm, &s_vid.srm);
    if (err == ESP_OK) {
        err = ppa_client_register_event_callbacks(s_vid.srm, &cbs);
    }
    if (err == ESP_OK && ppa_register_client(&fill, &s_vid.fill) == ESP_OK &&
        ppa_client_register_event_callbacks(s_vid.fill, &cbs) != ESP_OK) {
        ppa_unregister_client(s_vid.fill);
        s_vid.fill = NULL;          /* bars are then filled by the CPU */
    }
    if (err != ESP_OK) {
        if (s_vid.srm) {
            ppa_unregister_client(s_vid.srm);
            s_vid.srm = NULL;
        }
        vSemaphoreDelete(sem);
        ESP_LOGE(TAG, "accelerator: %s", esp_err_to_name(err));
        return err;
    }
    s_vid.done = sem;
    return ESP_OK;
}

/* Waits for the transaction just started. A completion that never comes is the DIG-734 stall
 * (vid_ppa_safe keeps the shapes we know away from it): the window is switched off for good. */
static esp_err_t ppa_wait(esp_err_t started)
{
    if (started != ESP_OK) {
        return started;
    }
    if (xSemaphoreTake(s_vid.done, pdMS_TO_TICKS(PPA_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "accelerator did not finish in %d ms; video window off", PPA_TIMEOUT_MS);
        s_vid.broken = true;
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

static int32_t aw(const lv_area_t *a) { return lv_area_get_width(a); }
static int32_t ah(const lv_area_t *a) { return lv_area_get_height(a); }

/* Black over native rectangle n of the back buffer. */
static esp_err_t fill_black(const lv_area_t *n)
{
    if (s_vid.fill) {
        xSemaphoreTake(s_vid.done, 0);
        ppa_fill_oper_config_t op = {
            .out = {.buffer = board_framebuffer_back(), .buffer_size = FB_BYTES, .pic_w = BOARD_LCD_W,
                    .pic_h = BOARD_LCD_H, .block_offset_x = (uint32_t)n->x1, .block_offset_y = (uint32_t)n->y1,
                    .fill_cm = PPA_FILL_COLOR_MODE_RGB565},
            .fill_block_w = (uint32_t)aw(n),
            .fill_block_h = (uint32_t)ah(n),
            .fill_argb_color = {.val = 0xFF000000},
            .mode = PPA_TRANS_MODE_NON_BLOCKING,
            .user_data = (void *)1,
        };
        esp_err_t err = ppa_wait(ppa_do_fill(s_vid.fill, &op));
        if (err != ESP_ERR_INVALID_ARG) {
            return err;
        }
    }
    uint16_t *fb = board_framebuffer_back();
    for (int32_t y = n->y1; y <= n->y2; y++) {
        memset(fb + (size_t)y * BOARD_LCD_W + n->x1, 0, (size_t)aw(n) * 2);
    }
    board_framebuffer_commit(n->y1, n->y2 + 1);
    return ESP_OK;
}

/* The window (native n) from the front buffer into the back buffer. */
static esp_err_t copy_from_front(const lv_area_t *n)
{
    if (vid_ppa_safe(aw(n), ah(n), 16)) {
        xSemaphoreTake(s_vid.done, 0);
        ppa_srm_oper_config_t op = {
            .in = {.buffer = board_framebuffer(), .pic_w = BOARD_LCD_W, .pic_h = BOARD_LCD_H,
                   .block_w = (uint32_t)aw(n), .block_h = (uint32_t)ah(n), .block_offset_x = (uint32_t)n->x1,
                   .block_offset_y = (uint32_t)n->y1, .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
            .out = {.buffer = board_framebuffer_back(), .buffer_size = FB_BYTES, .pic_w = BOARD_LCD_W,
                    .pic_h = BOARD_LCD_H, .block_offset_x = (uint32_t)n->x1, .block_offset_y = (uint32_t)n->y1,
                    .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
            .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
            .scale_x = 1.0f,
            .scale_y = 1.0f,
            .mode = PPA_TRANS_MODE_NON_BLOCKING,
            .user_data = (void *)1,
        };
        return ppa_wait(ppa_do_scale_rotate_mirror(s_vid.srm, &op));
    }
    board_framebuffer_invalidate_front();
    const uint16_t *front = board_framebuffer();
    uint16_t *back = board_framebuffer_back();
    for (int32_t y = n->y1; y <= n->y2; y++) {
        memcpy(back + (size_t)y * BOARD_LCD_W + n->x1, front + (size_t)y * BOARD_LCD_W + n->x1, (size_t)aw(n) * 2);
    }
    board_framebuffer_commit(n->y1, n->y2 + 1);
    return ESP_OK;
}

static esp_err_t blit(const gfx_video_pic_t *p, int stride, const vid_fit_t *f, const lv_area_t *out_n, int rot)
{
    static const ppa_srm_color_mode_t CM[] = {PPA_SRM_COLOR_MODE_RGB565, PPA_SRM_COLOR_MODE_RGB888,
                                              PPA_SRM_COLOR_MODE_YUV420};
    xSemaphoreTake(s_vid.done, 0);
    ppa_srm_oper_config_t op = {
        .in = {.buffer = p->data, .pic_w = (uint32_t)stride, .pic_h = (uint32_t)(f->in_y + f->in_h),
               .block_w = (uint32_t)f->in_w, .block_h = (uint32_t)f->in_h, .block_offset_x = (uint32_t)f->in_x,
               .block_offset_y = (uint32_t)f->in_y, .srm_cm = CM[p->fmt],
               .yuv_range = (p->flags & GFX_VIDEO_FULL_RANGE) ? PPA_COLOR_RANGE_FULL : PPA_COLOR_RANGE_LIMIT,
               .yuv_std = (p->flags & GFX_VIDEO_BT709) ? PPA_COLOR_CONV_STD_RGB_YUV_BT709
                                                        : PPA_COLOR_CONV_STD_RGB_YUV_BT601},
        .out = {.buffer = board_framebuffer_back(), .buffer_size = FB_BYTES, .pic_w = BOARD_LCD_W,
                .pic_h = BOARD_LCD_H, .block_offset_x = (uint32_t)out_n->x1, .block_offset_y = (uint32_t)out_n->y1,
                .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .rotation_angle = (ppa_srm_rotation_angle_t)(rot & 3),     /* both count counter-clockwise */
        .scale_x = (float)f->k / 16.0f,
        .scale_y = (float)f->k / 16.0f,
        .mode = PPA_TRANS_MODE_NON_BLOCKING,
        .user_data = (void *)1,
    };
    return ppa_wait(ppa_do_scale_rotate_mirror(s_vid.srm, &op));
}

/* ------------------------------------------------------------ state */

/* The window as shown: the app's, less the rows left to LVGL at its top (vid_header, gfx_video_top_rows),
 * unless that leaves too little of it (then the header covers it and the window steps aside). */
static void set_win(void)
{
    s_vid.win = s_vid.app;
    if (s_vid.header_h > s_vid.win.y1 && s_vid.app.y2 - s_vid.header_h + 1 >= 16) {
        s_vid.win.y1 = s_vid.header_h;
    }
}

/* Something LVGL draws over the window, or the screen it was opened on is not the one shown. */
static bool covered(void)
{
    lv_display_t *d = gfx_display();
    if (!d || lv_screen_active() != s_vid.screen || d->prev_scr) {
        return true;
    }
    lv_obj_t *top = lv_layer_top();
    if (lv_obj_get_style_bg_opa(top, LV_PART_MAIN) > LV_OPA_TRANSP) {
        return true;                /* a modal dimming of the whole screen */
    }
    uint32_t n = lv_obj_get_child_count(top);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(top, (int32_t)i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        lv_area_t a;
        lv_obj_get_coords(c, &a);
        int32_t ext = lv_obj_get_ext_draw_size(c);  /* shadows and outlines */
        lv_area_increase(&a, ext, ext);
        if (lv_area_is_on(&a, &s_vid.win)) {
            return true;
        }
    }
    return false;
}

static void stop_showing(void)
{
    if (!s_vid.live) {
        return;
    }
    s_vid.live = false;
    s_vid.repaint = true;           /* vid_ui_tick() */
    memset(s_vid.key_ok, 0, sizeof(s_vid.key_ok));
}

static void set_top(void)
{
    int32_t rows = s_vid.bar_h > s_vid.top_h ? s_vid.bar_h : s_vid.top_h;
    if (rows == s_vid.header_h) {
        return;
    }
    lv_area_t old = s_vid.win;
    s_vid.header_h = rows;
    set_win();
    if (!memcmp(&old, &s_vid.win, sizeof(old))) {
        return;
    }
    /* Every buffer's picture has the old shape: the next picture fills the window again. Rows that
     * leave the window are LVGL's from the next refresh on (the header is drawn there); rows that join
     * it get the next picture, or LVGL's repaint if none comes first (vid_ui_tick). */
    memset(s_vid.key_ok, 0, sizeof(s_vid.key_ok));
    if (s_vid.live && old.y1 < s_vid.win.y1) {
        lv_area_t band = {old.x1, old.y1, old.x2, s_vid.win.y1 - 1};
        lv_obj_invalidate_area(lv_screen_active(), &band);
    }
    s_vid.regrow = s_vid.live && s_vid.win.y1 < old.y1;
    s_vid.regrow_us = esp_timer_get_time();
}

void vid_header(int32_t rows)
{
    s_vid.bar_h = rows;
    set_top();
}

bool gfx_video_top_rows(int32_t rows)
{
    s_vid.top_h = rows;
    set_top();
    return s_vid.live && rows > s_vid.bar_h && s_vid.app.y1 < rows && s_vid.win.y1 == rows;
}

bool vid_clip(lv_area_t *win)
{
    if (!s_vid.live) {
        return false;
    }
    *win = s_vid.win;
    return true;
}

void vid_render_start(void)
{
    if (s_vid.live && covered()) {
        stop_showing();
        s_vid.st.covered++;
    }
}

bool vid_lvgl_done(void)
{
    if (!s_vid.live) {
        s_vid.pending = false;
        return false;
    }
    if (!s_vid.pending) {
        s_vid.pending = true;
        s_vid.pending_us = esp_timer_get_time();
        s_vid.st.deferred++;
    }
    return true;
}

void vid_ui_tick(void)
{
    if (s_vid.repaint) {
        s_vid.repaint = false;
        lv_obj_invalidate_area(lv_screen_active(), &s_vid.win);
    }
    if (s_vid.regrow && s_vid.live && esp_timer_get_time() - s_vid.regrow_us > REGROW_US) {
        /* The rows a full-screen header gave back still hold it (no picture came): LVGL repaints the
         * window, and the next picture takes it back. */
        s_vid.regrow = false;
        s_vid.st.covered++;
        stop_showing();
        return;
    }
    if (s_vid.pending && s_vid.live && esp_timer_get_time() - s_vid.pending_us > PENDING_US) {
        /* No picture came to take LVGL's changes out: put the latest picture in and show it. Since a
         * full-screen header changed the window's shape (vid_header), only the rows both shapes share hold
         * a picture in the front buffer: copy those, and the next picture fills the rest. */
        lv_area_t n = s_vid.win;
        lv_display_rotate_area(gfx_display(), &n);
        bool same = !memcmp(&n, &s_vid.cur.win_n, sizeof(n));
        if (!same && !lv_area_intersect(&n, &n, &s_vid.cur.win_n)) {
            s_vid.st.covered++;
            stop_showing();
            return;
        }
        gfx_priv_back_ready();
        int b = board_framebuffer_back_index();
        if (copy_from_front(&n) == ESP_OK) {
            s_vid.key[b] = s_vid.cur;
            s_vid.key_ok[b] = same;
        } else {
            stop_showing();         /* LVGL repaints the window in this buffer before it swaps */
            return;
        }
        board_framebuffer_swap();
        s_vid.pending = false;
        s_vid.st.copies++;
    }
}

void vid_pause(bool pause)
{
    if (pause) {
        stop_showing();
        s_vid.pending = false;      /* whoever owns the panel now swaps as it draws */
    }
}

/* ------------------------------------------------------------ public */

esp_err_t gfx_video_open(int x, int y, int w, int h)
{
    lv_display_t *d = gfx_display();
    if (!gfx_ready() || !d) {
        return ESP_ERR_INVALID_STATE;
    }
    gfx_lock();
    esp_err_t err = ESP_ERR_INVALID_ARG;
    int32_t hr = lv_display_get_horizontal_resolution(d), vr = lv_display_get_vertical_resolution(d);
    if (x >= 0 && y >= 0 && w >= 16 && h >= 16 && x + w <= hr && y + h <= vr) {
        err = hw_init();
    }
    if (err == ESP_OK) {
        lv_area_t a = {x, y, x + w - 1, y + h - 1};
        if (s_vid.open && memcmp(&a, &s_vid.app, sizeof(a))) {
            stop_showing();             /* repaints the old place */
        }
        s_vid.app = a;
        set_win();
        s_vid.screen = lv_screen_active();
        s_vid.open = true;
    }
    gfx_unlock();
    return err;
}

void gfx_video_close(void)
{
    if (!gfx_display()) {
        return;
    }
    gfx_lock();
    stop_showing();
    s_vid.open = false;
    gfx_unlock();
}

bool gfx_video_showing(void)
{
    return s_vid.open && s_vid.live;
}

esp_err_t gfx_video_show(const gfx_video_pic_t *p)
{
    if (!p || !p->data || p->x < 0 || p->y < 0 || p->w < 1 || p->h < 1 || (unsigned)p->fmt > GFX_VIDEO_YUV420) {
        return ESP_ERR_INVALID_ARG;
    }
    int stride = p->stride ? p->stride : p->x + p->w;
    if (stride < p->x + p->w || (p->fmt == GFX_VIDEO_YUV420 && (stride & 1))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_vid.open || s_vid.broken) {
        return ESP_ERR_INVALID_STATE;
    }
    int64_t t0 = esp_timer_get_time();
    gfx_lock();
    esp_err_t err = ESP_ERR_INVALID_STATE;
    lv_display_t *d = gfx_display();
    if (!s_vid.open || s_vid.broken || gfx_paused() || !d) {
        goto out;
    }
    lv_obj_update_layout(lv_layer_top());      /* a dialog opened since the last refresh has its place */
    if (covered()) {
        if (s_vid.live) {
            s_vid.st.covered++;
        }
        stop_showing();
        goto out;
    }
    vid_fit_t f;
    unsigned fl = (p->fmt == GFX_VIDEO_YUV420 ? VID_FIT_EVEN : 0) | ((p->flags & GFX_VIDEO_FILL) ? VID_FIT_FILL : 0);
    const lv_area_t *app = &s_vid.app;
    if (!vid_fit(p->x, p->y, p->w, p->h, aw(app), ah(app), fl, &f)) {
        err = ESP_ERR_INVALID_ARG;
        s_vid.st.bad++;
        goto out;
    }
    /* Under a full-screen header the picture keeps its place and size, and its top rows are left out. */
    if (!vid_crop_top(&f, s_vid.win.y1 - app->y1, fl)) {
        if (s_vid.live) {
            s_vid.st.covered++;
        }
        stop_showing();
        goto out;
    }
    vid_key_t key = {.rot = (int)lv_display_get_rotation(d), .win_n = s_vid.win};
    key.out_n = (lv_area_t){app->x1 + f.out_x, app->y1 + f.out_y, app->x1 + f.out_x + f.out_w - 1,
                            app->y1 + f.out_y + f.out_h - 1};
    lv_display_rotate_area(d, &key.win_n);
    lv_display_rotate_area(d, &key.out_n);

    gfx_priv_back_ready();
    int b = board_framebuffer_back_index();
    s_vid.live = true;
    int64_t t1 = esp_timer_get_time();
    if (!s_vid.key_ok[b] || memcmp(&s_vid.key[b], &key, sizeof(key))) {
        if (!lv_area_is_in(&key.win_n, &key.out_n, 0)) {
            err = fill_black(&key.win_n);       /* the bars: once per buffer and geometry */
            if (err != ESP_OK) {
                goto fail;
            }
            s_vid.st.fills++;
        }
        s_vid.key[b] = key;
        s_vid.key_ok[b] = true;
    }
    err = blit(p, stride, &f, &key.out_n, key.rot);
    if (err != ESP_OK) {
        goto fail;
    }
    uint32_t blit_us = (uint32_t)(esp_timer_get_time() - t1);
    board_framebuffer_swap();
    s_vid.regrow = false;
    if (s_vid.pending) {
        s_vid.pending = false;
        s_vid.st.merged++;
    }
    s_vid.cur = key;
    s_vid.fit = f;
    s_vid.fmt = p->fmt;
    s_vid.pic_w = p->w;
    s_vid.pic_h = p->h;
    int64_t now = esp_timer_get_time();
    vid_stats_t *st = &s_vid.st;
    if (!st->frames) {
        st->first_us = now;
    }
    st->last_us = now;
    st->frames++;
    st->blit_us += blit_us;
    st->blit_max = blit_us > st->blit_max ? blit_us : st->blit_max;
    uint32_t show_us = (uint32_t)(now - t0);
    st->show_us += show_us;
    st->show_max = show_us > st->show_max ? show_us : st->show_max;
    goto out;
fail:
    s_vid.key_ok[b] = false;
    s_vid.st.errors++;
    if (err == ESP_ERR_TIMEOUT) {
        stop_showing();
    }
out:
    gfx_unlock();
    if (gfx_priv_lock_wanted()) {
        /* A task showing pictures back to back takes the lock again at once, before the UI task
         * or the console - woken by its release - get to run: LVGL (touch, Esc, everything
         * around the window) would stop for as long as pictures come. Let them in first. */
        vTaskDelay(1);
    }
    return err;
}

/* ------------------------------------------------------------ console */

#define MS(us) (unsigned)((us) / 1000), (unsigned)((us) / 100 % 10)

static const char *const FMT_NAME[] = {"rgb565", "rgb888", "yuv420"};

/* The window's state and timing; the last line is the command's "ok:" unless `more` follows. */
static void print_stats(bool more)
{
    gfx_lock();
    vid_stats_t st = s_vid.st;
    lv_area_t w = s_vid.app;
    int32_t under = s_vid.win.y1 - s_vid.app.y1;
    vid_fit_t f = s_vid.fit;
    const char *state = s_vid.broken ? "broken" : !s_vid.open ? "closed" : s_vid.live ? "live" : "open";
    gfx_unlock();
    console_line("video state=%s win=%d,%d,%dx%d under_header=%d", state, (int)w.x1, (int)w.y1, (int)aw(&w),
                 (int)ah(&w), (int)under);
    if (st.frames) {
        uint32_t span = (uint32_t)(st.last_us - st.first_us);
        unsigned fps10 = st.frames > 1 && span ? (unsigned)((uint64_t)(st.frames - 1) * 10000000ull / span) : 0;
        console_line("picture fmt=%s size=%dx%d block=%d,%d,%dx%d k=%d/16 out=%d,%d,%dx%d", FMT_NAME[s_vid.fmt],
                     s_vid.pic_w, s_vid.pic_h, (int)f.in_x, (int)f.in_y, (int)f.in_w, (int)f.in_h, (int)f.k,
                     (int)f.out_x, (int)f.out_y, (int)f.out_w, (int)f.out_h);
        console_line("frames=%u fps=%u.%u blit_ms mean %u.%u max %u.%u show_ms mean %u.%u max %u.%u",
                     (unsigned)st.frames, fps10 / 10, fps10 % 10, MS(st.blit_us / st.frames), MS(st.blit_max),
                     MS(st.show_us / st.frames), MS(st.show_max));
    }
    void (*end)(const char *fmt, ...) = more ? console_line : console_ok;
    end("video frames=%u fills=%u copies=%u deferred=%u merged=%u covered=%u errors=%u bad=%u state=%s",
        (unsigned)st.frames, (unsigned)st.fills, (unsigned)st.copies, (unsigned)st.deferred, (unsigned)st.merged,
        (unsigned)st.covered, (unsigned)st.errors, (unsigned)st.bad, state);
}

/* A test picture: eight colour bars, a white box at column `box` (8 columns wide of 64). */
static void bar_rgb(int i, uint8_t *r, uint8_t *g, uint8_t *b)
{
    static const uint8_t BARS[8][3] = {{235, 235, 235}, {235, 235, 16}, {16, 235, 235}, {16, 235, 16},
                                       {235, 16, 235},  {235, 16, 16},  {16, 16, 235},  {16, 16, 16}};
    *r = BARS[i & 7][0];
    *g = BARS[i & 7][1];
    *b = BARS[i & 7][2];
}

static void draw_pattern(uint8_t *buf, gfx_video_fmt_t fmt, int w, int h, int box)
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
                /* BT.601 limited range; chroma from the even pixel of each pair */
                uint8_t *row = buf + (size_t)y * w * 3 / 2;
                int yy = 16 + ((66 * r + 129 * g + 25 * b + 128) >> 8);
                row[(x / 2) * 3 + 1 + (x & 1)] = (uint8_t)yy;
                if (!(x & 1)) {
                    int c = (y & 1) ? 128 + ((112 * r - 94 * g - 18 * b + 128) >> 8)
                                    : 128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8);
                    row[(x / 2) * 3] = (uint8_t)c;
                }
            }
        }
    }
}

/*
 * video                      the window's state and timing since the last reset
 * video reset                start counting again
 * video demo [s] [fmt] [w h] [fill]
 *                            a test picture (moving box) in a full-screen window as fast as it
 *                            goes, for s seconds (default 5); fmt rgb565, rgb888 or yuv420
 *                            (default), w x h default 640x360. Only while no window is open.
 */
static void cmd_video(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "reset")) {
        gfx_lock();
        memset(&s_vid.st, 0, sizeof(s_vid.st));
        gfx_unlock();
        console_ok("video reset");
        return;
    }
    if (argc > 1 && !strcmp(argv[1], "demo")) {
        int secs = argc > 2 ? atoi(argv[2]) : 5;
        gfx_video_fmt_t fmt = GFX_VIDEO_YUV420;
        if (argc > 3) {
            fmt = !strcmp(argv[3], "rgb565") ? GFX_VIDEO_RGB565 : !strcmp(argv[3], "rgb888") ? GFX_VIDEO_RGB888
                                                                                             : GFX_VIDEO_YUV420;
        }
        int w = argc > 5 ? atoi(argv[4]) : 640, h = argc > 5 ? atoi(argv[5]) : 360;
        bool fill = argc > 6 && !strcmp(argv[6], "fill");
        if (secs < 1 || secs > 120 || w < 16 || h < 16 || w > 4096 || h > 4096) {
            console_err("usage: video demo [1-120 s] [rgb565|rgb888|yuv420] [w h] [fill]");
            return;
        }
        if (fmt == GFX_VIDEO_YUV420) {
            w &= ~1;
            h &= ~1;
        }
        if (s_vid.open) {
            console_err("a video window is open");
            return;
        }
        size_t bpp2 = fmt == GFX_VIDEO_RGB565 ? 4 : fmt == GFX_VIDEO_RGB888 ? 6 : 3;    /* bytes per 2 px */
        size_t bytes = ((size_t)w * h * bpp2 / 2 + 127) & ~(size_t)127;
        uint8_t *buf = heap_caps_aligned_calloc(128, 1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf) {
            console_err("no memory for a %dx%d picture", w, h);
            return;
        }
        lv_display_t *d = gfx_display();
        esp_err_t err = d ? gfx_video_open(0, 0, (int)lv_display_get_horizontal_resolution(d),
                                           (int)lv_display_get_vertical_resolution(d))
                          : ESP_ERR_INVALID_STATE;
        if (err != ESP_OK) {
            heap_caps_free(buf);
            console_err("video window: %s", esp_err_to_name(err));
            return;
        }
        gfx_lock();
        memset(&s_vid.st, 0, sizeof(s_vid.st));
        gfx_unlock();
        gfx_video_pic_t pic = {.data = buf, .fmt = fmt, .w = w, .h = h, .flags = fill ? GFX_VIDEO_FILL : 0};
        uint32_t shown = 0, aside = 0, other = 0;
        int64_t draw_us = 0, end = esp_timer_get_time() + (int64_t)secs * 1000000;
        for (int box = 0; esp_timer_get_time() < end; box = (box + 1) % 57) {
            int64_t t = esp_timer_get_time();
            draw_pattern(buf, fmt, w, h, box);
            draw_us += esp_timer_get_time() - t;
            err = gfx_video_show(&pic);
            if (err == ESP_OK) {
                shown++;
            } else if (err == ESP_ERR_INVALID_STATE) {
                aside++;
                vTaskDelay(pdMS_TO_TICKS(20));
            } else {
                other++;
                if (err == ESP_ERR_TIMEOUT || err == ESP_ERR_INVALID_ARG) {
                    break;
                }
            }
        }
        print_stats(true);
        gfx_video_close();
        heap_caps_free(buf);
        unsigned n = shown + aside + other;
        console_ok("video demo shown=%u aside=%u failed=%u draw_ms=%u fps=%u", (unsigned)shown, (unsigned)aside,
                   (unsigned)other, n ? (unsigned)(draw_us / 1000 / n) : 0, (unsigned)(shown / (unsigned)secs));
        return;
    }
    print_stats(false);
}

void gfx_video_register_cmd(void)
{
    console_register("video", "video [reset | demo [s] [rgb565|rgb888|yuv420] [w h] [fill]]: video window state and timing",
                     cmd_video);
}
