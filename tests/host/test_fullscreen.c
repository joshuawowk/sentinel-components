/*
 * sapp_gfx's way out of a full-screen view (fullscreen.c, gfx_fullscreen_bar) on LVGL 9.4.0 built for the PC,
 * with the real kbd.c (included, as in test_kbd_sync.c), theme.c and return_btn.c. Taps go through a pointer
 * input device and keys through a fake board_kbd_get() queue read by kbd.c's own read_cb; time moves with
 * lv_tick_inc().
 *
 * Each case builds a screen with one full-screen view and checks: Esc or a tap shows the header with the focus
 * on Return to Sentinel; a second Esc, Enter or a tap on it leaves; any other key, a tap on the picture or 3 s
 * with no input hide it; Tab reaches the app's own header button; the change callback; a peek while the view
 * is not in front; deleting the view.
 */
#include <stdarg.h>
#include <sys/wait.h>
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
static uint32_t s_key_age;              /* of the one key in the history, an 'a'; 0: none */
int board_kbd_history(board_kbd_event_t *out, uint32_t *age_ms, int max)
{
    if (!s_key_age || max < 1) {
        return 0;
    }
    out[0] = (board_kbd_event_t){.keycode = 0x04};
    age_ms[0] = s_key_age;
    return 1;
}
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
/* return_btn.c's default action: ends the process with 42 in a child made for it, 3 anywhere else. */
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

/* ---- input ---- */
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

static void tap_at(int32_t x, int32_t y)
{
    s_ptr.x = x;
    s_ptr.y = y;
    s_ptr.down = true;
    lv_indev_read(s_ptr_indev);
    s_ptr.down = false;
    lv_indev_read(s_ptr_indev);
}

static void tap(lv_obj_t *o)
{
    lv_obj_update_layout(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    tap_at((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
}

static void key(uint8_t code)
{
    s_q[s_qt++ % 32] = (board_kbd_event_t){.modifier = 0, .keycode = code};
    s_q[s_qt++ % 32] = (board_kbd_event_t){.modifier = 0, .keycode = 0};
    for (int i = 0; i < 4; i++) {
        lv_indev_read(s_indev);
    }
    lv_timer_handler();
}

/* Time passes with no input: the slide finishes, the helper's check runs. */
static void wait_ms(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 50) {
        lv_tick_inc(50);
        lv_timer_handler();
    }
}

static void attach(void)
{
    s_t_present = true;
    tick(NULL);
}

static lv_obj_t *focused(void) { return lv_group_get_focused(s_group); }

enum { K_A = 0x04, K_X = 0x1b };

/* gfx_video.c's side: the rows a full-screen header covers, for a video window under it. */
static int32_t s_hdr = -1;
void vid_header(int32_t rows) { s_hdr = rows; }

/* ---- the view ---- */
static int s_left, s_other, s_shows, s_hides;
static void on_leave(lv_event_t *e) { (*(int *)lv_event_get_user_data(e))++; }
static void on_other(lv_event_t *e) { (void)e; s_other++; }
static void on_change(bool shown, void *user)
{
    CHECK(user == &s_shows);
    if (shown) {
        s_shows++;
    } else {
        s_hides++;
    }
}

static lv_obj_t *s_view, *s_bar, *s_actions;

/* A screen whose whole area is the picture, with the header helper; the keyboard attached. */
static void make_view(void)
{
    s_left = s_other = s_shows = s_hides = 0;
    s_view = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_view);
    lv_obj_set_size(s_view, W, H);
    s_bar = gfx_fullscreen_bar(s_view, "Camera 1", &s_actions, on_leave, &s_left);
    gfx_fullscreen_on_change(s_bar, on_change, &s_shows);
    attach();
    wait_ms(100);
}

static lv_obj_t *ret_btn(void) { return lv_obj_get_child(s_actions, -1); }

static bool bar_visible(void) { return !lv_obj_has_flag(s_bar, LV_OBJ_FLAG_HIDDEN); }

static void test_hidden_at_start(void)
{
    make_view();
    CHECK(s_bar && lv_obj_get_parent(s_bar) == lv_layer_top());
    CHECK(!bar_visible());
    CHECK(!gfx_fullscreen_shown(s_bar));
    CHECK(front_scope() == lv_screen_active());
    lv_obj_t *ret = ret_btn();
    lv_obj_t *label = lv_obj_get_child(ret, 0);
    CHECK(strstr(lv_label_get_text(label), "Return to Sentinel") != NULL);
}

/* Esc shows it, focused on Return to Sentinel; a second Esc leaves. */
static void test_esc_esc_leaves(void)
{
    make_view();
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(s_bar));
    CHECK(bar_visible());
    CHECK(s_shows == 1 && s_left == 0);
    sync_group();
    CHECK(front_scope() == s_bar);
    CHECK(focused() == ret_btn());
    wait_ms(300);                                   /* slid all the way in */
    CHECK(lv_obj_get_y(s_bar) == 0);
    key(K_ESC);
    CHECK(s_left == 1);
    CHECK(!gfx_fullscreen_shown(s_bar));            /* the header goes before what the button opens */
    CHECK(s_hides == 1);
}

