/*
 * sapp_gfx's keyboard focus group (sync_group() in kbd.c) on LVGL 9.4.0 built for the PC.
 *
 * kbd.c is included, not linked, to reach its static functions. The board, the console and the
 * FreeRTOS queue are stubbed (kbd/stub and the fakes below); the rest is the real kbd.c, theme.c
 * and LVGL. Each case builds a page, opens and closes a dialog over it as an app does, and checks
 * where the focus is after each sync_group().
 *
 * The cases after those (issue 93, issue 91, gfx_dialog_body/gfx_dialog_keyboard) drive the real input
 * path: taps through a pointer input device created before gfx_kbd_init() (as gfx_init() does), keys
 * through a fake board_kbd_get() queue read by kbd.c's own read_cb, and the keyboard attached or not
 * with board_kbd_present(). With KBD_SHOTS_DIR set, the form dialog is written there as PPM pictures.
 * The last cases press gfx_return_button() (return_btn.c) with Esc, Enter and a tap.
 */
#include <stdarg.h>
#include <sys/wait.h>
#include <unistd.h>
#include "t.h"
#include "sapp.h"
#include "../../sapp_gfx/kbd.c"

/* ---- what kbd.c calls outside LVGL, theme.c and itself ---- */
static int64_t s_now;
int64_t esp_timer_get_time(void) { return s_now; }
static bool s_t_present;            /* the A164 is attached */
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
static int s_hist_n;                /* keys in the history: all 'a', now */
int board_kbd_history(board_kbd_event_t *out, uint32_t *age_ms, int max)
{
    for (int i = 0; i < s_hist_n && i < max; i++) {
        out[i] = (board_kbd_event_t){.keycode = 0x04};
        age_ms[i] = 1;
    }
    return s_hist_n < max ? s_hist_n : max;
}
void console_register(const char *name, const char *help, console_fn_t fn) { (void)name; (void)help; (void)fn; }
static char s_console[512];         /* every console_line() since the test cleared it */
void console_ok(const char *fmt, ...) { (void)fmt; }
void console_err(const char *fmt, ...) { (void)fmt; }
void console_line(const char *fmt, ...)
{
    size_t n = strlen(s_console);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_console + n, sizeof(s_console) - n, fmt, ap);
    va_end(ap);
}
void gfx_lock(void) {}
void gfx_unlock(void) {}
void gfx_set_rotation(int quarter_turns) { (void)quarter_turns; }
int gfx_rotation(void) { return 0; }
/* return_btn.c's default action. The real one restarts into the launcher and never returns; this one ends
 * the process with 42, in a child made for it (run_return_child), and with 3 anywhere else. */
static bool s_child;
void sapp_return_to_launcher(void) { _exit(s_child ? 42 : 3); }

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

/* ======================================================================== the input path */

static struct {
    int32_t x, y;
    bool down;
} s_ptr;
static lv_indev_t *s_ptr_indev;

static void ptr_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point.x = s_ptr.x;
    data->point.y = s_ptr.y;
    data->state = s_ptr.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* A finger down and up in the middle of `o`. */
static void tap(lv_obj_t *o)
{
    lv_obj_update_layout(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    s_ptr.x = (a.x1 + a.x2) / 2;
    s_ptr.y = (a.y1 + a.y2) / 2;
    s_ptr.down = true;
    lv_indev_read(s_ptr_indev);
    s_ptr.down = false;
    lv_indev_read(s_ptr_indev);
}

/* A key pressed and released on the A164, read through kbd.c's read_cb. */
static void key(uint8_t code)
{
    s_q[s_qt++ % 32] = (board_kbd_event_t){.modifier = 0, .keycode = code};
    s_q[s_qt++ % 32] = (board_kbd_event_t){.modifier = 0, .keycode = 0};
    for (int i = 0; i < 4; i++) {
        lv_indev_read(s_indev);
    }
    lv_timer_handler();             /* deletions an app made with lv_obj_delete_async() */
}

/* The keyboard is attached and kbd.c's 100 ms tick has run (on-screen keyboards hidden, group synced). */
static void attach(void)
{
    s_t_present = true;
    tick(NULL);
}

static void count(lv_event_t *e) { (*(int *)lv_event_get_user_data(e))++; }

static lv_obj_t *field(lv_obj_t *parent, int x, int y)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_pos(ta, x, y);
    lv_obj_set_size(ta, 300, 60);
    return ta;
}

static bool has_state(lv_obj_t *o) { return lv_obj_has_state(o, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY); }

/* Objects that draw the focus ring: kbd.c's style (on LV_STATE_FOCUSED) and one of the focus states. */
static int rings_in(lv_obj_t *o)
{
    int n = has_marker(o, styled_marker) && has_state(o) && !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) ? 1 : 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        n += rings_in(lv_obj_get_child(o, i));
    }
    return n;
}
static int rings(void) { return rings_in(lv_screen_active()) + rings_in(lv_layer_top()); }

static int focused_in(lv_obj_t *o)
{
    int n = has_state(o) ? 1 : 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        n += focused_in(lv_obj_get_child(o, i));
    }
    return n;
}

/* ---- issue 93, part 1: a tap moves the keyboard focus */

static lv_obj_t *s_osk;                 /* an app's on-screen keyboard */
static int s_b_focused;

/* Serial Console's shape: the keyboard shows on CLICKED and hides on DEFOCUSED. And the app's own
 * gfx_kbd_focus() on CLICKED, as several apps added, which must stay harmless. */
static void osk_field_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target_obj(e);
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        gfx_kbd_focus(ta);
        lv_keyboard_set_textarea(s_osk, ta);
        lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    }
}

/* The keyboard is absent (its group holds only what gfx_kbd_focus() put there): a dialog opens with
 * field A focused, and the user taps B. B has the focus, A lost it, one field is focused; the
 * keyboard the tap opened is still up; and once the A164 attaches it types into B. */
static void test_tap_moves_focus(void)
{
    make_page();
    lv_obj_t *d = lv_obj_create(lv_layer_top());
    lv_obj_set_size(d, 800, 400);
    lv_obj_center(d);
    lv_obj_t *a = field(d, 0, 0), *b = field(d, 0, 100);
    s_osk = lv_keyboard_create(lv_layer_top());
    lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(b, osk_field_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(b, osk_field_cb, LV_EVENT_DEFOCUSED, NULL);
    s_b_focused = 0;
    lv_obj_add_event_cb(b, count, LV_EVENT_FOCUSED, &s_b_focused);
    gfx_kbd_focus(a);
    CHECK(focused() == a);
    tap(b);
    CHECK(focused() == b);
    CHECK(!has_state(a));
    CHECK(has_state(b));
    CHECK(focused_in(d) == 1);
    CHECK(s_b_focused == 1);                        /* the app's own gfx_kbd_focus() sent no second FOCUSED */
    CHECK(!lv_obj_has_flag(s_osk, LV_OBJ_FLAG_HIDDEN));    /* DEFOCUSED came first, CLICKED showed it */
    tap(b);                                         /* again: it keeps the focus */
    CHECK(focused() == b && focused_in(d) == 1);
    attach();
    CHECK(focused() == b);
    key(0x1B);                                      /* 'x' */
    CHECK(!strcmp(lv_textarea_get_text(b), "x"));
    CHECK(!strcmp(lv_textarea_get_text(a), ""));
}

/* ---- the on-screen keyboard when the A164 goes away: shown again, unless the app hid it in between */

static bool osk_shows(void) { return !lv_obj_has_flag(s_osk, LV_OBJ_FLAG_HIDDEN); }
static void detach(void)
{
    s_t_present = false;
    tick(NULL);
}

/* Reticulum's shape: hiding the keyboard also takes its field away. */
static void osk_unbind_cb(lv_event_t *e)
{
    (void)e;
    lv_keyboard_set_textarea(s_osk, NULL);
    lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
}

/* A tab with the fields A and B, a button beside it, one keyboard for both; A tapped, the keyboard shows. */
static lv_obj_t *s_osk_tab, *s_osk_a, *s_osk_b, *s_osk_btn;
static void osk_page(lv_event_cb_t defocused)
{
    lv_obj_t *scr = lv_screen_active();
    s_osk_tab = lv_obj_create(scr);
    lv_obj_set_size(s_osk_tab, 600, 260);
    s_osk_a = field(s_osk_tab, 0, 0);
    s_osk_b = field(s_osk_tab, 0, 100);
    s_osk_btn = button(scr, 20, 280);
    s_osk = lv_keyboard_create(scr);
    lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *const f[] = {s_osk_a, s_osk_b};
    for (int i = 0; i < 2; i++) {
        lv_obj_add_event_cb(f[i], osk_field_cb, LV_EVENT_CLICKED, NULL);
        if (defocused) {
            lv_obj_add_event_cb(f[i], defocused, LV_EVENT_DEFOCUSED, NULL);
        }
    }
    tap(s_osk_a);
    CHECK(osk_shows() && focused() == s_osk_a);
}

/* Still typing in the field: the keyboard is back, also for an app that hides it on DEFOCUSED, which kbd.c's own
 * changes of the group send; and again the second time. */
static void test_osk_comes_back(void)
{
    osk_page(osk_field_cb);
    for (int i = 0; i < 2; i++) {
        attach();
        CHECK(!osk_shows() && focused() == s_osk_a);
        key(0x1B);                                  /* 'x' */
        button(lv_screen_active(), 700, 20 + 80 * i);      /* a new control: the group is filled again */
        tick(NULL);
        CHECK(focused() == s_osk_a);
        detach();
        CHECK(osk_shows());
        CHECK(lv_keyboard_get_textarea(s_osk) == s_osk_a);
    }
    CHECK(!strcmp(lv_textarea_get_text(s_osk_a), "xx"));
}

/* The same in the second field: kbd.c fills the group again from the front, so the first field gets the focus and loses
 * it again on the way back to the second, with the app's DEFOCUSED hide in between. */
static void test_osk_comes_back_second_field(void)
{
    osk_page(osk_field_cb);
    attach();
    tap(s_osk_b);
    CHECK(focused() == s_osk_b);
    button(lv_screen_active(), 700, 20);        /* a new control: the group is filled again */
    tick(NULL);
    CHECK(focused() == s_osk_b);
    detach();
    CHECK(osk_shows());
    CHECK(lv_keyboard_get_textarea(s_osk) == s_osk_b);
    attach();                                   /* and attached while in B */
    CHECK(focused() == s_osk_b);
    detach();
    CHECK(osk_shows());
    lv_obj_clean(lv_screen_active());
    tick(NULL);
    osk_page(osk_field_cb);
    tap(s_osk_b);                               /* in B before it is attached for the first time */
    attach();
    CHECK(focused() == s_osk_b);
    detach();
    CHECK(osk_shows());
}

/* Never hidden by its app, or shown by it while the A164 is attached: back too. */
static void test_osk_always_there(void)
{
    osk_page(NULL);
    attach();
    lv_group_focus_obj(s_osk_btn);
    detach();
    CHECK(osk_shows());
    attach();
    lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    tick(NULL);
    CHECK(!osk_shows());
    detach();
    CHECK(osk_shows());
}

/* The app hid it while it was hidden already: it stays away, until the app shows it. */
static void test_osk_app_hid_it(void)
{
    for (int how = 0; how < 4; how++) {
        lv_obj_clean(lv_screen_active());
        tick(NULL);
        osk_page(how == 0 ? osk_unbind_cb : osk_field_cb);
        attach();
        if (how == 0) {
            CHECK(focused() == s_osk_a);            /* kbd.c's DEFOCUSED alone: the app let the field go */
        } else if (how == 1) {
            key(K_TAB);                             /* another control: DEFOCUSED, as the user leaves the field */
            CHECK(focused() != s_osk_a);
        } else if (how == 2) {
            lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);     /* its own code: a tab, a "Done" */
        } else {
            lv_obj_set_flag(s_osk, LV_OBJ_FLAG_HIDDEN, true);
        }
        detach();
        CHECK(!osk_shows());
        tap(s_osk_b);
        CHECK(osk_shows() && lv_keyboard_get_textarea(s_osk) == s_osk_b);
        lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    }
}

/* Sentinel SSH's form hides the keyboard and then takes the field off it, on the DEFOCUSED that kbd.c's refill sends:
 * it stays away, in the first field and in the second, until a tap on a field. */
static void osk_hide_unbind_cb(lv_event_t *e)
{
    (void)e;
    if (!lv_keyboard_get_textarea(s_osk)) {
        return;                                 /* put away already: SSH does this once (its s_kb_up) */
    }
    lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    lv_keyboard_set_textarea(s_osk, NULL);
}
static void test_osk_app_unbinds_after(void)
{
    for (int second = 0; second < 2; second++) {
        lv_obj_clean(lv_screen_active());
        tick(NULL);
        osk_page(osk_hide_unbind_cb);
        lv_obj_t *in = second ? s_osk_b : s_osk_a;
        if (second) {
            tap(in);
        }
        attach();
        CHECK(focused() == in);
        detach();
        CHECK(!osk_shows());
        tap(second ? s_osk_a : s_osk_b);
        CHECK(osk_shows());
    }
}

/* The field's tab is switched away while the A164 is attached: the app only hears DEFOCUSED from kbd.c. */
static void test_osk_page_switched(void)
{
    osk_page(osk_field_cb);
    attach();
    lv_obj_add_flag(s_osk_tab, LV_OBJ_FLAG_HIDDEN);
    CHECK(focused() == s_osk_a);
    tick(NULL);
    CHECK(focused() == s_osk_btn);
    detach();
    CHECK(!osk_shows());
}

