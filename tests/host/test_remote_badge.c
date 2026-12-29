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
#include "sapp_remote.h"
static int s_sessions, s_ended;
static bool s_running;
bool sapp_remote_running(void) { return s_running; }
int sapp_remote_sessions(void) { return s_sessions; }
bool sapp_remote_active(void) { return s_sessions > 0; }
void sapp_remote_end_sessions(void) { s_ended++; s_sessions = 0; }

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

/* What the video leaves on the sign's rows when nobody draws them: garbage in the frame buffer. */
static void old_picture(void)
{
    memset(s_fb, 0x77, W * 4 * 16);
}

static bool over(lv_obj_t *a, lv_obj_t *b)
{
    lv_area_t x, y;
    lv_obj_get_coords(a, &x);
    lv_obj_get_coords(b, &y);
    return lv_area_is_on(&x, &y);
}

static void sign(lv_display_t *d)
{
    lv_obj_t *scr = lv_screen_active();
    uint32_t top0 = lv_obj_get_child_count(lv_layer_top()), sys0 = lv_obj_get_child_count(lv_layer_sys());
    /* The standard header with more buttons than any app has, so that they reach under the title. */
    lv_obj_t *actions, *btn[6];
    lv_obj_t *bar = gfx_topbar(scr, "CCTV", &actions);
    for (int i = 0; i < 6; i++) {
        btn[i] = gfx_button(actions, "Alerts and more", GFX_BTN_NORMAL, NULL, NULL);
    }

    rb_make(sapp_remote_active);
    CHECK(lv_obj_get_child_count(lv_layer_top()) == top0);          /* nothing where dialogs live */
    CHECK(lv_obj_get_child_count(lv_layer_sys()) == sys0 + 1);
    lv_obj_t *strip = lv_obj_get_child(lv_layer_sys(), (int32_t)sys0), *badge = lv_obj_get_child(strip, 0);

    /* No session: hidden, and the video window keeps the whole screen. */
    run(600);
    CHECK(lv_obj_has_flag(strip, LV_OBJ_FLAG_HIDDEN) && s_rows == 0);

    /* A session: shown in the top margin; the keyboard still belongs to the screen. */
    s_sessions = 1;
    run(600);
    lv_area_t a;
    lv_obj_get_coords(badge, &a);
    CHECK(!lv_obj_has_flag(strip, LV_OBJ_FLAG_HIDDEN));
    CHECK(a.y1 == 0 && a.y2 < GFX_MARGIN && a.x1 == GFX_PAD);
    CHECK(front_scope() == scr);
    CHECK(s_rows == GFX_MARGIN);

    /* Over no header button, in landscape and portrait, and no tap ends on it. */
    for (int turn = 0; turn < 2; turn++) {
        lv_display_set_rotation(d, turn ? LV_DISPLAY_ROTATION_90 : LV_DISPLAY_ROTATION_0);
        run(600);
        CHECK(lv_obj_get_width(bar) == (turn ? H : W));
        for (int i = 0; i < 6; i++) {
            CHECK(!over(badge, btn[i]));
        }
        lv_obj_get_coords(badge, &a);
        for (int32_t x = a.x1; x <= a.x2; x++) {
            lv_point_t p = {x, 8};
            CHECK(lv_indev_search_obj(lv_layer_sys(), &p) == NULL);
        }
    }
    lv_display_set_rotation(d, LV_DISPLAY_ROTATION_0);
    run(600);

    /* A video window starts, a header slides over it and away, the window steps aside: the strip follows by itself. */
    const int32_t x = 900, y = 8;
    CHECK(px(x, y) == GFX_C_BG);          /* the header's own */
    s_live = true;
    old_picture();
    run(600);
    CHECK(px(x, y) == 0x000000 && px(x, GFX_MARGIN) != 0x000000);
    s_header = true;
    old_picture();
    run(600);
    CHECK(px(x, y) == GFX_C_BG);          /* the header's own */
    s_header = false;
    old_picture();
    run(600);
    CHECK(px(x, y) == 0x000000);
    s_live = false;
    run(600);
    CHECK(px(x, y) == GFX_C_BG);          /* the header's own */

    /* A banner of the system layer (sapp_radio's) in the middle leaves it where it is; one over it moves it down. */
    lv_obj_t *banner = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(banner);
    lv_obj_set_size(banner, 500, 28);
    lv_obj_align(banner, LV_ALIGN_TOP_MID, 0, 6);
    run(600);
    lv_obj_get_coords(badge, &a);
    CHECK(a.y1 == 0);
    lv_obj_set_width(banner, W);
    run(600);
    lv_obj_get_coords(badge, &a);
    CHECK(a.y1 == 34 && s_rows == 34 + GFX_MARGIN);
    lv_obj_delete(banner);
    run(600);
    lv_obj_get_coords(badge, &a);
    CHECK(a.y1 == 0);

    if (getenv("REMOTE_PNG")) {             /* a raw picture to look at: 1280 x 720, BGRX */
        FILE *f = fopen(getenv("REMOTE_PNG"), "wb");
        fwrite(s_fb, 1, sizeof(s_fb), f);
        fclose(f);
    }
    /* The session ends: gone, rows given back. */
    s_sessions = 0;
    run(600);
    CHECK(lv_obj_has_flag(strip, LV_OBJ_FLAG_HIDDEN) && s_rows == 0);
}

static void panel(void)
{
    lv_obj_t *card = gfx_card(lv_screen_active());
    lv_obj_set_size(card, 700, 200);
    lv_obj_t *box = sapp_remote_panel(card);
    lv_obj_t *text = lv_obj_get_child(box, 0), *end = lv_obj_get_child(box, 1);
    CHECK(strstr(lv_label_get_text(text), "Off.") && lv_obj_has_state(end, LV_STATE_DISABLED));
    s_running = true;                       /* on, also with nobody there: a phone may only be quiet */
    run(600);
    CHECK(strstr(lv_label_get_text(text), "No browser") && !lv_obj_has_state(end, LV_STATE_DISABLED));
    s_sessions = 2;
    run(600);
    CHECK(strstr(lv_label_get_text(text), "by 2 sessions."));
    lv_obj_send_event(end, LV_EVENT_CLICKED, NULL);
    CHECK(s_ended == 1 && strstr(lv_label_get_text(text), "was ended"));
    run(6000);
    CHECK(strstr(lv_label_get_text(text), "No browser"));
    lv_obj_delete(card);                    /* its timer goes with it */
    run(600);
}

int main(void)
{
    lv_init();
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_flush_cb(d, flush_cb);
    lv_display_set_buffers(d, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0x3366CC), 0);
    lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);
    sign(d);
    panel();
    return DONE();
}