/* Esc, then Enter on the focused Return to Sentinel, leaves too. */
static void test_esc_enter_leaves(void)
{
    make_view();
    key(K_ESC);
    key(K_ENTER);
    CHECK(s_left == 1);
}

/* A tap shows it; a tap on Return to Sentinel leaves. */
static void test_tap_tap_leaves(void)
{
    make_view();
    tap_at(640, 400);
    CHECK(gfx_fullscreen_shown(s_bar));
    wait_ms(200);
    tap(ret_btn());
    CHECK(s_left == 1);
}

/* A tap on the picture while it shows hides it; a tap on the header's empty part does not. */
static void test_tap_picture_hides(void)
{
    make_view();
    tap_at(640, 400);
    wait_ms(200);
    tap_at(300, 36);                                /* the title */
    CHECK(gfx_fullscreen_shown(s_bar));
    tap_at(640, 400);
    CHECK(!gfx_fullscreen_shown(s_bar));
    CHECK(s_left == 0 && s_hides == 1);
    tap_at(640, 400);                               /* and back */
    CHECK(gfx_fullscreen_shown(s_bar));
}

/* Any other key hides it and is used up; the next Esc shows it again (it does not leave). */
static void test_other_key_hides(void)
{
    make_view();
    key(K_ESC);
    key(K_A);
    CHECK(!gfx_fullscreen_shown(s_bar));
    CHECK(!bar_visible());
    CHECK(s_left == 0);
    sync_group();
    CHECK(front_scope() == lv_screen_active());
    key(K_X);
    CHECK(!gfx_fullscreen_shown(s_bar));
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(s_bar));
    CHECK(s_left == 0);
    CHECK(s_shows == 2 && s_hides == 1);
}

/* 3 s with no input hide it; a key in between (Tab) starts the 3 s again. */
static void test_timeout(void)
{
    make_view();
    key(K_ESC);
    wait_ms(2000);
    CHECK(gfx_fullscreen_shown(s_bar));
    wait_ms(1100);
    CHECK(!gfx_fullscreen_shown(s_bar));
    CHECK(s_hides == 1 && s_left == 0);

    key(K_ESC);
    wait_ms(2000);
    key(K_TAB);                                     /* navigation: keeps it */
    CHECK(gfx_fullscreen_shown(s_bar));
    wait_ms(2500);
    CHECK(gfx_fullscreen_shown(s_bar));
    wait_ms(600);
    CHECK(!gfx_fullscreen_shown(s_bar));

    gfx_fullscreen_timeout(s_bar, 5000);
    key(K_ESC);
    wait_ms(4000);
    CHECK(gfx_fullscreen_shown(s_bar));
    wait_ms(1100);
    CHECK(!gfx_fullscreen_shown(s_bar));
}