/* The keyboard deleted by the app in the middle of it. */
static void osk_delete_cb(lv_event_t *e)
{
    (void)e;
    if (s_osk) {
        lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
        lv_obj_delete(s_osk);
        s_osk = NULL;
    }
}
static void test_osk_deleted(void)
{
    osk_page(osk_delete_cb);
    attach();
    CHECK(s_osk == NULL);
    lv_obj_t *d = open_dialog();
    tick(NULL);
    lv_obj_delete(d);
    tick(NULL);
    detach();
    CHECK(s_osk == NULL);
}

/* A tap only moves the focus: an on-screen keyboard that nobody shows on CLICKED stays as it was. */
static void test_tap_leaves_osk(void)
{
    lv_obj_t *d = lv_obj_create(lv_layer_top());
    lv_obj_set_size(d, 800, 400);
    lv_obj_t *a = field(d, 0, 0), *b = field(d, 0, 100);
    lv_obj_t *kb = lv_keyboard_create(lv_layer_top());
    lv_keyboard_set_textarea(kb, a);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    /* nothing in the group yet (no gfx_kbd_focus()): LVGL focuses the field outside it, and the
     * first sync after the keyboard attaches puts the group's focus there */
    tap(b);
    CHECK(has_state(b) && s_app_focus == b && focused_in(d) == 1);
    CHECK(lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN));
    CHECK(lv_keyboard_get_textarea(kb) == a);
    lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);     /* a keyboard on the top layer, in front of the dialog */
    tap(a);
    CHECK(has_state(a) && s_app_focus == a && focused_in(d) == 1);
    CHECK(!lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN));
    attach();
    CHECK(focused() == a);
}

/* A field tapped in a dialog that is gone does not pull the focus when the keyboard attaches over
 * the next dialog: that one starts on its first field. */
static void test_tap_then_other_dialog(void)
{
    lv_obj_t *d = lv_obj_create(lv_layer_top());
    lv_obj_set_size(d, 800, 400);
    field(d, 0, 0);
    lv_obj_t *b = field(d, 0, 100);
    tap(b);
    CHECK(s_app_focus == b);
    lv_obj_delete(d);
    CHECK(s_app_focus == NULL);
    d = lv_obj_create(lv_layer_top());
    lv_obj_set_size(d, 800, 400);
    lv_obj_t *c = field(d, 0, 0);
    field(d, 0, 100);
    attach();
    CHECK(focused() == c);
}

/* ---- issue 93, part 2: one event per Esc */

static int s_kb_cancel, s_f_cancel, s_esc_clicked, s_kb_ready, s_f_ready;

/* A dialog with a one-line field F, a button, Cancel (marked, unless `mark` is false) and an on-screen
 * keyboard on the shade, bound to F when `bind`. Counts every CANCEL, READY and press of Cancel. */
static lv_obj_t *esc_dialog(bool mark, bool bind, lv_obj_t **f, lv_obj_t **kb, lv_obj_t **cancel)
{
    s_kb_cancel = s_f_cancel = s_esc_clicked = s_kb_ready = s_f_ready = 0;
    lv_obj_t *shade = lv_obj_create(lv_layer_top());
    lv_obj_set_size(shade, W, H);
    lv_obj_t *d = lv_obj_create(shade);
    lv_obj_set_size(d, 800, 360);
    lv_obj_align(d, LV_ALIGN_TOP_MID, 0, 16);
    *f = field(d, 0, 0);
    button(d, 0, 100);
    *cancel = button(d, 300, 100);
    if (mark) {
        gfx_kbd_mark_escape(*cancel);
    }
    lv_obj_add_event_cb(*cancel, count, LV_EVENT_CLICKED, &s_esc_clicked);
    lv_obj_add_event_cb(*f, count, LV_EVENT_CANCEL, &s_f_cancel);
    lv_obj_add_event_cb(*f, count, LV_EVENT_READY, &s_f_ready);
    *kb = lv_keyboard_create(shade);
    lv_obj_set_size(*kb, W, 300);
    lv_keyboard_set_textarea(*kb, bind ? *f : NULL);
    lv_obj_add_event_cb(*kb, count, LV_EVENT_CANCEL, &s_kb_cancel);
    lv_obj_add_event_cb(*kb, count, LV_EVENT_READY, &s_kb_ready);
    gfx_kbd_focus(*f);
    return shade;
}

static void test_esc_contract(void)
{
    lv_obj_t *f, *kb, *cancel;
    s_t_present = true;                 /* attached, but its tick has not hidden the keyboard yet */
    s_connected = true;

    /* the on-screen keyboard shows: it alone gets CANCEL, it is hidden, the dialog stays */
    lv_obj_t *shade = esc_dialog(true, true, &f, &kb, &cancel);
    key(K_ESC);
    CHECK(s_kb_cancel == 1 && s_f_cancel == 0 && s_esc_clicked == 0);
    CHECK(lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN));
    /* now hidden: the marked control is pressed, and nothing gets CANCEL */
    key(K_ESC);
    CHECK(s_kb_cancel == 1 && s_f_cancel == 0 && s_esc_clicked == 1);
    /* Enter is as before: READY to the hidden keyboard, then to its field */
    key(K_ENTER);
    CHECK(s_kb_ready == 1 && s_f_ready == 1);
    lv_obj_delete(shade);

    /* hidden by the tick, as with the A164 attached all along */
    shade = esc_dialog(true, true, &f, &kb, &cancel);
    tick(NULL);
    CHECK(lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN));
    key(K_ESC);
    CHECK(s_kb_cancel == 0 && s_f_cancel == 0 && s_esc_clicked == 1);
    lv_obj_delete(shade);

    /* no keyboard bound: the marked control */
    shade = esc_dialog(true, false, &f, &kb, &cancel);
    tick(NULL);
    key(K_ESC);
    CHECK(s_kb_cancel == 0 && s_f_cancel == 0 && s_esc_clicked == 1);
    lv_obj_delete(shade);

    /* no keyboard bound and nothing marked: CANCEL to the field, so Esc is not lost */
    shade = esc_dialog(false, false, &f, &kb, &cancel);
    tick(NULL);
    key(K_ESC);
    CHECK(s_kb_cancel == 0 && s_f_cancel == 1 && s_esc_clicked == 0);
    lv_obj_delete(shade);

    /* a hidden keyboard bound and nothing marked: CANCEL to the keyboard only */
    shade = esc_dialog(false, true, &f, &kb, &cancel);
    tick(NULL);
    key(K_ESC);
    CHECK(s_kb_cancel == 1 && s_f_cancel == 0 && s_esc_clicked == 0);
    lv_obj_delete(shade);

    /* the focus on a button while a keyboard shows (the first key after the A164 attaches) */
    shade = esc_dialog(true, true, &f, &kb, &cancel);
    gfx_kbd_focus(cancel);
    key(K_ESC);
    CHECK(s_kb_cancel == 1 && s_esc_clicked == 0);
    CHECK(lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN));
    key(K_ESC);
    CHECK(s_kb_cancel == 1 && s_esc_clicked == 1);
    lv_obj_delete(shade);

    /* MeshCore's shape: the keyboard on lv_layer_top() after the dialog, so it is the front child */
    shade = esc_dialog(true, false, &f, &kb, &cancel);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *top_kb = lv_keyboard_create(lv_layer_top());
    lv_keyboard_set_textarea(top_kb, f);
    int top_cancel = 0;
    lv_obj_add_event_cb(top_kb, count, LV_EVENT_CANCEL, &top_cancel);
    s_dirty = true;
    key(K_ESC);
    CHECK(top_cancel == 1 && s_esc_clicked == 0 && s_f_cancel == 0);
    CHECK(front_scope() == shade);
    key(K_ESC);
    CHECK(top_cancel == 1 && s_esc_clicked == 1);
    lv_obj_delete(top_kb);
    lv_obj_delete(shade);
}

/* A text field on a page, no dialog in front, the keyboard attached: Esc never presses Exit at once. CANCEL
 * goes to the field (or its bound, hidden keyboard), then the focus moves to Exit unpressed; the next Esc
 * presses it. A CANCEL handler that moves the focus (Field Reference, to its rail) keeps its choice. */
static lv_obj_t *s_rail;
static void to_rail(lv_event_t *e)
{
    (void)e;
    gfx_kbd_focus(s_rail);
}

static void test_esc_page_field(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *exit = button(scr, 20, 16);
    gfx_kbd_mark_escape(exit);
    s_rail = button(scr, 20, 200);
    lv_obj_t *f = field(scr, 400, 200);
    int exits = 0, f_cancel = 0, kb_cancel = 0;
    lv_obj_add_event_cb(exit, count, LV_EVENT_CLICKED, &exits);
    lv_obj_add_event_cb(f, count, LV_EVENT_CANCEL, &f_cancel);
    attach();

    /* no handler: CANCEL to the field, the focus on Exit, nothing pressed; the next Esc presses Exit */
    gfx_kbd_focus(f);
    key(K_ESC);
    CHECK(f_cancel == 1 && exits == 0);
    CHECK(focused() == exit);
    key(K_ESC);
    CHECK(exits == 1 && f_cancel == 1);

    /* a handler that moves the focus to the rail: kept, nothing pressed */
    lv_obj_add_event_cb(f, to_rail, LV_EVENT_CANCEL, NULL);
    gfx_kbd_focus(f);
    key(K_ESC);
    CHECK(f_cancel == 2 && exits == 1);
    CHECK(focused() == s_rail);
    lv_obj_remove_event_cb(f, to_rail);

    /* a bound keyboard, hidden by the tick: it alone gets CANCEL, then the focus goes to Exit */
    lv_obj_t *kb = lv_keyboard_create(scr);
    lv_keyboard_set_textarea(kb, f);
    lv_obj_add_event_cb(kb, count, LV_EVENT_CANCEL, &kb_cancel);
    tick(NULL);
    CHECK(lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN));
    gfx_kbd_focus(f);
    key(K_ESC);
    CHECK(kb_cancel == 1 && f_cancel == 2 && exits == 1);
    CHECK(focused() == exit);

    /* a button on the page: unchanged, Esc presses Exit */
    gfx_kbd_focus(s_rail);
    key(K_ESC);
    CHECK(exits == 2);
}

/* A dropdown from the keyboard (Modbus's Port and Baud): Enter opens the list and it stays open through
 * kbd.c's tick, Down moves the choice, Enter picks it and closes, Esc closes the list without leaving.
 * Its name is its text, else the chosen option, so a typed digit or letter jumps to it. */
static void test_dropdown(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *exit = button(scr, 20, 16);
    gfx_kbd_mark_escape(exit);
    int exits = 0, changed = 0;
    lv_obj_add_event_cb(exit, count, LV_EVENT_CLICKED, &exits);
    lv_obj_t *other = button(scr, 20, 300);
    lv_obj_t *dd = lv_dropdown_create(scr);
    lv_obj_set_pos(dd, 400, 300);
    lv_dropdown_set_options(dd, "9600\n19200\n115200");
    lv_obj_add_event_cb(dd, count, LV_EVENT_VALUE_CHANGED, &changed);
    attach();
    gfx_kbd_focus(dd);
    tick(NULL);
    key(K_ENTER);
    tick(NULL);
    CHECK(lv_dropdown_is_open(dd));
    CHECK(focused() == dd);
    key(K_DOWN);
    tick(NULL);
    CHECK(lv_dropdown_is_open(dd) && focused() == dd);
    key(K_ENTER);
    tick(NULL);
    CHECK(!lv_dropdown_is_open(dd));
    CHECK(lv_dropdown_get_selected(dd) == 1 && changed == 1);
    CHECK(focused() == dd);
    key(K_ENTER);
    tick(NULL);
    CHECK(lv_dropdown_is_open(dd));
    key(K_ESC);
    tick(NULL);
    CHECK(!lv_dropdown_is_open(dd) && exits == 0 && focused() == dd);
    CHECK(lv_dropdown_get_selected(dd) == 1);
    /* the name: the chosen option, or the dropdown's own text */
    const char *name = first_words(dd, 0);
    CHECK(name && !strcmp(name, "19200"));
    gfx_kbd_focus(other);
    key(0x1E);                                      /* '1' */
    CHECK(focused() == dd);
    lv_dropdown_set_text(dd, "Baud rate");
    name = first_words(dd, 0);
    CHECK(name && !strcmp(name, "Baud rate"));
    gfx_kbd_focus(other);
    key(0x05);                                      /* 'b' */
    CHECK(focused() == dd);
    /* with the list closed, Esc on the dropdown is the page's way out, as on any control */
    key(K_ESC);
    CHECK(exits == 1);
}

/* Timelapse's shape: the keyboard's CANCEL hides it when it shows, else closes; Cancel closes; an 80 ms
 * filter between the keyboard's CANCEL and the field's (left out here: it can only help). One close per
 * Esc, and none while the keyboard shows. */
static lv_obj_t *s_tl_kb, *s_tl_dlg;
static int s_tl_closes;
static void tl_close(void)
{
    if (s_tl_dlg) {
        s_tl_closes++;
        lv_obj_delete_async(s_tl_dlg);
        s_tl_dlg = NULL;
    }
}
static void tl_kb_cancel(lv_event_t *e)
{
    (void)e;
    if (!lv_obj_has_flag(s_tl_kb, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_tl_kb, LV_OBJ_FLAG_HIDDEN);
    } else {
        tl_close();
    }
}
static void tl_on_close(lv_event_t *e)
{
    (void)e;
    tl_close();
}

