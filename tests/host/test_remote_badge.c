/*
 * sapp_remote's "Remote" indicator (remote_badge.c) on LVGL 9.4.0 built for the PC, with the real kbd.c
 * (included, as in test_kbd_sync.c). It must not look like a dialog to the keyboard or to an app that goes
 * through the top layer, must let touches beside it through, and must get its rows from a video window.
 */
#include <stdarg.h>
#include <unistd.h>
#include "t.h"
#include "sapp.h"
#include "../../sapp_gfx/kbd.c"

/* ---- what kbd.c calls outside LVGL, theme.c and itself (as test_kbd_sync.c) ---- */
int64_t esp_timer_get_time(void) { return 0; }
static bool s_t_present;
bool board_kbd_present(void) { return s_t_present; }
esp_err_t board_kbd_start(void) { return ESP_OK; }
static board_kbd_event_t s_q[32];
static unsigned s_qh, s_qt;
bool board_kbd_get(board_kbd_event_t *ev)
{
    if (s_qh == s_qt) {
        return false;
    }
    *ev = s_q[s_qh++ % 32];
    return true;
}
void board_kbd_inject(const board_kbd_event_t *ev) { (void)ev; }
int board_kbd_scan(uint8_t *found, int max) { (void)found; (void)max; return 0; }
int board_kbd_regs(uint8_t sys[4], uint8_t mode[2], uint8_t hid[2]) { (void)sys; (void)mode; (void)hid; return -1; }
uint8_t board_kbd_version(void) { return 0; }
uint8_t board_kbd_mode_found(void) { return 0; }
uint32_t board_kbd_connects(void) { return 0; }
uint32_t board_kbd_events(void) { return 0; }
int board_kbd_history(board_kbd_event_t *out, uint32_t *age_ms, int max) { (void)out; (void)age_ms; (void)max; return 0; }
void console_register(const char *name, const char *help, console_fn_t fn) { (void)name; (void)help; (void)fn; }
void console_ok(const char *fmt, ...) { (void)fmt; }
void console_err(const char *fmt, ...) { (void)fmt; }
static char s_console[1024];
void console_line(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t n = strlen(s_console);
    vsnprintf(s_console + n, sizeof(s_console) - n, fmt, ap);
    va_end(ap);
}
void gfx_lock(void) {}
void gfx_unlock(void) {}
void gfx_set_rotation(int quarter_turns) { (void)quarter_turns; }
int gfx_rotation(void) { return 0; }
void sapp_return_to_launcher(void) { _exit(3); }

#define W 1280
#define H 720
static uint8_t s_fb[W * H * 4] __attribute__((aligned(64)));

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    (void)a;
    (void)px;
    lv_display_flush_ready(d);
}


/* ---- the video window, faked: it gives up rows while it is live and no header covers them ---- */
static int32_t s_rows;
static bool s_live, s_header;
void vid_header(int32_t rows) { (void)rows; }
bool gfx_video_top_rows(int32_t rows)
{
    s_rows = rows;
    return s_live && !s_header && rows > 0;
}

#include "remote_badge.h"
static bool s_session;
static int s_taps;
static bool active(void) { return s_session; }
static void tapped(void) { s_taps++; }

static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 20) {
        lv_tick_inc(20);
        lv_timer_handler();
    }
}

static uint32_t px(int32_t x, int32_t y)
{
    const uint8_t *p = &s_fb[(y * W + x) * 4];
    return (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

int main(void)
{
    lv_init();
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_flush_cb(d, flush_cb);
    lv_display_set_buffers(d, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x3366CC), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    uint32_t top0 = lv_obj_get_child_count(lv_layer_top()), sys0 = lv_obj_get_child_count(lv_layer_sys());

    rb_make(active, tapped);
    CHECK(lv_obj_get_child_count(lv_layer_top()) == top0);          /* nothing where dialogs live */
    CHECK(lv_obj_get_child_count(lv_layer_sys()) == sys0 + 1);
    lv_obj_t *strip = lv_obj_get_child(lv_layer_sys(), (int32_t)sys0), *badge = lv_obj_get_child(strip, 0);

    /* No session: hidden, and the video window keeps the whole screen. */
    run(1200);
    CHECK(lv_obj_has_flag(strip, LV_OBJ_FLAG_HIDDEN) && s_rows == 0);

    /* A session: shown at the top, in the middle; the keyboard still belongs to the screen. */
    s_session = true;
    run(1200);
    lv_area_t a;
    lv_obj_get_coords(badge, &a);
    CHECK(!lv_obj_has_flag(strip, LV_OBJ_FLAG_HIDDEN));
    CHECK(a.y1 == 8 && LV_ABS((a.x1 + a.x2) / 2 - W / 2) <= 1);
    CHECK(front_scope() == scr);
    CHECK(s_rows == a.y2 + 1 + 8);

    /* Touches: the badge takes its own, the rest of its rows go through. */
    lv_point_t mid = {(a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2}, side = {40, mid.y};
    CHECK(lv_indev_search_obj(lv_layer_sys(), &mid) == badge);
    CHECK(lv_indev_search_obj(lv_layer_sys(), &side) == NULL);
    lv_obj_send_event(badge, LV_EVENT_CLICKED, NULL);
    CHECK(s_taps == 1);

    /* Without video the strip is clear; over a video window it is black; under a full-screen header clear again. */
    lv_obj_invalidate(scr);
    run(100);
    CHECK(px(40, mid.y) == 0x3366CC);
    s_live = true;
    lv_obj_invalidate(scr);
    run(100);
    CHECK(px(40, mid.y) == 0x000000 && px(40, s_rows + 2) == 0x3366CC);
    s_header = true;
    lv_obj_invalidate(scr);
    run(100);
    CHECK(px(40, mid.y) == 0x3366CC);
    s_live = s_header = false;

    /* Below a banner of the system layer (sapp_radio's), and back up when it goes. */
    lv_obj_t *banner = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(banner);
    lv_obj_set_size(banner, W, 30);
    run(1200);
    lv_obj_get_coords(badge, &a);
    CHECK(a.y1 == 38 && s_rows == a.y2 + 1 + 8);
    lv_obj_delete(banner);
    run(1200);
    lv_obj_get_coords(badge, &a);
    CHECK(a.y1 == 8);

    /* The session ends: gone, rows given back. */
    s_session = false;
    run(1200);
    CHECK(lv_obj_has_flag(strip, LV_OBJ_FLAG_HIDDEN) && s_rows == 0);
    return DONE();
}