/* The app's own header button, added after the helper made Return to Sentinel: Return stays right-most and
 * focused; Tab reaches the app's button, Enter presses it and the header hides. */
static void test_app_button(void)
{
    make_view();
    lv_obj_t *grid = gfx_button(s_actions, LV_SYMBOL_LEFT "  Cameras", GFX_BTN_NORMAL, on_other, NULL);
    key(K_ESC);
    CHECK(lv_obj_get_index(grid) == 0);
    lv_obj_t *ret = ret_btn();
    CHECK(ret != grid);
    CHECK(focused() == ret);
    lv_obj_update_layout(s_bar);
    lv_area_t a, b;
    lv_obj_get_coords(grid, &a);
    lv_obj_get_coords(ret, &b);
    CHECK(b.x2 == W - GFX_PAD - 1);                 /* right edge at 1256 (x2 is inclusive) */
    CHECK(a.x2 < b.x1);
    key(K_TAB);
    CHECK(focused() == grid);
    CHECK(gfx_fullscreen_shown(s_bar));
    key(K_ENTER);
    CHECK(s_other == 1 && s_left == 0);
    CHECK(!gfx_fullscreen_shown(s_bar));
    key(K_ESC);                                     /* shows again with the focus back on Return */
    CHECK(focused() == ret);
}

/* A view that reads taps and keys itself (LVGL paused) shows it with gfx_fullscreen_peek(); a peek while it
 * shows only restarts the 3 s. */
static void test_peek(void)
{
    make_view();
    wait_ms(5000);                                  /* a long time with no input, as while LVGL is paused */
    gfx_fullscreen_peek(s_bar);
    CHECK(gfx_fullscreen_shown(s_bar) && s_shows == 1);
    wait_ms(200);
    CHECK(gfx_fullscreen_shown(s_bar));             /* the 3 s start at the peek */
    wait_ms(2500);
    gfx_fullscreen_peek(s_bar);
    wait_ms(2500);
    CHECK(gfx_fullscreen_shown(s_bar) && s_shows == 1);
    gfx_fullscreen_hide(s_bar);
    CHECK(!gfx_fullscreen_shown(s_bar) && s_hides == 1);
    gfx_fullscreen_hide(s_bar);
    CHECK(s_hides == 1);
}

/* Not in front (another screen loaded, or the view hidden): a peek does nothing, and a header that shows
 * goes when its screen does. */
static void test_not_in_front(void)
{
    make_view();
    lv_obj_t *home = lv_screen_active();
    lv_obj_t *other = lv_obj_create(NULL);
    lv_screen_load(other);
    gfx_fullscreen_peek(s_bar);
    CHECK(!gfx_fullscreen_shown(s_bar));
    lv_screen_load(home);
    gfx_fullscreen_peek(s_bar);
    CHECK(gfx_fullscreen_shown(s_bar));
    lv_screen_load(other);
    wait_ms(200);
    CHECK(!gfx_fullscreen_shown(s_bar));
    lv_screen_load(home);
    lv_obj_delete(other);
    lv_obj_add_flag(s_view, LV_OBJ_FLAG_HIDDEN);
    gfx_fullscreen_peek(s_bar);
    CHECK(!gfx_fullscreen_shown(s_bar));
}

/* Deleting the view deletes the header, also while it shows (its timer goes with it). */
static void test_delete(void)
{
    make_view();
    uint32_t n = lv_obj_get_child_count(lv_layer_top());
    key(K_ESC);
    lv_obj_delete(s_view);
    CHECK(lv_obj_get_child_count(lv_layer_top()) == n - 1);
    wait_ms(4000);                                  /* no timer left to fire on freed memory */
    CHECK(gfx_fullscreen_shown(NULL) == false);
    s_view = s_bar = NULL;
}

/* With no leave callback, Esc Esc goes to sapp_return_to_launcher() (in a child process). */
static void test_default_leave(void)
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        s_child = true;
        alarm(10);
        lv_obj_t *v = lv_obj_create(lv_screen_active());
        lv_obj_set_size(v, W, H);
        gfx_fullscreen_bar(v, "Game", NULL, NULL, NULL);
        attach();
        key(K_ESC);
        key(K_ESC);
        _exit(0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 42);
}