static void test_esc_timelapse_shape(void)
{
    s_t_present = true;
    s_connected = true;
    for (int hidden = 0; hidden < 2; hidden++) {
        s_tl_closes = 0;
        s_tl_dlg = lv_obj_create(lv_layer_top());
        lv_obj_set_size(s_tl_dlg, W, H);
        lv_obj_t *d = lv_obj_create(s_tl_dlg);
        lv_obj_set_size(d, 800, 300);
        lv_obj_t *f = field(d, 0, 0);
        lv_obj_t *c = button(d, 0, 100);
        lv_obj_add_event_cb(c, tl_on_close, LV_EVENT_CLICKED, NULL);
        gfx_kbd_mark_escape(c);
        s_tl_kb = lv_keyboard_create(s_tl_dlg);
        lv_keyboard_set_textarea(s_tl_kb, f);
        lv_obj_add_event_cb(s_tl_kb, tl_kb_cancel, LV_EVENT_CANCEL, NULL);
        lv_obj_add_event_cb(f, tl_kb_cancel, LV_EVENT_CANCEL, NULL);     /* closes from either CANCEL */
        gfx_kbd_focus(f);
        if (hidden) {
            tick(NULL);
        }
        key(K_ESC);
        CHECK(s_tl_closes == hidden);
        if (!hidden && s_tl_dlg) {                  /* (before v0.28.0 the first Esc closed it already) */
            CHECK(lv_obj_has_flag(s_tl_kb, LV_OBJ_FLAG_HIDDEN));
            key(K_ESC);
            CHECK(s_tl_closes == 1);
        }
        CHECK(lv_obj_get_child_count(lv_layer_top()) == 0);
    }
}

/* ---- issue 91: one ring after Esc closes a dialog */

static lv_obj_t *s_menu;
static void menu_close(lv_event_t *e)
{
    (void)e;
    lv_obj_delete_async(s_menu);
    s_menu = NULL;
}
static void open_menu(lv_event_t *e)
{
    (void)e;
    s_menu = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_menu, 400, 300);
    lv_obj_center(s_menu);
    lv_obj_t *close = button(s_menu, 0, 0);
    lv_obj_add_event_cb(close, menu_close, LV_EVENT_CLICKED, NULL);
    gfx_kbd_mark_escape(close);
}

/* Files' repro: Exit in the header (marked), a row's list button that opens a menu, sort chips. The list
 * button is tapped while no keyboard counts as attached, so it is in no group and LVGL focuses it by
 * itself. Esc from a keyboard (attached now) closes the menu: one ring, and still one after Tab. */
static void test_one_ring_after_esc(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *exit = button(scr, 20, 16);
    gfx_kbd_mark_escape(exit);
    lv_obj_t *list_btn = button(scr, 20, 300);
    lv_obj_add_event_cb(list_btn, open_menu, LV_EVENT_CLICKED, NULL);
    button(scr, 400, 120);
    button(scr, 700, 120);
    tap(list_btn);
    CHECK(s_menu != NULL);
    s_t_present = true;                 /* `kbd key 0x29` */
    key(K_ESC);
    CHECK(s_menu == NULL);
    tick(NULL);
    CHECK(rings() == 1);
    CHECK(!has_state(list_btn) || focused() == list_btn);
    key(K_TAB);
    CHECK(rings() == 1);
    CHECK(!has_state(list_btn) || focused() == list_btn);
}

/* ---- gfx_return_button(): the first screen's way out */

/* The header of a first screen: Refresh, then Return to Sentinel with the app's own callback; a field on the
 * page. Esc from a button presses it; from the field the first Esc moves the focus to it and the next one
 * presses it; Enter on it and a tap press it too. */
static void test_return_button(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    gfx_topbar(scr, "Files", &actions);
    lv_obj_t *refresh = gfx_button(actions, "Refresh", GFX_BTN_NORMAL, on_click, NULL);
    int presses = 0;
    lv_obj_t *ret = gfx_return_button(actions, count, &presses);
    lv_obj_t *f = field(scr, 400, 200);
    attach();
    gfx_kbd_focus(refresh);
    key(K_ESC);
    CHECK(presses == 1);
    gfx_kbd_focus(f);
    key(K_ESC);
    CHECK(presses == 1 && focused() == ret);
    key(K_ESC);
    CHECK(presses == 2);
    key(K_ENTER);
    CHECK(presses == 3);
    tap(ret);
    CHECK(presses == 4);
}

/* With no callback: Esc (or a tap) on a first screen in a child process, which sapp_return_to_launcher() ends
 * with 42. 1: it was not called; -1: the child failed or was stopped by its 10 s alarm. */
