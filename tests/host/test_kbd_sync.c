/*
 * sapp_gfx's keyboard focus group (sync_group() in kbd.c) on LVGL 9.4.0 built for the PC.
 *
 * kbd.c is included, not linked, to reach its static functions. The board, the console and the
 * FreeRTOS queue are stubbed (kbd/stub and the fakes below); the rest is the real kbd.c, theme.c
 * and LVGL. Each case builds a page, opens and closes a dialog over it as an app does, and checks
 * where the focus is after each sync_group().
 */
#include <stdarg.h>
#include "t.h"
#include "../../sapp_gfx/kbd.c"

/* ---- what kbd.c calls outside LVGL, theme.c and itself ---- */
int64_t esp_timer_get_time(void) { return 0; }
bool board_kbd_present(void) { return false; }
esp_err_t board_kbd_start(void) { return ESP_OK; }
bool board_kbd_get(board_kbd_event_t *ev) { (void)ev; return false; }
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
void console_line(const char *fmt, ...) { (void)fmt; }
void gfx_lock(void) {}
void gfx_unlock(void) {}
void gfx_set_rotation(int quarter_turns) { (void)quarter_turns; }
int gfx_rotation(void) { return 0; }

#define W 1280
#define H 720
static uint8_t s_fb[W * H * 4] __attribute__((aligned(64)));

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    (void)a;
    (void)px;
    lv_display_flush_ready(d);
}

static void on_click(lv_event_t *e) { (void)e; }

static lv_obj_t *button(lv_obj_t *parent, int x, int y)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, 200, 60);
    lv_obj_add_event_cb(b, on_click, LV_EVENT_CLICKED, NULL);
    return b;
}

/* A page: a text field F and a button B (the one that opens the dialog). */
static lv_obj_t *s_f, *s_b;

static void make_page(void)
{
    lv_obj_t *scr = lv_screen_active();
    s_f = lv_textarea_create(scr);
    lv_textarea_set_one_line(s_f, true);
    lv_obj_set_pos(s_f, 20, 20);
    lv_obj_set_size(s_f, 400, 60);
    s_b = button(scr, 20, 120);
}

/* A dialog over the page, in the top layer like gfx_dialog(): a field and two buttons. */
static lv_obj_t *open_dialog(void)
{
    lv_obj_t *d = lv_obj_create(lv_layer_top());
    lv_obj_set_size(d, 600, 300);
    lv_obj_center(d);
    lv_obj_t *ta = lv_textarea_create(d);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_pos(ta, 0, 0);
    lv_obj_set_size(ta, 300, 60);
    button(d, 0, 100);
    button(d, 250, 100);
    return d;
}

static lv_obj_t *focused(void) { return lv_group_get_focused(s_group); }

/* The focus is on the page's field; a dialog opens over it. Returns the dialog, focus inside it. */
static lv_obj_t *page_then_dialog(void)
{
    make_page();
    sync_group();
    gfx_kbd_focus(s_f);
    sync_group();
    CHECK(focused() == s_f);
    lv_obj_t *d = open_dialog();
    sync_group();
    CHECK(front_scope() == d);
    CHECK(focused() != s_f && focused() != s_b);
    return d;
}

/* The page's focus is where it was when the dialog is closed with no word from the app. */
static void test_close_returns_to_page_focus(void)
{
    lv_obj_t *d = page_then_dialog();
    lv_obj_delete(d);
    sync_group();
    CHECK(focused() == s_f);
}

/* The app puts the focus on the control that opened the dialog, as it closes (after deleting
 * it): the focus is on that control, not on the page's field. */
static void test_close_to_opener(void)
{
    lv_obj_t *d = page_then_dialog();
    lv_obj_delete(d);
    gfx_kbd_focus(s_b);
    sync_group();
    CHECK(focused() == s_b);
    sync_group();                   /* and it stays there */
    CHECK(focused() == s_b);
}

/* Same, with the call before the deletion. */
static void test_opener_before_delete(void)
{
    lv_obj_t *d = page_then_dialog();
    gfx_kbd_focus(s_b);
    lv_obj_delete(d);
    sync_group();
    CHECK(focused() == s_b);
}

/* An app focus that was not in the new group, or that a sync has seen already, does not win:
 * a later close with no call goes back to the page's field, and a control that is gone is not kept. */
static void test_stale_app_focus_does_not_win(void)
{
    lv_obj_t *d = page_then_dialog();
    lv_obj_t *dlg_btn = focused();
    CHECK(dlg_btn != NULL);
    gfx_kbd_focus(dlg_btn);         /* the app's own call inside the dialog */
    sync_group();
    CHECK(s_app_focus == NULL);     /* cleared by the sync */
    lv_obj_delete(d);
    sync_group();
    CHECK(focused() == s_f);        /* the dialog's button is not kept: it is gone */
    /* An opener focused during one close does not pull the focus on the next. */
    gfx_kbd_focus(s_b);
    sync_group();
    CHECK(focused() == s_b);
    gfx_kbd_focus(s_f);
    sync_group();
    d = open_dialog();
    sync_group();
    lv_obj_delete(d);
    sync_group();
    CHECK(focused() == s_f);
}

int main(void)
{
    lv_init();
    lv_display_t *disp = lv_display_create(W, H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp, flush_cb);
    gfx_kbd_init(disp);

    void (*cases[])(void) = {test_close_returns_to_page_focus, test_close_to_opener, test_opener_before_delete,
                             test_stale_app_focus_does_not_win};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        /* A fresh page for each case: the screen's children and the top layer go, the group is rebuilt. */
        lv_obj_clean(lv_screen_active());
        lv_obj_clean(lv_layer_top());
        lv_group_remove_all_objs(s_group);
        s_scope = NULL;
        s_ncands = 0;
        s_dirty = true;
        s_page_focus = s_app_focus = NULL;
        s_focus_lost = false;
        cases[i]();
    }
    return DONE();
}