/* Return to Sentinel that goes back to the app's previous screen: its callback deletes the view (and with it
 * the header and the button being pressed), by Esc and by a tap. */
static void on_leave_delete(lv_event_t *e)
{
    (void)e;
    s_left++;
    lv_obj_delete(s_view);
    s_view = s_bar = NULL;
}

static void test_leave_deletes_view(void)
{
    for (int by_tap = 0; by_tap < 2; by_tap++) {
        s_left = 0;
        uint32_t n = lv_obj_get_child_count(lv_layer_top());
        s_view = lv_obj_create(lv_screen_active());
        lv_obj_set_size(s_view, W, H);
        s_bar = gfx_fullscreen_bar(s_view, "Camera 2", &s_actions, on_leave_delete, NULL);
        attach();
        key(K_ESC);
        lv_obj_t *ret = ret_btn();
        if (by_tap) {
            wait_ms(300);
            tap(ret);
        } else {
            key(K_ESC);
        }
        CHECK(s_left == 1);
        CHECK(s_view == NULL);
        CHECK(lv_obj_get_child_count(lv_layer_top()) == n);
        wait_ms(4000);
        sync_group();
        CHECK(front_scope() == lv_screen_active());
        key(K_ESC);                                 /* nothing left to press: no crash */
    }
}

/* A paused view reads the tap itself and peeks while the finger is still down; when LVGL then sees the finger
 * lift, that is not a tap on the picture (it would hide the header at once). The next tap is. */
static void test_peek_finger_down(void)
{
    make_view();
    s_ptr.x = 640;
    s_ptr.y = 500;
    s_ptr.down = true;
    lv_indev_read(s_ptr_indev);
    gfx_fullscreen_peek(s_bar);
    lv_indev_read(s_ptr_indev);
    s_ptr.down = false;
    lv_indev_read(s_ptr_indev);
    lv_timer_handler();
    CHECK(gfx_fullscreen_shown(s_bar));
    CHECK(s_hides == 0);
    wait_ms(200);
    tap_at(640, 500);
    CHECK(!gfx_fullscreen_shown(s_bar));

    /* The same with LVGL seeing the finger only after the peek (it was paused until then). */
    gfx_fullscreen_peek(s_bar);
    wait_ms(50);
    s_ptr.down = true;
    lv_indev_read(s_ptr_indev);
    wait_ms(400);                                   /* held a while */
    s_ptr.down = false;
    lv_indev_read(s_ptr_indev);
    lv_timer_handler();
    CHECK(gfx_fullscreen_shown(s_bar));
}

/* The view may be the screen itself: a tap and Esc show the header, Esc again leaves, and a screen deleted
 * with its header shown takes the header along. */
static void test_view_is_screen(void)
{
    s_left = 0;
    lv_obj_t *home = lv_screen_active();
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_screen_load(scr);
    uint32_t n = lv_obj_get_child_count(lv_layer_top());
    lv_obj_t *bar = gfx_fullscreen_bar(scr, "Game", NULL, on_leave, &s_left);
    attach();
    tap_at(640, 400);
    CHECK(gfx_fullscreen_shown(bar));
    tap_at(640, 400);                               /* a double tap: the second is the same touch */
    CHECK(gfx_fullscreen_shown(bar));
    wait_ms(200);
    tap_at(640, 400);
    CHECK(!gfx_fullscreen_shown(bar));
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(bar));
    key(K_ESC);
    CHECK(s_left == 1);
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(bar));
    lv_screen_load(home);
    lv_obj_delete(scr);
    CHECK(lv_obj_get_child_count(lv_layer_top()) == n);
    wait_ms(4000);
}

/* Taps that are input (a PC's mouse): with GFX_FS_TOUCH_TOP only a tap in the top 24 px shows the header, and Esc
 * still does; with 0 no tap does. gfx_fullscreen_touch_peeks() answers a view that reads touch itself. */