static int run_return_child(bool by_tap)
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        s_child = true;
        alarm(10);
        lv_obj_t *actions = NULL;
        gfx_topbar(lv_screen_active(), "Files", &actions);
        gfx_button(actions, "Refresh", GFX_BTN_NORMAL, on_click, NULL);
        lv_obj_t *ret = gfx_return_button(actions, NULL, NULL);
        attach();
        if (by_tap) {
            tap(ret);
        } else {
            key(K_ESC);
        }
        _exit(1);
    }
    int st = 0;
    if (pid < 0 || waitpid(pid, &st, 0) != pid) {
        return -1;
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void test_return_button_default(void)
{
    CHECK(run_return_child(false) == 42);
    CHECK(run_return_child(true) == 42);
}

#ifndef KBD_TEST_OLD_THEME
/* ---- gfx_dialog_body() and gfx_dialog_keyboard() */

static lv_area_t coords(lv_obj_t *o)
{
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return a;
}

/* Renders the frame and, with KBD_SHOTS_DIR set, writes it there as <name>.ppm. */
static void shot(lv_display_t *disp, const char *name)
{
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    lv_refr_now(disp);
    const char *dir = getenv("KBD_SHOTS_DIR");
    if (!dir) {
        return;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) {
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (size_t i = 0; i < (size_t)W * H; i++) {
        uint8_t px[3] = {s_fb[i * 4 + 2], s_fb[i * 4 + 1], s_fb[i * 4]};    /* XRGB8888 is B G R X in memory */
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

static lv_obj_t *s_form_ta[8];
static int s_form_n;

/* "New server": six captioned fields in the body, Cancel and Save, an on-screen keyboard on the shade. */
static lv_obj_t *form(int fields, lv_obj_t **body, lv_obj_t **bar, lv_obj_t **kb)
{
    static const char *const caps[] = {"Name", "Host", "Port", "User", "Password", "Key file", "Jump host", "Note"};
    lv_obj_t *card = gfx_dialog("New server", 720);
    *body = gfx_dialog_body(card);
    CHECK(*body != NULL && gfx_dialog_body(card) == *body);
    s_form_n = fields;
    for (int i = 0; i < fields; i++) {
        gfx_label(*body, caps[i], GFX_F_SM, GFX_C_MUTED);
        lv_obj_t *ta = lv_textarea_create(*body);
        lv_textarea_set_one_line(ta, true);
        lv_obj_set_width(ta, lv_pct(100));
        lv_textarea_set_placeholder_text(ta, caps[i]);
        s_form_ta[i] = ta;
    }
    *bar = gfx_dialog_buttons(card);
    gfx_kbd_mark_escape(gfx_button(*bar, "Cancel", GFX_BTN_NORMAL, on_click, NULL));
    gfx_button(*bar, "Save", GFX_BTN_PRIMARY, on_click, NULL);
    *kb = lv_keyboard_create(lv_obj_get_parent(card));
    lv_obj_set_size(*kb, W, 300);
    lv_obj_align(*kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(*kb, LV_OBJ_FLAG_HIDDEN);
    lv_keyboard_set_textarea(*kb, s_form_ta[1]);
    CHECK(!gfx_dialog_keyboard(card, *body));       /* never a keyboard inside the card */
    CHECK(gfx_dialog_keyboard(card, *kb));
    return card;
}

static bool centred(lv_obj_t *card)
{
    lv_area_t c = coords(card);
    int32_t mid = (c.y1 + c.y2) / 2;
    return mid >= H / 2 - 1 && mid <= H / 2 + 1 && c.y1 >= GFX_MARGIN && c.y2 <= H - GFX_MARGIN;
}

/* While the keyboard shows: 16 px from the top, the button row's bottom at least 16 px above the keyboard,
 * the body scrolling when it must. */
static bool above_keyboard(lv_obj_t *card, lv_obj_t *bar, lv_obj_t *kb)
{
    return coords(card).y1 == GFX_MARGIN && coords(card).y2 <= coords(kb).y1 - GFX_MARGIN &&
           coords(bar).y2 <= coords(kb).y1 - GFX_MARGIN;
}

static void test_form_dialog(void)
{
    lv_display_t *disp = lv_display_get_default();
    lv_obj_t *body, *bar, *kb;

    /* the plain card, no body: unchanged */
    lv_obj_t *plain_card = gfx_dialog("Delete 3 files?", 640);
    CHECK(!gfx_dialog_keyboard(plain_card, NULL));
    lv_refr_now(disp);
    CHECK(centred(plain_card));
    lv_obj_delete(lv_obj_get_parent(plain_card));

    /* a short form: centred at its natural height; with the keyboard up it moves, nothing is cut */
    lv_obj_t *card = form(1, &body, &bar, &kb);
    lv_refr_now(disp);
    int32_t natural = lv_obj_get_height(card);
    CHECK(centred(card));
    lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(disp);
    CHECK(above_keyboard(card, bar, kb));
    CHECK(lv_obj_get_height(card) == natural);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(disp);
    CHECK(centred(card) && lv_obj_get_height(card) == natural);
    lv_obj_delete(lv_obj_get_parent(card));

    /* six fields: the body is cut and scrolls while the keyboard shows */
    card = form(6, &body, &bar, &kb);
    lv_refr_now(disp);
    shot(disp, "form-keyboard-hidden");
    natural = lv_obj_get_height(card);
    CHECK(centred(card));
    lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);     /* the app shows it, as on a tap */
    shot(disp, "form-keyboard-up");
    CHECK(above_keyboard(card, bar, kb));
    CHECK(lv_obj_get_height(card) < natural);
    CHECK(lv_obj_get_scroll_bottom(body) > 0 || lv_obj_get_scroll_top(body) > 0);
    lv_area_t ta = coords(s_form_ta[1]), bd = coords(body);
    CHECK(ta.y1 >= bd.y1 && ta.y2 <= bd.y2);        /* the field typed into is in view */

    /* the keyboard focus ring on the first and the last field is not clipped by the body */
    s_t_present = true;
    s_connected = true;
    s_dirty = true;
    sync_group();
    ring_show(true);
    for (int i = 0; i < s_form_n; i += s_form_n - 1) {
        gfx_kbd_focus(s_form_ta[i]);
        lv_obj_scroll_to_view_recursive(s_form_ta[i], LV_ANIM_OFF);
        lv_obj_update_layout(card);
        ta = coords(s_form_ta[i]);
        bd = coords(body);
        CHECK(ta.x1 - 5 >= bd.x1 && ta.x2 + 5 <= bd.x2);
        CHECK(ta.y1 - 5 >= bd.y1 && ta.y2 + 5 <= bd.y2);
        shot(disp, i ? "form-keyboard-up-ring-last" : "form-keyboard-up-ring-first");
    }
    s_t_present = false;
    s_connected = false;

    /* hidden with a bare flag (sapp_gfx's tick, the A164 attaching): centred again at its natural height */
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(disp);
    CHECK(centred(card) && lv_obj_get_height(card) == natural);
    /* shown with a bare flag (sapp_gfx when the A164 detaches) */
    lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(disp);
    CHECK(above_keyboard(card, bar, kb));
    /* the keyboard deleted: centred */
    lv_obj_delete(kb);
    lv_refr_now(disp);
    CHECK(centred(card) && lv_obj_get_height(card) == natural);
    /* the card grows (an error line) and still fits the screen */
    lv_obj_t *err = gfx_label(card, "Host is required", GFX_F_MD, GFX_C_BAD);
    lv_obj_move_to_index(err, 2);
    lv_refr_now(disp);
    lv_refr_now(disp);
    CHECK(centred(card));
    lv_obj_delete(lv_obj_get_parent(card));
    lv_refr_now(disp);

    /* the keyboard on lv_layer_top() (MeshCore), 220 px high: the room follows its real top edge */
    card = form(6, &body, &bar, &kb);
    lv_obj_t *top_kb = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(top_kb, W, 220);
    lv_obj_align(top_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    CHECK(gfx_dialog_keyboard(card, top_kb));
    lv_refr_now(disp);
    CHECK(above_keyboard(card, bar, top_kb));
    CHECK(coords(top_kb).y1 == H - 220);
    lv_obj_delete(lv_obj_get_parent(card));         /* the card goes first; its keyboard stays */
    lv_refr_now(disp);
    lv_obj_delete(top_kb);
    lv_refr_now(disp);
}
#endif

/* A sub-page that keeps Return to Sentinel in its header and adds Back (Ethernet Tap's draft, 2026-12-13): Esc
 * presses Back, not the right-most mark. With Back gone, Esc presses Return to Sentinel again. Two explicit
 * marks keep the old order: the last one wins. */
static void test_explicit_mark_beats_return(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    gfx_topbar(scr, "Talkers", &actions);
    int backs = 0, returns = 0;
    lv_obj_t *back = gfx_button(actions, LV_SYMBOL_LEFT "  Back", GFX_BTN_NORMAL, count, &backs);
    gfx_kbd_mark_escape(back);
    gfx_return_button(actions, count, &returns);
    lv_obj_t *other = gfx_button(scr, "Other", GFX_BTN_NORMAL, on_click, NULL);
    lv_obj_set_pos(other, 20, 300);
    attach();
    gfx_kbd_focus(other);
    key(K_ESC);
    CHECK(backs == 1 && returns == 0);
    lv_obj_add_flag(back, LV_OBJ_FLAG_HIDDEN);              /* back on the first screen: no Back */
    s_dirty = true;
    gfx_kbd_focus(other);
    key(K_ESC);
    CHECK(backs == 1 && returns == 1);
    lv_obj_remove_flag(back, LV_OBJ_FLAG_HIDDEN);
    int closes = 0;
    lv_obj_t *close = gfx_button(actions, "Close", GFX_BTN_NORMAL, count, &closes);
    gfx_kbd_mark_escape(close);                             /* two explicit marks: the last one, as before */
    s_dirty = true;
    gfx_kbd_focus(other);
    key(K_ESC);
    CHECK(closes == 1 && backs == 1 && returns == 1);
}

#ifndef KBD_TEST_OLD_THEME
/* List rows (v0.30.0): a standard row is one stop and its row action a second, right after it; a compact
 * row and an lv_list row are one each; a row that does nothing (no callback, not clickable) is none. */
static void test_list_rows(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *list = gfx_list(scr);
    lv_obj_set_size(list, 800, 600);
    lv_obj_t *r1 = gfx_list_row(list, "", "Retro Plus", "v0.1.0", "On the Tab5", on_click, NULL);
    lv_obj_t *act = gfx_row_action(r1, NULL, on_click, NULL);
    lv_obj_t *r2 = gfx_list_row(list, LV_SYMBOL_DIRECTORY, "audio", NULL, NULL, on_click, NULL);
    lv_obj_t *r3 = gfx_list_row(list, "", "Shown only", NULL, NULL, NULL, NULL);
    lv_obj_remove_flag(r3, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *c1 = gfx_row_button(list, "Compact", "1.4 MB", on_click, NULL);
    gfx_row_marker(c1, 0x4C9AFF);
    lv_obj_t *ls = lv_list_create(scr);
    lv_obj_t *lb = lv_list_add_button(ls, NULL, "lv_list row");
    lv_obj_add_event_cb(lb, on_click, LV_EVENT_CLICKED, NULL);
    sync_group();
    CHECK(lv_group_get_obj_count(s_group) == 5);
    lv_obj_t *want[] = {r1, act, r2, c1, lb};
    lv_group_focus_obj(r1);
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        CHECK(focused() == want[i]);
        lv_group_focus_next(s_group);
    }
    CHECK(lv_obj_get_group(r3) == NULL);
}
#endif

/* ---- issue 129: `kbd` names a list row by its title, not its tile's initials */
#ifndef KBD_TEST_OLD_THEME

static const char *kbd_says(lv_obj_t *f)
{
    lv_group_focus_obj(f);
    char *argv[] = {"kbd"};
    s_console[0] = 0;
    cmd_kbd(1, argv);
    return s_console;
}

static void test_kbd_names_list_row(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *list = gfx_list(scr);
    lv_obj_set_size(list, 800, 400);
    lv_obj_t *row = gfx_list_row(list, "", "uikey", "a key", NULL, on_click, NULL);
    lv_obj_t *icon_row = gfx_list_row(list, LV_SYMBOL_DIRECTORY, "audio", NULL, NULL, on_click, NULL);
    lv_obj_t *ok = button(scr, 20, 500);
    lv_obj_t *lbl = lv_label_create(ok);
    lv_label_set_text(lbl, "OK");
    lv_obj_t *dd = lv_dropdown_create(scr);
    lv_dropdown_set_options(dd, "Alpha\nBeta");
    lv_obj_t *ta = field(scr, 400, 500);
    lv_textarea_set_text(ta, "typed");
    sync_group();
    CHECK(strstr(kbd_says(row), "\"uikey\"") != NULL);
    CHECK(strstr(kbd_says(icon_row), "\"audio\"") != NULL);
    CHECK(strstr(kbd_says(ok), "\"OK\"") != NULL);               /* two characters: no name, the first words */
    CHECK(strstr(kbd_says(dd), "\"Alpha\"") != NULL);
    CHECK(strstr(kbd_says(ta), "text field") != NULL && strstr(s_console, "\"typed\"") != NULL);
}

#endif

/* ---- issue 130: the focus after the remote-key hold ran out */

/* The screen of an app with a search field: Return to Sentinel in the header, then the field, then a few
 * buttons. Returns the buttons in b[]. The keyboard is attached and the app has focused b[1]. */
static lv_obj_t *s_rf_field, *s_rf_ret;
static int s_rf_presses;
static lv_obj_t *resume_page(lv_obj_t *b[3])
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    gfx_topbar(scr, "Vault", &actions);
    s_rf_ret = gfx_return_button(actions, count, &s_rf_presses);
    s_rf_field = field(scr, 20, 120);
    b[0] = button(scr, 20, 220);
    b[1] = button(scr, 300, 220);
    b[2] = button(scr, 600, 220);
    attach();
    return scr;
}

/* The hold runs out (the group is emptied) and a key comes (the group is rebuilt). */
static void hold_runs_out_then_key(void)
{
    s_t_present = false;
    tick(NULL);
    CHECK(lv_group_get_obj_count(s_group) == 0);
    s_t_present = true;
    sync_group();                       /* what handle() does for the key */
}

/* Back where it was. */
static void test_resume_where_it_was(void)
{
    lv_obj_t *b[3];
    resume_page(b);
    CHECK(focused() == s_rf_field);     /* the first attach: the text field, as before */
    gfx_kbd_focus(b[1]);
    sync_group();
    lv_group_focus_obj(b[2]);           /* the user moved on with the arrow keys */
    hold_runs_out_then_key();
    CHECK(focused() == b[2]);
}

/* The control it was on is gone: what the app focused first. */
static void test_resume_app_focus(void)
{
    lv_obj_t *b[3];
    resume_page(b);
    gfx_kbd_focus(b[1]);
    sync_group();
    lv_group_focus_obj(b[2]);
    s_t_present = false;
    tick(NULL);
    lv_obj_delete(b[2]);                /* the page changed while no key came */
    s_t_present = true;
    sync_group();
    CHECK(focused() == b[1]);
}

/* Neither is there: another button, not the first text field and not Return to Sentinel. */
static void test_resume_esc_control(void)
{
    lv_obj_t *b[3];
    resume_page(b);
    gfx_kbd_focus(b[1]);
    sync_group();
    s_t_present = false;
    tick(NULL);
    lv_obj_delete(b[1]);
    s_t_present = true;
    sync_group();
    CHECK(focused() == b[0]);
    s_rf_presses = 0;
    key(K_ENTER);
    CHECK(s_rf_presses == 0);
    key(K_ESC);                         /* the first Esc leaves: no second press */
    CHECK(s_rf_presses == 1);
}

/* An app that never called gfx_kbd_focus(), the focus on the field when the hold ran out: the field again. */
static void test_resume_field_stays(void)
{
    lv_obj_t *b[3];
    resume_page(b);
    CHECK(focused() == s_rf_field);
    hold_runs_out_then_key();
    CHECK(focused() == s_rf_field);
}

/* A dialog open when the hold ran out keeps its focus, and a dialog opened meanwhile gets its own default. */
static void test_resume_dialog(void)
{
    lv_obj_t *b[3];
    resume_page(b);
    gfx_kbd_focus(b[1]);
    sync_group();
    lv_obj_t *d = open_dialog();
    sync_group();
    lv_obj_t *in_dialog = focused();
    CHECK(in_dialog != b[1]);
    hold_runs_out_then_key();
    CHECK(front_scope() == d && focused() == in_dialog);
    lv_obj_delete(d);
    sync_group();
    CHECK(focused() == b[1]);
}

/* The first attach and an unplug and plug again are told apart: a plain attach is the default as before. */
static void test_attach_default_unchanged(void)
{
    lv_obj_t *b[3];
    resume_page(b);
    CHECK(focused() == s_rf_field);
}

/* Issue 122: a button enabled or disabled while a dropdown list is open rebuilds the group. The list stays
 * open; the rebuild comes once it closes. */
static void test_rebuild_keeps_dropdown_open(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *dd = lv_dropdown_create(scr);
    lv_obj_set_pos(dd, 400, 300);
    lv_dropdown_set_options(dd, "9600\n19200\n115200");
    lv_obj_t *other = button(scr, 20, 300);
    lv_obj_t *late = button(scr, 20, 420);
    lv_obj_add_state(late, LV_STATE_DISABLED);
    attach();
    gfx_kbd_focus(dd);
    tick(NULL);
    key(K_ENTER);
    tick(NULL);
    CHECK(lv_dropdown_is_open(dd));
    lv_obj_remove_state(late, LV_STATE_DISABLED);       /* a scan finished, say */
    tick(NULL);
    CHECK(lv_dropdown_is_open(dd) && focused() == dd);
    lv_obj_add_state(other, LV_STATE_DISABLED);
    tick(NULL);
    CHECK(lv_dropdown_is_open(dd) && focused() == dd);
    key(K_DOWN);
    tick(NULL);
    CHECK(lv_dropdown_is_open(dd));
    key(K_ENTER);                                       /* picks and closes: now the rebuild */
    tick(NULL);
    CHECK(!lv_dropdown_is_open(dd) && lv_dropdown_get_selected(dd) == 1);
    CHECK(focused() == dd);
    CHECK(lv_obj_get_group(late) == s_group && lv_obj_get_group(other) == NULL);
    /* A dropdown that is hidden while open does not hold the rebuild. */
    key(K_ENTER);
    tick(NULL);
    lv_obj_add_flag(dd, LV_OBJ_FLAG_HIDDEN);
    tick(NULL);
    CHECK(lv_obj_get_group(dd) == NULL && focused() != dd);
}

/* Issue 128 (point 1): a page or tab switch hides the focused control. The focus goes to what the app
 * focused, else to the page's Back, else to its top-left control in view: not to a text field because it is
 * first, and not to Return to Sentinel. */
static lv_obj_t *s_sw_ret, *s_sw_nav, *s_sw_a, *s_sw_b, *s_sw_go, *s_sw_field, *s_sw_ok;
static int s_sw_presses;

static lv_obj_t *panel(lv_obj_t *scr)
{
    lv_obj_t *p = lv_obj_create(scr);
    lv_obj_set_pos(p, 200, 120);
    lv_obj_set_size(p, 800, 500);
    return p;
}

/* A header with Return to Sentinel, a tab button, page A (one button) and the hidden page B (a field and
 * a button). */
static void switch_page(bool with_return)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    gfx_topbar(scr, "Meter", &actions);
    s_sw_presses = 0;
    s_sw_ret = with_return ? gfx_return_button(actions, count, &s_sw_presses) : NULL;
    s_sw_nav = button(scr, 20, 120);
    s_sw_a = panel(scr);
    s_sw_go = button(s_sw_a, 0, 0);
    s_sw_b = panel(scr);
    s_sw_field = field(s_sw_b, 0, 0);
    s_sw_ok = button(s_sw_b, 0, 100);
    lv_obj_add_flag(s_sw_b, LV_OBJ_FLAG_HIDDEN);
    attach();
}

static void show_b(void)
{
    lv_obj_add_flag(s_sw_a, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_sw_b, LV_OBJ_FLAG_HIDDEN);
    sync_group();
}

/* Not on the field and not on Return to Sentinel, though that comes first on the screen: Enter pressed again
 * does not leave, one Esc does. */
static void test_switch_passes_return_over(void)
{
    switch_page(true);
    lv_obj_align(s_sw_ret, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_group_focus_obj(s_sw_go);
    show_b();
    CHECK(focused() == s_sw_nav);
    key(K_ENTER);
    CHECK(s_sw_presses == 0);
    key(K_ESC);
    CHECK(s_sw_presses == 1);
}

/* A page with a Back of its own beside Return to Sentinel: on Back. */
static void test_switch_goes_to_back(void)
{
    switch_page(true);
    lv_obj_t *back = button(s_sw_b, 0, 200);
    int backs = 0;
    lv_obj_add_event_cb(back, count, LV_EVENT_CLICKED, &backs);
    gfx_kbd_mark_escape(back);
    lv_group_focus_obj(s_sw_go);
    show_b();
    CHECK(focused() == back);
    key(K_ESC);
    CHECK(backs == 1 && s_sw_presses == 0);
}

/* Only a field and Return to Sentinel are left: the field. Only Return to Sentinel: that, so that keys have a
 * control to start from. */
static void test_switch_only_return(void)
{
    switch_page(true);
    lv_obj_add_flag(s_sw_nav, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sw_ok, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    lv_group_focus_obj(s_sw_go);
    show_b();
    CHECK(focused() == s_sw_field);
    lv_obj_add_flag(s_sw_field, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() == s_sw_ret);
}

static void test_switch_goes_to_app_focus(void)
{
    switch_page(true);
    gfx_kbd_focus(s_sw_nav);
    sync_group();
    lv_group_focus_obj(s_sw_go);
    show_b();
    CHECK(focused() == s_sw_nav);
}

/* Nothing marked and nothing focused by the app: another control before the field; only fields: the field. */
static void test_switch_without_escape(void)
{
    switch_page(false);
    lv_group_focus_obj(s_sw_go);
    lv_obj_add_flag(s_sw_nav, LV_OBJ_FLAG_HIDDEN);
    show_b();
    CHECK(focused() == s_sw_ok);
    lv_group_focus_obj(s_sw_ok);
    lv_obj_add_flag(s_sw_ok, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() == s_sw_field);
}

/* The focused control is disabled (Scan while it scans), or deleted (a list reloaded). */
static void test_switch_disabled_and_deleted(void)
{
    switch_page(true);
    lv_obj_t *f = field(lv_screen_active(), 20, 640);
    sync_group();
    lv_group_focus_obj(s_sw_go);
    lv_obj_add_state(s_sw_go, LV_STATE_DISABLED);
    sync_group();
    CHECK(focused() == s_sw_go && focused() != f);     /* disabled, still shown: it keeps the focus */
    lv_group_focus_obj(s_sw_nav);
    lv_obj_remove_state(s_sw_go, LV_STATE_DISABLED);
    sync_group();
    lv_obj_delete(s_sw_nav);
    sync_group();
    CHECK(focused() == s_sw_go);                       /* deleted: what is at its place now */
}

/* A dialog's OK rebuilds the page under it: the control that opened it is gone. */
static void test_switch_after_dialog(void)
{
    switch_page(true);
    lv_obj_t *f = field(lv_screen_active(), 20, 640);
    sync_group();
    lv_group_focus_obj(s_sw_go);
    lv_obj_t *d = open_dialog();
    sync_group();
    CHECK(lv_obj_check_type(focused(), &lv_textarea_class));    /* a dialog still opens on its field */
    lv_obj_delete(d);
    lv_obj_delete(s_sw_go);
    sync_group();
    CHECK(focused() == s_sw_nav && focused() != f);
}

/* A loading page with nothing but Return to Sentinel, then the content: the focus moves on to it. Not when the
 * app put it on Return to Sentinel itself. */
static void loading_page(bool app_chose)
{
    switch_page(true);
    lv_obj_add_flag(s_sw_nav, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    lv_group_focus_obj(s_sw_go);
    lv_obj_add_flag(s_sw_a, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() == s_sw_ret);
    if (app_chose) {
        gfx_kbd_focus(s_sw_ret);
    }
    lv_obj_remove_flag(s_sw_b, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() == (app_chose ? s_sw_ret : s_sw_ok));
}
static void test_switch_loading_page(void) { loading_page(false); }
static void test_switch_loading_app_focus(void) { loading_page(true); }

/* Start, the last control, hides itself and shows Stop: LVGL wraps round to Return to Sentinel. On Stop. */
static void test_hides_itself(void)
{
    switch_page(true);
    lv_obj_t *stop = button(lv_screen_active(), 300, 640);
    lv_obj_t *start = button(lv_screen_active(), 300, 640);
    lv_obj_add_flag(stop, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    lv_group_focus_obj(start);
    lv_obj_remove_flag(stop, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(start, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() == stop);
    /* Moved to Return to Sentinel by hand: it stays, whatever shows or hides. */
    lv_group_focus_obj(s_sw_ret);
    lv_obj_remove_flag(start, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    lv_obj_add_flag(stop, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() == s_sw_ret);
}

/* A refresh hides the focused last control and shows it again before the next tick: it keeps the focus. */
static void test_hides_and_returns(void)
{
    switch_page(true);
    lv_obj_t *last = button(lv_screen_active(), 300, 640);
    sync_group();
    lv_group_focus_obj(last);
    lv_obj_add_flag(last, LV_OBJ_FLAG_HIDDEN);
    CHECK(focused() == s_sw_ret);           /* LVGL's own move */
    lv_obj_remove_flag(last, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() == last);
}

/* Only the page's Back and Return to Sentinel are left when the focused control hides itself: on Back. */
static void test_hides_leaves_back(void)
{
    switch_page(true);
    lv_obj_add_flag(s_sw_nav, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *back = button(lv_screen_active(), 300, 640);
    gfx_kbd_mark_escape(back);
    lv_obj_t *last = button(lv_screen_active(), 500, 640);
    lv_obj_add_flag(s_sw_a, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    lv_group_focus_obj(last);
    lv_obj_add_flag(last, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() == back);
}

/* A button matrix after a page switch: a button is selected, so Enter presses it. One that handles its own keys
 * (a PIN pad) gets no selection, on a switch and on a first build: Enter would press "1" besides. */
static void test_switch_to_matrix(void)
{
    static const char *map[] = {"1", "2", "3", ""};
    for (int own_keys = 0; own_keys < 2; own_keys++) {
        switch_page(true);
        lv_obj_add_flag(s_sw_nav, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t *m = lv_buttonmatrix_create(s_sw_b);
        lv_buttonmatrix_set_map(m, map);
        lv_obj_set_pos(m, 0, 0);
        int keys = 0;
        if (own_keys) {
            lv_obj_add_event_cb(m, count, LV_EVENT_KEY, &keys);
        }
        lv_obj_add_flag(s_sw_ok, LV_OBJ_FLAG_HIDDEN);
        sync_group();
        lv_group_focus_obj(s_sw_go);
        show_b();
        CHECK(focused() == m);
        CHECK((lv_buttonmatrix_get_selected_button(m) == LV_BUTTONMATRIX_BUTTON_NONE) == (own_keys == 1));
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* A long list scrolled down, a detail page over it and back: the list does not jump to its top. */
static void test_switch_keeps_scroll(void)
{
    switch_page(true);
    lv_obj_add_flag(s_sw_nav, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *row[30];
    for (int i = 0; i < 30; i++) {
        row[i] = button(s_sw_a, 0, 100 + i * 80);
    }
    sync_group();
    gfx_kbd_focus(s_sw_go);
    lv_group_focus_obj(row[25]);
    lv_obj_scroll_to_view(row[25], LV_ANIM_OFF);
    s_init_focus = NULL;                    /* as in an app that never calls gfx_kbd_focus() */
    int32_t y = lv_obj_get_scroll_y(s_sw_a);
    CHECK(y > 500);
    show_b();
    lv_obj_add_flag(s_sw_b, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_sw_a, LV_OBJ_FLAG_HIDDEN);
    sync_group();
    CHECK(focused() != s_sw_ret && focused() != s_sw_go && focused() != row[0]);
    int32_t moved = lv_obj_get_scroll_y(s_sw_a) - y;
    CHECK(moved > -80 && moved < 80);
}

/* A page that reads keys itself (a PIN pad) still gets the focus when it is switched to. */
static void test_switch_to_keys_page(void)
{
    switch_page(true);
    lv_obj_t *pad = button(s_sw_b, 0, 200);
    lv_obj_add_event_cb(pad, count, LV_EVENT_KEY, &s_sw_presses);
    lv_group_focus_obj(s_sw_go);
    show_b();
    CHECK(focused() == pad);
}

/* A list cleared and filled again can get new rows at the old addresses (LVGL's allocator on the device;
 * not under ASan). They are not in the group then, which is what the sync must notice. Here the same is
 * made by taking a control out of the group. */
static void test_same_address_not_in_group(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *a = button(scr, 20, 300);
    lv_obj_t *b = button(scr, 20, 400);
    attach();
    lv_group_remove_obj(b);
    sync_group();
    CHECK(lv_obj_get_group(a) == s_group && lv_obj_get_group(b) == s_group);
}

/* The Esc control takes over only from a HIDDEN control. A button that disables itself keeps the focus,
 * and a rebuilt list keeps its place: Enter pressed again never lands on Return to Sentinel. */
static int s_go_n, s_hdr_n, s_ret_n;
static void go_disables(lv_event_t *e)
{
    s_go_n++;
    lv_obj_add_state(lv_event_get_current_target_obj(e), LV_STATE_DISABLED);
}

/* Return to Sentinel, optionally a second header button and a field, and the button "go". */
static lv_obj_t *busy_page(bool second, bool with_field, lv_obj_t **ta)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    gfx_topbar(scr, "Vault", &actions);
    s_go_n = s_hdr_n = s_ret_n = 0;
    if (second) {
        gfx_button(actions, "Menu", GFX_BTN_NORMAL, count, &s_hdr_n);
    }
    gfx_return_button(actions, count, &s_ret_n);
    lv_obj_t *f = with_field ? field(scr, 20, 120) : NULL;
    if (ta) {
        *ta = f;
    }
    lv_obj_t *go = button(scr, 20, 220);
    lv_obj_add_event_cb(go, go_disables, LV_EVENT_CLICKED, NULL);
    attach();
    gfx_kbd_focus(go);
    tick(NULL);
    return go;
}

static void enter_twice(bool second, bool with_field)
{
    lv_obj_t *go = busy_page(second, with_field, NULL);
    key(K_ENTER);
    tick(NULL);
    key(K_ENTER);
    tick(NULL);
    CHECK(s_go_n == 1 && s_ret_n == 0 && s_hdr_n == 0);
    CHECK(focused() == go);
    lv_obj_remove_state(go, LV_STATE_DISABLED);
    tick(NULL);
    key(K_ENTER);
    CHECK(s_go_n == 2);
    tick(NULL);
    key(K_TAB);                             /* and Tab still moves away from it */
    tick(NULL);
    CHECK(focused() != go && lv_obj_get_group(go) == NULL);
}
static void test_busy_field(void) { enter_twice(false, true); }
static void test_busy_header_button(void) { enter_twice(true, true); }
static void test_busy_return_only(void) { enter_twice(false, false); }

static void test_busy_space_held(void)
{
    lv_obj_t *go = busy_page(false, true, NULL);
    s_q[s_qt++ % 32] = (board_kbd_event_t){.keycode = K_SPACE};
    for (int t = 0; t < 12; t++) {          /* 0.6 s: the key repeats */
        lv_indev_read(s_indev);
        lv_indev_read(s_indev);
        tick(NULL);
        s_now += 50000;
    }
    CHECK(s_go_n == 1 && s_ret_n == 0 && focused() == go);
    s_q[s_qt++ % 32] = (board_kbd_event_t){.keycode = 0};
    lv_indev_read(s_indev);
    s_now = 0;
}

static void rebuilt_list(bool with_field)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    gfx_topbar(scr, "Vault", &actions);
    s_ret_n = 0;
    lv_obj_t *ret = gfx_return_button(actions, count, &s_ret_n);
    lv_obj_t *ta = with_field ? field(scr, 20, 120) : NULL;
    lv_obj_t *list = lv_obj_create(scr);
    lv_obj_set_pos(list, 20, 220);
    lv_obj_set_size(list, 600, 400);
    for (int i = 0; i < 3; i++) {
        button(list, 0, i * 80);
    }
    attach();
    lv_group_focus_obj(lv_obj_get_child(list, 1));
    lv_obj_clean(list);
    for (int i = 0; i < 3; i++) {
        button(list, 0, i * 80);
    }
    tick(NULL);
    CHECK(focused() == lv_obj_get_child(list, 1));
    lv_group_focus_obj(lv_obj_get_child(list, 2));
    lv_obj_clean(list);
    button(list, 0, 0);                     /* shorter now: the nearest row */
    tick(NULL);
    CHECK(focused() == lv_obj_get_child(list, 0));
    lv_obj_clean(list);                     /* no rows: the field, never Return */
    tick(NULL);
    CHECK(with_field ? focused() == ta : focused() == ret);
    CHECK(s_ret_n == 0);
}
static void test_list_rebuilt_field(void) { rebuilt_list(true); }
static void test_list_rebuilt(void) { rebuilt_list(false); }

static void test_dialog_opener_disabled(void)
{
    lv_obj_t *go = busy_page(false, true, NULL);
    lv_obj_t *d = open_dialog();
    tick(NULL);
    lv_obj_add_state(go, LV_STATE_DISABLED);
    lv_obj_delete(d);
    tick(NULL);
    CHECK(focused() == go);
    key(K_ENTER);
    CHECK(s_ret_n == 0 && s_go_n == 0);
}

/* A dialog up at start-up: the page under it was never synced, and opens on its field as before. */
static void test_dialog_before_page(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    gfx_topbar(scr, "Vault", &actions);
    gfx_return_button(actions, count, &s_ret_n);
    lv_obj_t *ta = field(scr, 20, 120);
    button(scr, 20, 220);
    lv_obj_t *d = open_dialog();
    attach();
    lv_obj_delete(d);
    tick(NULL);
    CHECK(focused() == ta);
}

/* ---- issue 148: the focus sits on Return to Sentinel (Esc in a field, or put there with the keys) and a tap
 * switches the page. The ring is hidden after a touch, so Enter must not leave the app. */

typedef struct {
    lv_obj_t *ret, *tab[3], *pg[3], *f, *a_btn, *b_btn, *dd;
    int returns, tabs, a_clicks, b_clicks;
} tabs_t;
static tabs_t s_t;

static void tabs_show(int n)
{
    for (int i = 0; i < 3; i++) {
        lv_obj_set_flag(s_t.pg[i], LV_OBJ_FLAG_HIDDEN, i != n);
        lv_obj_set_state(s_t.tab[i], LV_STATE_CHECKED, i == n);
    }
}

static void on_tab(lv_event_t *e)
{
    s_t.tabs++;
    tabs_show((int)(intptr_t)lv_event_get_user_data(e));
}

static void on_tab_dd(lv_event_t *e) { tabs_show((int)lv_dropdown_get_selected(lv_event_get_target_obj(e))); }

/* Room Sentry's shape: a header, a row of tab chips and a panel per tab. Tab 0 has a field and a button, tab 1 a
 * button, tab 2 only text. */
static void tabs_page(void)
{
    static const char *names[] = {"Monitor", "Events", "About"};
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    memset(&s_t, 0, sizeof(s_t));
    gfx_topbar(scr, "Sentry", &actions);
    s_t.ret = gfx_return_button(actions, count, &s_t.returns);
    for (int i = 0; i < 3; i++) {
        s_t.tab[i] = gfx_button(scr, names[i], GFX_BTN_CHIP, on_tab, (void *)(intptr_t)i);
        lv_obj_set_pos(s_t.tab[i], 20 + i * 220, 100);
        lv_obj_set_width(s_t.tab[i], 200);
        s_t.pg[i] = panel(scr);
        lv_obj_set_y(s_t.pg[i], 170);
    }
    s_t.f = field(s_t.pg[0], 0, 0);
    s_t.a_btn = button(s_t.pg[0], 0, 100);
    lv_obj_add_event_cb(s_t.a_btn, count, LV_EVENT_CLICKED, &s_t.a_clicks);
    s_t.b_btn = button(s_t.pg[1], 0, 100);
    lv_obj_add_event_cb(s_t.b_btn, count, LV_EVENT_CLICKED, &s_t.b_clicks);
    gfx_label(s_t.pg[2], "Version 1", GFX_F_MD, GFX_C_TEXT);
    tabs_show(0);
}

/* The keyboard attached, the field focused, one Esc: on Return to Sentinel, by design. */
static void tabs_esc(void)
{
    tabs_page();
    attach();
    lv_group_focus_obj(s_t.f);
    key(K_ESC);
    tick(NULL);
    CHECK(focused() == s_t.ret && s_t.returns == 0);
}

static void tap_at(int x, int y)
{
    s_ptr.x = x;
    s_ptr.y = y;
    s_ptr.down = true;
    lv_indev_read(s_ptr_indev);
    s_ptr.down = false;
    lv_indev_read(s_ptr_indev);
}

/* Enter that acts: after a touch the first one only shows the ring (issue 151). */
static void enter(void)
{
    if (s_ring_hidden) {
        key(K_ENTER);
    }
    key(K_ENTER);
}

/* The issue as filed. Enter does not leave, one Esc does. To a page with a button, and to one with only text. */
static void test_return_tab_tap(void)
{
    for (int to = 1; to <= 2; to++) {
        tabs_esc();
        tap(s_t.tab[to]);
        CHECK(s_t.tabs == 1);
        tick(NULL);
        CHECK(focused() != NULL && focused() != s_t.ret && !is_textarea(focused()));
        enter();
        tick(NULL);
        CHECK(s_t.returns == 0);
        key(K_ESC);
        CHECK(s_t.returns == 1);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* Enter comes before the next 100 ms tick. */
static void test_return_tab_tap_enter_at_once(void)
{
    tabs_esc();
    tap(s_t.tab[1]);
    enter();
    CHECK(s_t.returns == 0);
}

/* Put on Return to Sentinel with the keys, not with Esc: the same after a tap that switches the page. */
static void test_return_by_hand_tab_tap(void)
{
    tabs_page();
    attach();
    tap(s_t.tab[2]);                        /* only text there, and on none of the pages a focused control */
    tick(NULL);
    lv_group_focus_obj(s_t.ret);
    key(0x4B);                              /* a key: the ring shows it there */
    tick(NULL);
    CHECK(focused() == s_t.ret);
    tap(s_t.tab[1]);
    tick(NULL);
    CHECK(focused() != s_t.ret);
    enter();
    CHECK(s_t.returns == 0);
}

/* The tabs change what one page shows, no control comes or goes (Network Toolkit's tools): the chosen chip tells. */
static void test_return_tab_same_controls(void)
{
    tabs_esc();
    lv_obj_t *tab = s_t.tab[1];
    lv_obj_remove_event_cb(tab, on_tab);
    lv_obj_set_state(s_t.tab[0], LV_STATE_CHECKED, true);
    tap(tab);
    tick(NULL);
    CHECK(focused() == s_t.ret);            /* nothing changed yet */
    lv_obj_set_state(s_t.tab[0], LV_STATE_CHECKED, false);
    lv_obj_set_state(tab, LV_STATE_CHECKED, true);
    tick(NULL);
    CHECK(focused() != s_t.ret && !is_textarea(focused()));
    key(K_ESC);
    CHECK(s_t.returns == 1);
}

/* Esc, Esc leaves: with tabs, on a page with only the field, and with a tap on empty space between the two. That tap
 * switches nothing, and the focus stays where it was. */
static void test_return_esc_esc(void)
{
    tabs_esc();
    key(K_ESC);
    CHECK(s_t.returns == 1);
    lv_obj_clean(lv_screen_active());
    sync_group();

    tabs_esc();
    tap_at(900, 700);
    tick(NULL);
    CHECK(focused() == s_t.ret);
    key(K_ESC);
    CHECK(s_t.returns == 1);
    lv_obj_clean(lv_screen_active());
    sync_group();

    lv_obj_t *actions = NULL;
    int returns = 0;
    gfx_topbar(lv_screen_active(), "Notes", &actions);
    lv_obj_t *ret = gfx_return_button(actions, count, &returns);
    lv_obj_t *f = field(lv_screen_active(), 20, 120);
    attach();
    lv_group_focus_obj(f);
    key(K_ESC);
    tick(NULL);
    CHECK(focused() == ret);
    /* Something shows after a touch, but the field is still there: no page switch, and not back into the field,
     * where the next Esc would not leave. */
    tap_at(900, 700);
    gfx_label(panel(lv_screen_active()), "Saved", GFX_F_MD, GFX_C_TEXT);
    tick(NULL);
    CHECK(focused() == ret);
    key(K_ESC);
    CHECK(returns == 1);
}

/* Room Sentry's fields: a tap gives them gfx_kbd_focus(), and their CANCEL handler puts the group's focus on Return to
 * Sentinel before kbd.c does. A tap on a tab and a switch by code move it off; a tap that checks a choice on the same
 * page does not take it back into the field, where the next Esc would not leave. The same when the keys, not Esc,
 * moved it from the field to Return to Sentinel. */
static void sentry_field(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        gfx_kbd_focus(lv_event_get_target_obj(e));
    } else if (lv_event_get_code(e) == LV_EVENT_CANCEL) {
        lv_group_focus_obj(s_t.ret);
    }
}
static void test_return_sentry_field(void)
{
    enum { TAB, CODE, CHOICE, CHOICE_BY_KEYS, CASES };
    for (int how = 0; how < CASES; how++) {
        tabs_page();
        lv_obj_add_event_cb(s_t.f, sentry_field, LV_EVENT_ALL, NULL);
        lv_obj_add_flag(s_t.a_btn, LV_OBJ_FLAG_CHECKABLE);
        attach();
        tap(s_t.f);
        tick(NULL);
        CHECK(focused() == s_t.f);
        if (how == CHOICE_BY_KEYS) {
            lv_group_focus_obj(s_t.ret);
            key(0x4B);
        } else {
            key(K_ESC);
        }
        tick(NULL);
        CHECK(focused() == s_t.ret);
        if (how == TAB) {
            tap(s_t.tab[1]);
        } else if (how == CODE) {
            tabs_show(1);
        } else {
            tap(s_t.a_btn);
            CHECK(lv_obj_has_state(s_t.a_btn, LV_STATE_CHECKED));
        }
        tick(NULL);
        CHECK(focused() != s_t.ret && focused() != s_t.f);
        enter();
        CHECK(s_t.returns == 0);
        key(K_ESC);
        CHECK(s_t.returns == 1);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* The app puts the focus on Return to Sentinel: it stays over a tab switch, whether the call came before the tap or in
 * the tab's own handler. */
static void to_return(lv_event_t *e)
{
    (void)e;
    gfx_kbd_focus(s_t.ret);
}
static void test_return_app_chose(void)
{
    tabs_page();
    attach();
    gfx_kbd_focus(s_t.ret);
    tick(NULL);
    tap(s_t.tab[1]);
    tick(NULL);
    CHECK(focused() == s_t.ret);
    lv_obj_clean(lv_screen_active());
    sync_group();
    tabs_esc();
    lv_obj_add_event_cb(s_t.tab[1], to_return, LV_EVENT_CLICKED, NULL);
    tap(s_t.tab[1]);
    tick(NULL);
    CHECK(focused() == s_t.ret);
}

/* A tap on Return to Sentinel itself still presses it, once. */
static void test_return_tapped(void)
{
    tabs_esc();
    tap(s_t.ret);
    CHECK(s_t.returns == 1);
    tick(NULL);
    tap(s_t.tab[1]);
    tick(NULL);
    tap(s_t.ret);
    CHECK(s_t.returns == 2);
}

/* A dropdown that switches the page: opening it moves nothing, picking does. */
static void test_return_dropdown(void)
{
    tabs_page();
    lv_obj_t *dd = lv_dropdown_create(lv_screen_active());
    lv_dropdown_set_options(dd, "Monitor\nEvents\nAbout");
    lv_obj_set_pos(dd, 700, 100);
    lv_obj_add_event_cb(dd, on_tab_dd, LV_EVENT_VALUE_CHANGED, NULL);
    attach();
    lv_group_focus_obj(s_t.f);
    key(K_ESC);
    tick(NULL);
    tap(dd);
    tick(NULL);
    CHECK(lv_dropdown_is_open(dd));
    CHECK(focused() == s_t.ret);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    lv_obj_update_layout(list);
    lv_area_t a;
    lv_obj_get_coords(list, &a);
    tap_at((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);       /* the middle one */
    CHECK(!lv_obj_has_flag(s_t.pg[1], LV_OBJ_FLAG_HIDDEN));
    tick(NULL);
    CHECK(focused() != s_t.ret);
    enter();
    CHECK(s_t.returns == 0);
}

/* A menu opened with a tap while the focus is on Return to Sentinel. Closed again, the focus is back where it was. An
 * item that switches the page: not on Return to Sentinel. While the menu is up the focus is in it, also when the page
 * under it changes. */
static void test_return_dialog(void)
{
    for (int by_key = 0; by_key < 2; by_key++) {
        for (int to = 0; to < 2; to++) {
            tabs_esc();
            if (!by_key) {
                tap(s_t.a_btn);
            }
            lv_obj_t *d = open_dialog();
            tick(NULL);
            CHECK(focused() && inside(focused(), d));
            if (to) {
                tabs_show(to);
            }
            tick(NULL);
            CHECK(focused() && inside(focused(), d));
            if (by_key) {
                key(K_TAB);
                CHECK(focused() && inside(focused(), d));
            } else {
                tap(lv_obj_get_child(d, 1));
            }
            tick(NULL);
            lv_obj_delete(d);
            tick(NULL);
            CHECK((focused() == s_t.ret) == (to == 0));
            CHECK(focused() && !is_textarea(focused()));
            key(K_ESC);
            CHECK(s_t.returns == 1);
            lv_obj_clean(lv_screen_active());
            sync_group();
        }
    }
}

/* The same with the focus put on Return to Sentinel by hand and a dialog from code, answered with the keys. */
static void test_return_dialog_from_code(void)
{
    tabs_page();
    attach();
    lv_group_focus_obj(s_t.ret);
    key(0x4B);
    lv_obj_t *d = open_dialog();
    gfx_kbd_focus(lv_obj_get_child(d, 1));
    tick(NULL);
    enter();
    tabs_show(1);
    lv_obj_delete(d);
    tick(NULL);
    CHECK(focused() != s_t.ret);
    enter();
    CHECK(s_t.returns == 0);
}

/* Code switches the page after Esc, with no tap: the field's page is gone, so the focus moves as for a focused field.
 * The same when the page is rebuilt, and when the CANCEL handler of the Esc itself switches. */
static void cancel_switches(lv_event_t *e)
{
    (void)e;
    tabs_show(1);
}
static void test_return_code_switch(void)
{
    tabs_esc();
    tabs_show(1);
    tick(NULL);
    CHECK(focused() != s_t.ret);
    enter();
    CHECK(s_t.returns == 0);
    lv_obj_clean(lv_screen_active());
    sync_group();

    tabs_esc();
    lv_obj_clean(s_t.pg[0]);
    button(s_t.pg[0], 0, 0);
    tick(NULL);
    CHECK(focused() != s_t.ret);
    lv_obj_clean(lv_screen_active());
    sync_group();

    tabs_page();
    lv_obj_add_event_cb(s_t.f, cancel_switches, LV_EVENT_CANCEL, NULL);
    attach();
    lv_group_focus_obj(s_t.f);
    key(K_ESC);
    tick(NULL);
    CHECK(focused() != s_t.ret);
    key(K_ESC);
    CHECK(s_t.returns == 1);
}

/* Nobody touched the screen: a list that fills, or a scan that ends, leaves the focus on Return to Sentinel. */
static void test_return_list_fills(void)
{
    tabs_esc();
    for (int i = 0; i < 3; i++) {
        button(s_t.pg[0], 300, i * 80);
    }
    tick(NULL);
    CHECK(focused() == s_t.ret);
    key(K_ESC);
    CHECK(s_t.returns == 1);
}

/* The other tab has only a field: there, as in the other page switches. */
static void test_return_tab_to_field(void)
{
    tabs_esc();
    for (int i = 0; i < 3; i++) {
        lv_obj_add_flag(s_t.tab[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(s_t.pg[0], LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *f = field(panel(lv_screen_active()), 0, 0);
    tick(NULL);
    CHECK(focused() == f);
}

/* The other page has nothing to focus but Return to Sentinel: there, given once and not again at every tick, and on
 * to the content when it shows, also when a dialog was up meanwhile. */
static void test_return_alone(void)
{
    for (int dialog = 0; dialog < 2; dialog++) {
        tabs_esc();
        int focuses = 0;
        lv_obj_add_event_cb(s_t.ret, count, LV_EVENT_FOCUSED, &focuses);
        for (int i = 0; i < 3; i++) {
            lv_obj_add_flag(s_t.tab[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_add_flag(s_t.pg[0], LV_OBJ_FLAG_HIDDEN);
        tick(NULL);
        CHECK(focused() == s_t.ret);
        int once = focuses;
        tick(NULL);
        tick(NULL);
        CHECK(focuses == once);
        lv_obj_t *d = dialog ? open_dialog() : NULL;
        tick(NULL);
        lv_obj_remove_flag(s_t.pg[1], LV_OBJ_FLAG_HIDDEN);
        if (d) {
            tick(NULL);
            lv_obj_delete(d);
        }
        tick(NULL);
        CHECK(focused() == s_t.b_btn);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* A swipe that switches the page. */
static void on_swipe(lv_event_t *e)
{
    (void)e;
    tabs_show(1);
}
static void test_return_swipe(void)
{
    tabs_esc();
    lv_obj_t *scr = lv_screen_active();
    lv_obj_add_event_cb(scr, on_swipe, LV_EVENT_GESTURE, NULL);
    s_ptr.x = 1000;
    s_ptr.y = 700;
    s_ptr.down = true;
    for (int i = 0; i < 12; i++) {
        lv_indev_read(s_ptr_indev);
        s_ptr.x -= 40;
    }
    s_ptr.down = false;
    lv_indev_read(s_ptr_indev);
    lv_obj_remove_event_cb(scr, on_swipe);
    CHECK(!lv_obj_has_flag(s_t.pg[1], LV_OBJ_FLAG_HIDDEN));
    tick(NULL);
    CHECK(focused() != s_t.ret);
    enter();
    CHECK(s_t.returns == 0);
}

/* The keyboard goes with the focus on Return to Sentinel, a tap switches the page, the keyboard is back. Without a
 * switch the focus is back where it was (issue 130). */
static void test_return_keyboard_away(void)
{
    for (int to = 0; to < 2; to++) {
        tabs_esc();
        s_t_present = false;
        tick(NULL);
        CHECK(focused() == NULL);
        tap(s_t.tab[to]);
        s_t_present = true;
        tick(NULL);
        CHECK((focused() == s_t.ret) == (to == 0));
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* A CANCEL handler that deletes the field at once, not its keyboard (an inline edit), and one that does it as the field
 * loses the focus: nothing reads the field afterwards, and the focus is on another control of the page. */
static void deletes_field(lv_event_t *e)
{
    (void)e;
    if (s_t.f) {
        lv_obj_t *f = s_t.f;
        s_t.f = NULL;
        lv_obj_delete(f);
    }
}
static void deletes_field_on_return(lv_event_t *e)
{
    lv_group_focus_obj(s_t.ret);
    deletes_field(e);
}
static void test_return_cancel_deletes_field(void)
{
    for (int how = 0; how < 4; how++) {
        tabs_page();
        lv_obj_t *kb = lv_keyboard_create(lv_screen_active());
        lv_keyboard_set_textarea(kb, s_t.f);
        lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
        if (how == 3) {
            lv_keyboard_set_textarea(kb, NULL);
        }
        lv_obj_add_event_cb(how < 2 ? kb : s_t.f, how == 1 ? deletes_field_on_return : deletes_field,
                            how == 2 ? LV_EVENT_DEFOCUSED : LV_EVENT_CANCEL, NULL);
        attach();
        lv_group_focus_obj(s_t.f);
        key(K_ESC);
        CHECK(s_t.f == NULL);
        CHECK(!s_esc_field);
        tick(NULL);
        CHECK(focused() && focused() != s_t.ret);
        enter();
        CHECK(s_t.returns == 0);
        key(K_ESC);
        CHECK(s_t.returns == 1);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

static void ticks(int n)
{
    while (n-- > 0) {
        tick(NULL);
    }
}

/* A touch counts for RET_LOOKS ticks. A row that a timer adds later does not take the focus, nor one that comes while
 * the finger still scrolls. A page built a moment after the tap, or after a long press, does move it. */
static void test_return_touch_ends(void)
{
    enum { LATE, HELD, KEY, SOON, SOON_AFTER_HOLD, SWIPE, CASES };
    for (int how = 0; how < CASES; how++) {
        tabs_esc();
        s_ptr.x = 900;
        s_ptr.y = 700;
        s_ptr.down = true;
        lv_indev_read(s_ptr_indev);
        if (how == HELD || how == SOON_AFTER_HOLD) {
            ticks(RET_LOOKS + 5);
        }
        if (how == SWIPE) {                 /* the page is switched before the finger is up */
            button(s_t.pg[0], 300, 0);
            s_ptr.down = false;
            lv_indev_read(s_ptr_indev);
        } else if (how != HELD) {
            s_ptr.down = false;
            lv_indev_read(s_ptr_indev);
            ticks(how == LATE ? RET_LOOKS : RET_LOOKS - 1);
        }
        if (how == KEY) {
            key(0x4B);                      /* the ring shows where the focus is: the touch is over */
        }
        CHECK(focused() == s_t.ret);
        if (how != SWIPE) {
            button(s_t.pg[0], 300, 0);
        }
        tick(NULL);
        CHECK((focused() == s_t.ret) == (how <= KEY));
        CHECK(focused() && !is_textarea(focused()));
        s_ptr.down = false;
        lv_indev_read(s_ptr_indev);
        ticks(RET_LOOKS + 2);
        CHECK((focused() == s_t.ret) == (how <= KEY));
        key(K_ESC);
        CHECK(s_t.returns == 1);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* The same for a dialog: a row added long after it closed, or while it is up and nobody uses it, does not take the
 * focus. A page switched by a key in it, as it closes, or a moment after that, does. The field stays on the page. */
static void test_return_dialog_ends(void)
{
    enum { LATE, WHILE_UP, BY_KEY, AS_IT_CLOSES, SOON, CASES };
    for (int how = 0; how < CASES; how++) {
        tabs_esc();
        lv_obj_t *d = open_dialog();
        ticks(RET_LOOKS + 5);
        if (how == BY_KEY) {
            key(K_TAB);
        }
        if (how == WHILE_UP || how == BY_KEY) {
            button(s_t.pg[0], 300, 0);
            ticks(RET_LOOKS + 5);
        }
        if (how == AS_IT_CLOSES) {
            button(s_t.pg[0], 300, 0);
        }
        lv_obj_delete(d);
        ticks(how == LATE ? RET_LOOKS : how == SOON ? RET_LOOKS - 1 : 1);
        if (how == LATE || how == SOON) {
            CHECK(focused() == s_t.ret);
            button(s_t.pg[0], 300, 0);
        }
        tick(NULL);
        CHECK((focused() == s_t.ret) == (how == LATE || how == WHILE_UP));
        CHECK(focused() && !is_textarea(focused()));
        key(K_ESC);
        CHECK(s_t.returns == 1);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* A tap whose handler switches the page, opens a dialog and puts the focus in it, all at once. */
static void switches_and_asks(lv_event_t *e)
{
    (void)e;
    button(s_t.pg[0], 300, 0);              /* the field stays */
    gfx_kbd_focus(lv_obj_get_child(open_dialog(), 1));
}
static void test_return_switch_and_dialog(void)
{
    tabs_esc();
    lv_obj_add_event_cb(s_t.a_btn, switches_and_asks, LV_EVENT_CLICKED, NULL);
    tap(s_t.a_btn);
    ticks(RET_LOOKS + 5);
    CHECK(focused() && !on_page(focused()));
    lv_obj_clean(lv_layer_top());
    tick(NULL);
    CHECK(focused() && focused() != s_t.ret && !is_textarea(focused()));
}

/* The keyboard is away: the touch ends there too, and a switch it made is remembered. */
static void test_return_away_ends(void)
{
    for (int late = 0; late < 2; late++) {
        tabs_esc();
        s_t_present = false;
        tick(NULL);
        tap_at(900, 700);
        ticks(late ? RET_LOOKS + 1 : 1);
        button(s_t.pg[0], 300, 0);
        ticks(RET_LOOKS + 1);
        s_t_present = true;
        tick(NULL);
        CHECK((focused() == s_t.ret) == late);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* A control that reads keys (a console, a PIN pad) stays over the tabs. The focus goes to another control of the
 * page, not back to Return to Sentinel; to the key reader itself when there is nothing else. */
static void on_pad_key(lv_event_t *e) { (void)e; }
static void test_return_keys_over_tabs(void)
{
    for (int field_stays = 0; field_stays < 2; field_stays++) {
        tabs_page();
        lv_obj_t *pad = button(lv_screen_active(), 20, 500);
        lv_obj_add_event_cb(pad, on_pad_key, LV_EVENT_KEY, NULL);
        if (field_stays) {
            lv_obj_set_parent(s_t.f, lv_screen_active());
            lv_obj_set_pos(s_t.f, 700, 500);
        }
        attach();
        lv_group_focus_obj(s_t.f);
        key(K_ESC);
        tick(NULL);
        CHECK(focused() == s_t.ret);
        tap(s_t.tab[1]);
        CHECK(lv_obj_has_state(s_t.tab[1], LV_STATE_CHECKED));
        tick(NULL);
        CHECK(focused() && focused() != s_t.ret && focused() != pad && focused() != s_t.f);
        enter();
        CHECK(s_t.returns == 0);
        key(K_ESC);
        CHECK(s_t.returns == 1);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
    tabs_page();
    lv_obj_t *pad = button(lv_screen_active(), 20, 500);
    lv_obj_add_event_cb(pad, on_pad_key, LV_EVENT_KEY, NULL);
    attach();
    lv_group_focus_obj(s_t.f);
    key(K_ESC);
    for (int i = 0; i < 3; i++) {
        lv_obj_add_flag(s_t.tab[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(s_t.pg[0], LV_OBJ_FLAG_HIDDEN);
    tick(NULL);
    CHECK(focused() == pad);
}

/* Only the field Esc was pressed in and Return to Sentinel, and the page changes as a dialog closes: the field is new
 * to the group then, but nothing was switched. Not back into it. */
static void test_return_dialog_field_stays(void)
{
    lv_obj_t *actions = NULL;
    int returns = 0;
    gfx_topbar(lv_screen_active(), "Notes", &actions);
    lv_obj_t *ret = gfx_return_button(actions, count, &returns);
    lv_obj_t *f = field(lv_screen_active(), 20, 120);
    attach();
    lv_group_focus_obj(f);
    key(K_ESC);
    lv_obj_t *d = open_dialog();
    tick(NULL);
    gfx_label(panel(lv_screen_active()), "Saved", GFX_F_MD, GFX_C_TEXT);
    lv_obj_delete(d);
    tick(NULL);
    CHECK(focused() == ret);
    s_dirty = true;                         /* nor at the next rebuild of the group */
    tick(NULL);
    CHECK(focused() == ret);
    key(K_ESC);
    CHECK(returns == 1);
}

/* A dialog's item opens a sub-page with a Back: there, as in the other page switches, not on what is next to Return to
 * Sentinel. */
static void test_return_dialog_to_back(void)
{
    tabs_esc();
    lv_obj_t *d = open_dialog();
    tick(NULL);
    gfx_kbd_mark_escape(s_t.b_btn);
    tabs_show(1);
    lv_obj_delete(d);
    tick(NULL);
    CHECK(focused() == s_t.b_btn);
}

/* No keyboard: taps on tabs focus nothing, draw no ring, and press what they press. */
static void test_return_touch_only(void)
{
    tabs_page();
    tick(NULL);
    tap(s_t.f);
    tap(s_t.tab[1]);
    tick(NULL);
    tap(s_t.b_btn);
    tap(s_t.tab[2]);
    tick(NULL);
    CHECK(s_t.tabs == 2 && s_t.b_clicks == 1 && s_t.returns == 0);
    CHECK(rings() == 0 && !has_state(s_t.ret) && lv_group_get_obj_count(s_group) == 0);
    tap(s_t.ret);
    CHECK(s_t.returns == 1);
}

/* ---- issue 151: a key never acts on a control that no ring marks */

static const char *kbd_status(void)
{
    char cmd[] = "kbd";
    char *argv[] = {cmd};
    s_console[0] = 0;
    cmd_kbd(1, argv);
    return s_console;
}
static bool ring_on(void) { return strstr(kbd_status(), "outline shown") != NULL; }

/* Two buttons and a field; the focus is on b[0]. */
static int s_m_clicks[2], s_m_ready;
static void marked_page(lv_obj_t *b[2], lv_obj_t **ta)
{
    lv_obj_t *scr = lv_screen_active();
    *ta = field(scr, 20, 20);
    lv_obj_add_event_cb(*ta, count, LV_EVENT_READY, &s_m_ready);
    s_m_clicks[0] = s_m_clicks[1] = s_m_ready = 0;
    for (int i = 0; i < 2; i++) {
        b[i] = button(scr, 20 + i * 300, 120);
        lv_obj_add_event_cb(b[i], count, LV_EVENT_CLICKED, &s_m_clicks[i]);
    }
    attach();
    gfx_kbd_focus(b[0]);
    tick(NULL);
}

/* After a tap the first Enter or Space shows the ring, the next one presses. The tap itself presses what it hits. */
static void test_marked_after_tap(void)
{
    static const uint8_t keys[] = {K_ENTER, K_KP_ENTER, K_SPACE};
    for (size_t i = 0; i < sizeof(keys); i++) {
        lv_obj_t *b[2], *ta;
        marked_page(b, &ta);
        key(keys[i]);
        CHECK(s_m_clicks[0] == 1 && ring_on());             /* no tap: at once */
        tap(b[1]);
        tick(NULL);
        CHECK(s_m_clicks[1] == 1 && focused() == b[0] && !ring_on());
        key(keys[i]);
        CHECK(s_m_clicks[0] == 1 && focused() == b[0] && ring_on());
        key(keys[i]);
        CHECK(s_m_clicks[0] == 2 && s_m_clicks[1] == 1);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* Keys that move the focus are not used up: they show the ring where they put it, and Enter acts there. */
static void test_marked_by_moving(void)
{
    static const uint8_t keys[] = {K_TAB, K_RIGHT};
    for (size_t i = 0; i < sizeof(keys); i++) {
        lv_obj_t *b[2], *ta;
        marked_page(b, &ta);
        tap_at(900, 600);
        key(keys[i]);
        CHECK(focused() == b[1] && ring_on());
        key(K_ENTER);
        CHECK(s_m_clicks[1] == 1 && s_m_clicks[0] == 0);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* Space repeats while it is held: the press that showed the ring does not act a moment later. */
static void test_marked_space_held(void)
{
    lv_obj_t *b[2], *ta;
    marked_page(b, &ta);
    tap_at(900, 600);
    s_q[s_qt++ % 32] = (board_kbd_event_t){.keycode = K_SPACE};
    for (int t = 0; t < 20; t++) {
        lv_indev_read(s_indev);
        lv_indev_read(s_indev);
        s_now += 50000;
    }
    CHECK(s_m_clicks[0] == 0 && ring_on());
    s_q[s_qt++ % 32] = (board_kbd_event_t){.keycode = 0};
    lv_indev_read(s_indev);
    s_now = 0;
}

/* Text fields: Enter is the field's after a tap into it, and after a tap beside it while typing. */
static void test_marked_text_field(void)
{
    lv_obj_t *b[2], *ta;
    marked_page(b, &ta);
    tap(ta);
    key(0x04);
    key(K_ENTER);
    CHECK(!strcmp(lv_textarea_get_text(ta), "a") && s_m_ready == 1);
    tap(ta);
    key(K_ENTER);
    CHECK(s_m_ready == 2);
    tap_at(900, 600);
    key(K_ENTER);
    CHECK(s_m_ready == 3 && s_m_clicks[0] == 0 && s_m_clicks[1] == 0);
}

/* A control that reads keys itself (a PIN pad, a terminal that hands Enter back) gets the first one, too. */
static bool raw_hands_back(lv_obj_t *o, uint8_t usage, uint8_t mod, void *arg)
{
    (void)o; (void)usage; (void)mod; (void)arg;
    return false;
}
static void test_marked_key_readers(void)
{
    for (int raw = 0; raw < 2; raw++) {
        lv_obj_t *b[2], *ta;
        int keys = 0;
        marked_page(b, &ta);
        if (raw) {
            gfx_kbd_set_raw(b[0], raw_hands_back, NULL);
        } else {
            lv_obj_add_event_cb(b[0], count, LV_EVENT_KEY, &keys);
        }
        tick(NULL);
        tap_at(900, 600);
        key(K_ENTER);
        CHECK(raw ? s_m_clicks[0] == 1 : keys == 1);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* `kbd` prints no key that went to a control with raw keys: it may be a password for another computer. */
static void test_raw_keys_hidden(void)
{
    lv_obj_t *b[2], *ta;
    marked_page(b, &ta);
    s_hist_n = 1;
    s_secret_us = -1000000;             /* no secret key so far: the clock here starts at 0 */
    CHECK(strstr(kbd_status(), "code 0x04") && !strstr(kbd_status(), "hidden:"));
    gfx_kbd_set_raw(b[0], raw_hands_back, NULL);
    CHECK(!strstr(kbd_status(), "code 0x04") && strstr(kbd_status(), "hidden:"));
    gfx_kbd_set_raw(b[0], NULL, NULL);
    CHECK(strstr(kbd_status(), "code 0x04"));
    s_hist_n = 0;
    lv_obj_clean(lv_screen_active());
    sync_group();
}

/* A dialog opened with a tap on a default button of the app's: the first Enter shows the ring, the second answers.
 * Opened with a key, the ring is there and one Enter answers. A dialog with a field: Enter is the field's OK at once. */
static void test_marked_dialog(void)
{
    for (int touch = 0; touch < 2; touch++) {
        lv_obj_t *b[2], *ta;
        int ok = 0, ready = 0;
        marked_page(b, &ta);
        if (touch) {
            tap(b[1]);
        } else {
            key(K_ENTER);
        }
        lv_obj_t *d = lv_obj_create(lv_layer_top());
        lv_obj_set_size(d, 600, 300);
        lv_obj_t *yes = button(d, 0, 100);
        lv_obj_add_event_cb(yes, count, LV_EVENT_CLICKED, &ok);
        gfx_kbd_focus(yes);
        tick(NULL);
        CHECK(focused() == yes);
        key(K_ENTER);
        CHECK(ok == !touch && ring_on());
        key(K_ENTER);
        CHECK(ok == 2 - touch);
        lv_obj_delete(d);
        tick(NULL);
        if (touch) {
            tap(b[1]);
        }
        d = open_dialog();
        lv_obj_add_event_cb(lv_obj_get_child(d, 0), count, LV_EVENT_READY, &ready);
        tick(NULL);
        key(K_ENTER);
        CHECK(ready == 1);
        lv_obj_delete(d);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

/* Esc is not used up: after a tap one press closes the dialog, and one leaves the page. */
static void test_marked_esc(void)
{
    lv_obj_t *b[2], *ta;
    int esc = 0;
    marked_page(b, &ta);
    gfx_kbd_mark_escape(b[1]);
    lv_obj_add_event_cb(b[1], count, LV_EVENT_CLICKED, &esc);
    tap_at(900, 600);
    key(K_ESC);
    CHECK(esc == 1);
}

/* Arrows that change a value (a slider, a roller) wait for the ring as well. */
static void test_marked_values(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *sl = lv_slider_create(scr), *ro = lv_roller_create(scr);
    lv_obj_set_pos(sl, 20, 20);
    lv_obj_set_pos(ro, 20, 200);
    lv_roller_set_options(ro, "a\nb\nc", LV_ROLLER_MODE_NORMAL);
    lv_slider_set_value(sl, 50, LV_ANIM_OFF);
    attach();
    gfx_kbd_focus(sl);
    tap_at(900, 600);
    key(K_RIGHT);
    CHECK(lv_slider_get_value(sl) == 50 && focused() == sl && ring_on());
    key(K_RIGHT);
    CHECK(lv_slider_get_value(sl) == 55);
    gfx_kbd_focus(ro);
    tap_at(900, 600);
    key(K_DOWN);
    CHECK(lv_roller_get_selected(ro) == 0 && focused() == ro);
    key(K_DOWN);
    CHECK(lv_roller_get_selected(ro) == 1);
}

/* A tap opened the focused dropdown: its list is in front, so Enter picks from it at once. Closed, it waits. */
static void test_marked_dropdown(void)
{
    lv_obj_t *dd = lv_dropdown_create(lv_screen_active());
    lv_dropdown_set_options(dd, "a\nb\nc");
    attach();
    gfx_kbd_focus(dd);
    tick(NULL);
    tap(dd);
    CHECK(lv_dropdown_is_open(dd));
    key(K_DOWN);
    tap_at(900, 600);
    CHECK(lv_dropdown_is_open(dd));
    key(K_ENTER);
    CHECK(!lv_dropdown_is_open(dd) && lv_dropdown_get_selected(dd) == 1);
    tap_at(900, 600);
    key(K_ENTER);
    CHECK(!lv_dropdown_is_open(dd));
    key(K_ENTER);
    CHECK(lv_dropdown_is_open(dd));
    lv_dropdown_close(dd);
}

/* A matrix: LVGL leaves the button that was tapped chosen, with no outline. The first Enter does not press it again. */
static void test_marked_matrix(void)
{
    static const char *map[] = {"1", "2", "3", ""};
    lv_obj_t *m = lv_buttonmatrix_create(lv_screen_active());
    int n = 0;
    lv_buttonmatrix_set_map(m, map);
    lv_obj_add_event_cb(m, count, LV_EVENT_VALUE_CHANGED, &n);
    attach();
    gfx_kbd_focus(m);
    tick(NULL);
    tap(m);
    CHECK(n == 1 && lv_buttonmatrix_get_selected_button(m) == 1);
    key(K_ENTER);
    CHECK(n == 1 && ring_on());
    key(K_ENTER);
    CHECK(n == 2 && lv_buttonmatrix_get_selected_button(m) == 1);
}

/* The touch scrolled the focused row away: the first Enter brings it back into view. */
static void test_marked_scrolled_away(void)
{
    lv_obj_t *list = lv_obj_create(lv_screen_active());
    int n = 0;
    lv_obj_set_size(list, 600, 300);
    for (int i = 0; i < 20; i++) {
        button(list, 0, i * 80);
    }
    lv_obj_t *row = lv_obj_get_child(list, 0);
    lv_obj_add_event_cb(row, count, LV_EVENT_CLICKED, &n);
    attach();
    gfx_kbd_focus(row);
    tick(NULL);
    tap_at(900, 600);
    lv_obj_scroll_to_y(list, 800, LV_ANIM_OFF);
    CHECK(!lv_obj_is_visible(row));
    key(K_ENTER);
    lv_anim_refr_now();
    for (int i = 0; i < 100 && !lv_obj_is_visible(row); i++) {
        lv_tick_inc(20);
        lv_timer_handler();
    }
    CHECK(n == 0 && focused() == row && lv_obj_is_visible(row));
}

/* A full-screen view: a ring around it would be outside the screen, so Enter does not wait for one. */
static void test_marked_full_screen_view(void)
{
    lv_obj_t *v = lv_obj_create(lv_screen_active());
    int n = 0;
    lv_obj_set_size(v, W, H);
    lv_obj_add_event_cb(v, count, LV_EVENT_CLICKED, &n);
    attach();
    CHECK(focused() == v);
    tap(v);
    key(K_ENTER);
    CHECK(n == 2);
}

/* No A164: a remote keyboard's ring is gone a minute after its last key. Its next Enter shows it, whether kbd.c's tick
 * or the key comes first, and the one after it acts. An A164 shows the ring as it attaches, so one Enter is enough. */
static void test_marked_remote(void)
{
    for (int tick_first = 0; tick_first < 2; tick_first++) {
        lv_obj_t *b[2], *ta;
        marked_page(b, &ta);
        s_t_present = false;
        tick(NULL);
        CHECK(lv_group_get_obj_count(s_group) == 0);
        s_remote_until = s_now + REMOTE_HOLD_US;
        if (tick_first) {
            tick(NULL);
        }
        key(K_ENTER);
        CHECK(s_m_clicks[0] == 0 && focused() == b[0] && ring_on());
        tick(NULL);
        key(K_ENTER);
        CHECK(s_m_clicks[0] == 1);
        s_remote_until = 0;
        tick(NULL);
        attach();
        key(K_ENTER);
        CHECK(s_m_clicks[0] == 2);
        lv_obj_clean(lv_screen_active());
        sync_group();
    }
}

int main(void)
{
    lv_init();
    lv_display_t *disp = lv_display_create(W, H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp, flush_cb);
    gfx_theme_apply(disp);                      /* as gfx_init(): the Sentinel theme, for the pictures */
    s_ptr_indev = lv_indev_create();            /* the touch screen, before gfx_kbd_init() as in gfx_init() */
    lv_indev_set_type(s_ptr_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_ptr_indev, ptr_read);
    lv_indev_set_display(s_ptr_indev, disp);
    gfx_kbd_init(disp);

    void (*cases[])(void) = {test_close_returns_to_page_focus, test_close_to_opener, test_opener_before_delete,
                             test_stale_app_focus_does_not_win, test_tap_moves_focus, test_tap_leaves_osk,
                             test_osk_comes_back, test_osk_comes_back_second_field, test_osk_always_there, test_osk_app_hid_it, test_osk_app_unbinds_after, test_osk_page_switched, test_osk_deleted,
                             test_tap_then_other_dialog, test_esc_contract, test_esc_page_field, test_dropdown, test_esc_timelapse_shape,
                             test_one_ring_after_esc, test_return_button, test_return_button_default, test_explicit_mark_beats_return,
#ifndef KBD_TEST_OLD_THEME
                             test_form_dialog, test_list_rows,
#endif
#ifndef KBD_TEST_OLD_THEME
                             test_kbd_names_list_row,
#endif
                             test_resume_where_it_was, test_resume_app_focus, test_resume_esc_control,
                             test_resume_field_stays, test_resume_dialog, test_attach_default_unchanged,
                             test_busy_field, test_busy_header_button, test_busy_return_only, test_busy_space_held,
                             test_list_rebuilt_field, test_list_rebuilt, test_dialog_opener_disabled, test_dialog_before_page,
                             test_same_address_not_in_group,
                             test_switch_passes_return_over,
                             test_switch_goes_to_back,
                             test_switch_only_return,
                             test_switch_loading_page,
                             test_switch_loading_app_focus,
                             test_hides_itself,
                             test_hides_and_returns,
                             test_hides_leaves_back,
                             test_switch_to_matrix,
                             test_switch_keeps_scroll,
                             test_switch_goes_to_app_focus,
                             test_switch_without_escape,
                             test_switch_disabled_and_deleted,
                             test_switch_after_dialog,
                             test_switch_to_keys_page,
                             test_rebuild_keeps_dropdown_open,
                             test_return_tab_tap, test_return_tab_tap_enter_at_once, test_return_by_hand_tab_tap,
                             test_return_tab_same_controls, test_return_sentry_field, test_return_esc_esc, test_return_app_chose, test_return_tapped,
                             test_return_dropdown, test_return_dialog, test_return_dialog_from_code,
                             test_return_code_switch, test_return_list_fills, test_return_tab_to_field, test_return_alone,
                             test_return_swipe, test_return_cancel_deletes_field, test_return_touch_ends, test_return_dialog_ends,
                             test_return_switch_and_dialog, test_return_away_ends, test_return_keys_over_tabs, test_return_dialog_field_stays,
                             test_return_dialog_to_back, test_return_keyboard_away, test_return_touch_only,
                             test_marked_after_tap, test_marked_by_moving, test_marked_space_held, test_marked_text_field,
                             test_marked_key_readers, test_raw_keys_hidden, test_marked_dialog, test_marked_esc, test_marked_values,
                             test_marked_dropdown, test_marked_matrix, test_marked_scrolled_away,
                             test_marked_full_screen_view, test_marked_remote,
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        /* A fresh page for each case: the screen's children and the top layer go, the group is rebuilt. */
        lv_obj_clean(lv_screen_active());
        lv_obj_clean(lv_layer_top());
        lv_group_remove_all_objs(s_group);
        s_scope = NULL;
        s_ncands = 0;
        s_dirty = true;
        s_page_focus = s_app_focus = s_resume_focus = s_init_focus = NULL;
        s_page_lost = false;
        s_resuming = false;
        s_focus_lost = false;
        s_t_present = s_connected = false;
        s_qh = s_qt = 0;
        ring_show(true);
        cases[i]();
    }
    return DONE();
}