static void test_touch_modes(void)
{
    make_view();
    gfx_fullscreen_touch(s_bar, GFX_FS_TOUCH_TOP);
    tap_at(640, 400);
    CHECK(!gfx_fullscreen_shown(s_bar));
    tap_at(640, 10);
    CHECK(gfx_fullscreen_shown(s_bar));
    wait_ms(200);
    tap_at(640, 400);                               /* a tap on the picture still hides it */
    CHECK(!gfx_fullscreen_shown(s_bar));
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(s_bar));
    key(K_A);
    gfx_fullscreen_touch(s_bar, 0);
    tap_at(640, 10);
    CHECK(!gfx_fullscreen_shown(s_bar));
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(s_bar));
    key(K_A);

    CHECK(!gfx_fullscreen_touch_peeks(s_bar, 640, 400, 1));
    gfx_fullscreen_touch(s_bar, GFX_FS_TOUCH_TOP | GFX_FS_TOUCH_TWO);
    CHECK(!gfx_fullscreen_touch_peeks(s_bar, 640, 400, 1));
    CHECK(gfx_fullscreen_touch_peeks(s_bar, 640, 20, 1));
    CHECK(!gfx_fullscreen_touch_peeks(s_bar, 640, 24, 1));
    CHECK(gfx_fullscreen_touch_peeks(s_bar, 640, 400, 2));
    gfx_fullscreen_touch(s_bar, GFX_FS_TOUCH_ANY);
    CHECK(gfx_fullscreen_touch_peeks(s_bar, 640, 400, 1));
    CHECK(!gfx_fullscreen_touch_peeks(s_bar, 640, 400, 0));
    CHECK(!gfx_fullscreen_touch_peeks(NULL, 640, 400, 1));
}

/* A sub-view whose second Esc goes back: Back in the header, marked for Esc and focused with
 * gfx_fullscreen_focus(). Esc, Esc presses Back; Return to Sentinel stays right-most, one Right away. */
static void test_esc_back(void)
{
    make_view();
    lv_obj_t *back = gfx_button(s_actions, LV_SYMBOL_LEFT "  Cameras", GFX_BTN_NORMAL, on_other, NULL);
    gfx_kbd_mark_escape(back);
    gfx_fullscreen_focus(s_bar, back);
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(s_bar));
    CHECK(focused() == back);
    CHECK(lv_obj_get_index(ret_btn()) == 1);
    key(K_ESC);
    CHECK(s_other == 1 && s_left == 0);
    CHECK(!gfx_fullscreen_shown(s_bar));
    key(K_ESC);
    key(K_RIGHT);
    CHECK(focused() == ret_btn());
    key(K_ENTER);
    CHECK(s_left == 1);
}

/* The ring is on the screen: the pixels just outside the button's edges (outline pad 2, width 3) are
 * GFX_C_TEXT, on all four sides. */
static bool ring_drawn(lv_obj_t *o)
{
    wait_ms(250);                                   /* the slide is over */
    lv_refr_now(NULL);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int32_t my = (a.y1 + a.y2) / 2, mx = (a.x1 + a.x2) / 2;
    const int32_t px[4][2] = {{a.x1 - 4, my}, {a.x2 + 4, my}, {mx, a.y1 - 4}, {mx, a.y2 + 4}};
    for (int i = 0; i < 4; i++) {
        uint32_t c = ((const uint32_t *)s_fb)[px[i][1] * W + px[i][0]] & 0xFFFFFF;
        if (c != GFX_C_TEXT) {
            return false;
        }
    }
    return true;
}

/* A video window under the header keeps playing below its 72 rows and the 8 it may draw below them (its buttons' rings): the helper says so as it shows,
 * and gives the rows back as it hides, also when the view goes while it shows. */
static void test_video_rows(void)
{
    make_view();
    s_hdr = -1;
    tap_at(640, 400);
    CHECK(s_hdr == GFX_TOP_H + 8);
    wait_ms(200);
    tap_at(640, 400);
    CHECK(s_hdr == 0);
    key(K_ESC);
    CHECK(s_hdr == GFX_TOP_H + 8);
    key(K_A);
    CHECK(s_hdr == 0);
    key(K_ESC);
    wait_ms(3200);
    CHECK(!gfx_fullscreen_shown(s_bar) && s_hdr == 0);
    key(K_ESC);
    CHECK(s_hdr == GFX_TOP_H + 8);
    lv_obj_delete(s_view);
    CHECK(s_hdr == 0);
    s_view = s_bar = NULL;
}

/* The focus ring shows on Return to Sentinel whatever showed the header: after a tap too (kbd.c hides
 * its own ring on a touch), and it moves with the focus. */
static void test_ring(void)
{
    make_view();
    lv_obj_t *other = gfx_button(s_actions, "Cameras", GFX_BTN_NORMAL, on_other, NULL);
    tap_at(640, 400);
    ring_show(false);           /* as kbd.c's touch hook does on the Tab5 (this test's pointer is not its indev) */
    lv_obj_t *r = ret_btn();
    CHECK(ring_drawn(r));                          /* fails without the helper's own ring */
    CHECK(lv_obj_has_state(r, LV_STATE_FOCUSED));
    CHECK(lv_obj_get_style_outline_opa(r, LV_PART_MAIN) == LV_OPA_COVER);
    CHECK(lv_obj_get_style_outline_width(r, LV_PART_MAIN) == 3);
    CHECK(lv_obj_get_style_outline_opa(other, LV_PART_MAIN) == LV_OPA_TRANSP ||
          lv_obj_get_style_outline_width(other, LV_PART_MAIN) == 0);
    key(K_LEFT);
    CHECK(focused() == other);
    CHECK(lv_obj_get_style_outline_opa(other, LV_PART_MAIN) == LV_OPA_COVER);
    CHECK(ring_drawn(other) && !ring_drawn(r));
    CHECK(!lv_obj_has_state(r, LV_STATE_FOCUSED));
    wait_ms(200);                                   /* past the grace for the finger that showed it */
    tap_at(640, 400);
    CHECK(!gfx_fullscreen_shown(s_bar));
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(s_bar));
    CHECK(focused() == r);
    CHECK(lv_obj_get_style_outline_opa(r, LV_PART_MAIN) == LV_OPA_COVER);
    key(K_A);
}

/* With no keyboard attached (bench B): kbd.c draws no ring of its own, and a tap still shows the
 * helper's on Return to Sentinel. */
static void test_ring_no_keyboard(void)
{
    make_view();
    s_t_present = false;
    tick(NULL);
    tap_at(640, 400);
    CHECK(gfx_fullscreen_shown(s_bar));
    CHECK(lv_obj_has_state(ret_btn(), LV_STATE_FOCUSED));
    CHECK(ring_drawn(ret_btn()));
    wait_ms(3200);
    CHECK(!gfx_fullscreen_shown(s_bar));
}

/* gfx_video.c's step-aside test (covered()): nothing visible on the top layer may reach the rows the
 * window keeps while the header shows, or the window would step aside as before. */
static void test_header_clear_of_window(void)
{
    make_view();
    gfx_button(s_actions, "Cameras", GFX_BTN_NORMAL, on_other, NULL);
    tap_at(640, 400);
    wait_ms(250);
    lv_obj_update_layout(lv_layer_top());
    lv_obj_t *top = lv_layer_top();
    CHECK(lv_obj_get_style_bg_opa(top, LV_PART_MAIN) == LV_OPA_TRANSP);
    int seen = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++) {
        lv_obj_t *c = lv_obj_get_child(top, (int32_t)i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        lv_area_t a;
        lv_obj_get_coords(c, &a);
        int32_t ext = lv_obj_get_ext_draw_size(c);
        CHECK(a.y2 + ext < s_hdr);
        seen++;
    }
    CHECK(seen == 1);
    key(K_A);
}

static bool view_raw(lv_obj_t *o, uint8_t usage, uint8_t mods, void *arg)
{
    (void)o, (void)usage, (void)mods, (void)arg;
    return false;           /* Esc and the rest go on to the view's navigation (the header) */
}

static int free_raw_slots(void)
{
    int n = 0;
    for (int i = 0; i < MAX_RAW; i++) {
        n += s_raw[i].obj == NULL;
    }
    return n;
}

/* A header with five app buttons and Return to Sentinel, over a view with its own raw keys (CCTV:
 * Cameras, Prev, Next, Menu, Snapshot): a letter key hides the header from every one of them. */
static void test_six_buttons(void)
{
    make_view();
    gfx_kbd_set_raw(s_view, view_raw, NULL);
    int before = free_raw_slots();
    static const char *const N[] = {"Cameras", "Prev", "Next", "Menu", "Snapshot"};
    lv_obj_t *b[6];
    for (int i = 0; i < 5; i++) {
        b[i] = gfx_button(s_actions, N[i], GFX_BTN_NORMAL, on_other, NULL);
    }
    b[5] = ret_btn();
    for (int i = 0; i < 6; i++) {
        key(K_ESC);
        CHECK(gfx_fullscreen_shown(s_bar));
        CHECK(free_raw_slots() == before - 6);
        gfx_kbd_focus(b[i]);
        CHECK(focused() == b[i]);
        key(K_A);
        CHECK(!gfx_fullscreen_shown(s_bar));
        CHECK(s_other == 0 && s_left == 0);
        CHECK(free_raw_slots() == before);
    }
    CHECK(lv_obj_get_index(ret_btn()) == 5);
    CHECK(s_raw_refused == 0);
    gfx_kbd_set_raw(s_view, NULL, NULL);
}

/* More buttons than slots: the warning is counted, and Return to Sentinel, which takes its slot first,
 * still hides the header on a letter. */
static void test_raw_slots_run_out(void)
{
    make_view();
    gfx_kbd_set_raw(s_view, view_raw, NULL);
    for (int i = 0; i < MAX_RAW; i++) {
        gfx_button(s_actions, "More", GFX_BTN_NORMAL, on_other, NULL);
    }
    unsigned refused = s_raw_refused;
    key(K_ESC);
    CHECK(gfx_fullscreen_shown(s_bar));
    CHECK(free_raw_slots() == 0);
    CHECK(s_raw_refused > refused);
    CHECK(focused() == ret_btn() && raw_find(ret_btn()) >= 0);
    key(K_A);
    CHECK(!gfx_fullscreen_shown(s_bar));
    CHECK(s_left == 0);
    CHECK(free_raw_slots() == MAX_RAW - 1);
    gfx_kbd_set_raw(s_view, NULL, NULL);
}

/* Prev and Next step through cameras with the header up: a "stay" button runs its action, keeps the header and
 * restarts its 3 s, by tap and by Enter. Other buttons still hide it; the flag can be taken off. */
static void test_button_stay(void)
{
    make_view();
    lv_obj_t *prev = gfx_button(s_actions, "Prev", GFX_BTN_NORMAL, on_other, NULL);
    lv_obj_t *menu = gfx_button(s_actions, "Menu", GFX_BTN_NORMAL, on_other, NULL);
    gfx_fullscreen_button_stay(prev, true);
    gfx_fullscreen_button_stay(prev, true);         /* twice is once */
    key(K_ESC);
    wait_ms(250);
    tap(prev);
    CHECK(s_other == 1 && gfx_fullscreen_shown(s_bar));
    wait_ms(2500);
    tap(prev);
    CHECK(s_other == 2 && gfx_fullscreen_shown(s_bar));
    wait_ms(2500);                                  /* 5 s after it showed: the tap restarted the 3 s */
    CHECK(gfx_fullscreen_shown(s_bar));
    gfx_kbd_focus(prev);
    key(K_ENTER);
    CHECK(s_other == 3 && gfx_fullscreen_shown(s_bar) && focused() == prev);
    wait_ms(3200);
    CHECK(!gfx_fullscreen_shown(s_bar));
    key(K_ESC);
    wait_ms(250);
    tap(menu);
    CHECK(s_other == 4 && !gfx_fullscreen_shown(s_bar));
    gfx_fullscreen_button_stay(prev, false);
    key(K_ESC);
    wait_ms(250);
    tap(prev);
    CHECK(s_other == 5 && !gfx_fullscreen_shown(s_bar));
    CHECK(s_left == 0);
}

/* Issue 136: the status says whether a ring is on the screen, not whether kbd.c's own ring is. */
static const char *kbd_status(void)
{
    char *argv[] = {"kbd"};
    s_console[0] = 0;
    cmd_kbd(1, argv);
    return s_console;
}

/* The header's buttons take raw keys too, but what is typed there is no secret; what the view got before is. */
static bool takes_all(lv_obj_t *o, uint8_t usage, uint8_t mod, void *arg)
{
    (void)o; (void)usage; (void)mod; (void)arg;
    return true;
}

static void test_kbd_shows_header_keys(void)
{
    int64_t was = s_secret_us;
    make_view();
    gfx_fullscreen_peek(s_bar);
    wait_ms(300);
    s_secret_us = INT64_MIN / 2;
    s_key_age = 1;
    CHECK(gfx_fullscreen_shown(s_bar) && raw_find(lv_group_get_focused(s_group)) >= 0);
    CHECK(strstr(kbd_status(), "code 0x04") && !strstr(s_console, "hidden:"));
    s_secret_us = esp_timer_get_time();                     /* the view had a key just now */
    CHECK(!strstr(kbd_status(), "code 0x04") && strstr(s_console, "hidden:"));
    s_secret_us = INT64_MIN / 2;
    gfx_kbd_set_raw(lv_group_get_focused(s_group), takes_all, NULL);      /* an app's own */
    CHECK(!strstr(kbd_status(), "code 0x04") && strstr(s_console, "hidden:"));
    s_key_age = 0;
    s_secret_us = was;
}

static void test_status_says_the_ring_is_drawn(void)
{
    make_view();
    tap_at(640, 400);
    wait_ms(300);
    sync_group();
    CHECK(focused() == ret_btn() && s_ring_hidden);         /* a tap hid kbd.c's ring */
    CHECK(strstr(kbd_status(), "outline shown") != NULL);   /* the header draws its own */
}

int main(void)
{
    lv_init();
    lv_display_t *disp = lv_display_create(W, H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp, flush_cb);
    gfx_theme_apply(disp);
    s_ptr_indev = lv_indev_create();
    lv_indev_set_type(s_ptr_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_ptr_indev, ptr_read);
    lv_indev_set_display(s_ptr_indev, disp);
    gfx_kbd_init(disp);

    void (*cases[])(void) = {test_hidden_at_start, test_status_says_the_ring_is_drawn, test_kbd_shows_header_keys, test_esc_esc_leaves, test_esc_enter_leaves, test_tap_tap_leaves,
                             test_tap_picture_hides, test_other_key_hides, test_timeout, test_app_button, test_peek,
                             test_not_in_front, test_delete, test_leave_deletes_view, test_peek_finger_down,
                             test_view_is_screen, test_touch_modes, test_esc_back, test_video_rows, test_ring, test_ring_no_keyboard, test_header_clear_of_window, test_six_buttons,
                             test_raw_slots_run_out, test_button_stay,
                             test_default_leave};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        lv_obj_clean(lv_screen_active());
        lv_obj_clean(lv_layer_top());
        lv_group_remove_all_objs(s_group);
        s_scope = NULL;
        s_ncands = 0;
        s_dirty = true;
        s_page_focus = s_app_focus = NULL;
        s_focus_lost = false;
        s_t_present = s_connected = false;
        s_qh = s_qt = 0;
        ring_show(true);
        cases[i]();
    }
    return DONE();
}
