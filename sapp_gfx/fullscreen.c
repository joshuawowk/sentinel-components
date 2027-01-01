/*
 * The way out of a full-screen view (gfx_fullscreen_bar, see gfx_theme.h): a game, a video, a mirror,
 * one camera. The picture has no header; a tap or the first Esc slides the standard header over it for
 * about 3 s, with Return to Sentinel right-most and the keyboard focus on it. A second Esc (or a tap on
 * it) leaves; any other key, a tap on the picture or 3 s with no input hide the header again.
 *
 * Rule: Josh, 2026-12-13 ("a tap shows the header for a few seconds"), Sentinel-Tab5 docs/design/ui.md
 * "Full-screen views". Not in theme.c: it uses gfx_return_button() and the keyboard (kbd.c), and the
 * launcher, which compiles theme.c on its own, has no full-screen view.
 */
#include <stdlib.h>
#include "gfx.h"
#include "gfx_theme.h"
#include "gfx_priv.h"
#include "gfx_kbd.h"
#include "lvgl_private.h"       /* lv_obj_get_ext_draw_size(): the room the header draws in below itself */

#define SLIDE_MS 180            /* the header's slide in from above */
#define CHECK_MS 100            /* how often the timeout and the screen are checked while it shows */
#define PRESS_GRACE_MS 150      /* a press on the picture this soon after the header showed is the one that showed it */

/* HID usages the header's buttons hand back to kbd.c as navigation (gfx_kbd_set_raw). */
enum {
    U_ENTER = 0x28, U_ESC = 0x29, U_TAB = 0x2b, U_SPACE = 0x2c, U_RIGHT = 0x4f, U_LEFT = 0x50,
    U_DOWN = 0x51, U_UP = 0x52, U_KP_ENTER = 0x58,
};

typedef struct {
    lv_obj_t *view, *bar, *actions, *ret;
    lv_timer_t *timer;          /* while it shows */
    gfx_fullscreen_cb_t cb;
    void *user;
    uint32_t timeout_ms;
    uint32_t shown_ms, press_ms;    /* lv_tick_get() when it last showed, and of the last press on the view */
    int32_t press_y;                /* where that press was (logical y) */
    unsigned touch;                 /* GFX_FS_TOUCH_*: which touches on the picture show it */
    lv_obj_t *focus;                /* what has the focus when it shows: Return to Sentinel unless set */
    bool shown;
} fs_t;

/* The focus ring on the header's buttons (kbd.c's). */
#define RING_W 3
#define RING_PAD 2

/* The rows the header takes from a video window under it: its own, and below them what it may draw
 * outside itself (gfx_focus_room() leaves room for the buttons' rings, which reach its bottom edge).
 * gfx_video's step-aside test counts that room too. */
static int32_t header_rows(fs_t *s)
{
    int32_t ext = lv_obj_get_ext_draw_size(s->bar);
    return GFX_TOP_H + (ext > RING_PAD + RING_W ? ext : RING_PAD + RING_W);
}

static void hide(fs_t *s);

/* A header button was pressed: the header goes before whatever it opens (a dialog, another screen). */
static void stay_marker(lv_event_t *e) { (void)e; }
static bool has_cb(lv_obj_t *o, lv_event_cb_t cb);

static void button_clicked(lv_event_t *e)
{
    fs_t *s = lv_event_get_user_data(e);
    if (has_cb(lv_event_get_current_target(e), stay_marker)) {
        lv_display_trigger_activity(lv_obj_get_display(s->bar));     /* stays, for another 3 s */
        return;
    }
    hide(s);
}

void gfx_fullscreen_button_stay(lv_obj_t *btn, bool stay)
{
    if (btn && stay != has_cb(btn, stay_marker)) {
        if (stay) {
            lv_obj_add_event_cb(btn, stay_marker, LV_EVENT_DELETE, NULL);
        } else {
            lv_obj_remove_event_cb(btn, stay_marker);
        }
    }
}

static bool has_cb(lv_obj_t *o, lv_event_cb_t cb)
{
    for (uint32_t i = 0, n = lv_obj_get_event_count(o); i < n; i++) {
        if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(o, i)) == cb) {
            return true;
        }
    }
    return false;
}

static void raw_all(fs_t *s, bool on);

static void set_shown(fs_t *s, bool on)
{
    if (s->shown == on) {
        return;
    }
    s->shown = on;
    if (s->cb) {
        s->cb(on, s->user);
    }
}

static void hide(fs_t *s)
{
    if (!s->shown) {
        return;
    }
    lv_anim_delete(s->bar, NULL);
    lv_obj_add_flag(s->bar, LV_OBJ_FLAG_HIDDEN);    /* at once: the next Esc is the view's again */
    lv_obj_set_y(s->bar, 0);
    vid_header(0);                                  /* a video window under it fills its top again */
    raw_all(s, false);
    if (s->timer) {
        lv_timer_delete(s->timer);
        s->timer = NULL;
    }
    set_shown(s, false);
}

static bool view_on_screen(fs_t *s)
{
    if (lv_obj_get_screen(s->view) != lv_screen_active()) {
        return false;
    }
    for (lv_obj_t *o = s->view; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    return true;
}

static void check(lv_timer_t *t)
{
    fs_t *s = lv_timer_get_user_data(t);
    lv_display_t *d = lv_obj_get_display(s->bar);
    if (!view_on_screen(s) || lv_display_get_inactive_time(d) >= s->timeout_ms) {
        hide(s);
    }
}

/* Keys while a header button has the focus: Esc, Enter, Space, Tab and the arrows are navigation as on any
 * header (Esc presses Return to Sentinel, Enter the focused button, Tab and arrows move); any other key
 * hides the header and is used up. */
static bool raw_key(lv_obj_t *obj, uint8_t usage, uint8_t modifier, void *arg)
{
    (void)obj;
    (void)modifier;
    switch (usage) {
    case U_ESC:
    case U_ENTER:
    case U_KP_ENTER:
    case U_SPACE:
    case U_TAB:
    case U_LEFT:
    case U_RIGHT:
    case U_UP:
    case U_DOWN:
        return false;
    case 0:
        return true;            /* a release: nothing */
    default:
        hide(arg);
        return true;
    }
}

/* Raw-key slots are eight in all (gfx_kbd_set_raw): Return to Sentinel takes its slot first, so it is
 * never the button left without one. */
static void raw_all(fs_t *s, bool on)
{
    uint32_t n = lv_obj_get_child_count(s->actions);
    for (uint32_t k = 0; k <= n; k++) {
        lv_obj_t *b = k == 0 ? s->ret : lv_obj_get_child(s->actions, (int32_t)(k - 1));
        if (k > 0 && b == s->ret) {
            continue;
        }
        if (lv_obj_has_flag(b, LV_OBJ_FLAG_CLICKABLE)) {
            if (on && !has_cb(b, button_clicked)) {
                lv_obj_add_event_cb(b, button_clicked, LV_EVENT_CLICKED, s);  /* after the button's own */
            }
            gfx_kbd_set_raw_own(b, on ? raw_key : NULL, on ? s : NULL);
            if (on) {
                /* The focus ring, as kbd.c draws it, but shown whatever showed the header: kbd.c hides its
                 * ring after a touch and draws none with no keyboard attached, and the header is where
                 * the keyboard is from the first Esc on. */
                lv_obj_set_style_outline_width(b, RING_W, LV_STATE_FOCUSED);
                lv_obj_set_style_outline_pad(b, RING_PAD, LV_STATE_FOCUSED);
                lv_obj_set_style_outline_color(b, lv_color_hex(GFX_C_TEXT), LV_STATE_FOCUSED);
                lv_obj_set_style_outline_opa(b, LV_OPA_COVER, LV_STATE_FOCUSED);
            }
        }
    }
}

static void slide_y(void *obj, int32_t y) { lv_obj_set_y(obj, y); }

static void show(fs_t *s)
{
    lv_display_trigger_activity(lv_obj_get_display(s->bar));   /* the 3 s start now */
    if (s->shown) {
        return;
    }
    if (!view_on_screen(s)) {
        return;
    }
    set_shown(s, true);                                 /* first: a paused view gives LVGL the panel here */
    vid_header(header_rows(s));                            /* before it shows: a video window under it keeps playing */
    lv_obj_move_to_index(s->ret, -1);                   /* Return to Sentinel stays right-most */
    lv_obj_move_foreground(s->bar);                     /* in front of anything else on the top layer */
    lv_obj_remove_flag(s->bar, LV_OBJ_FLAG_HIDDEN);
    raw_all(s, true);
    gfx_kbd_focus(s->focus && lv_obj_get_parent(s->focus) == s->actions ? s->focus : s->ret);
    s->shown_ms = lv_tick_get();
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s->bar);
    lv_anim_set_exec_cb(&a, slide_y);
    lv_anim_set_values(&a, -GFX_TOP_H, 0);
    lv_anim_set_duration(&a, SLIDE_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    lv_obj_set_y(s->bar, -GFX_TOP_H);
    s->timer = lv_timer_create(check, CHECK_MS, s);
}

/* A tap on the picture, or Esc while the header is away (the view is marked for Esc). */
static void view_clicked(lv_event_t *e)
{
    fs_t *s = lv_event_get_user_data(e);
    lv_indev_t *i = lv_indev_active();
    bool touch = i && lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER;    /* else Esc or Enter (kbd.c) */
    if (!s->shown) {
        if (!touch || (s->touch & GFX_FS_TOUCH_ANY) ||
            ((s->touch & GFX_FS_TOUCH_TOP) && s->press_y < GFX_FS_TOP_STRIP)) {
            show(s);
        }
    } else if ((int32_t)(s->press_ms - s->shown_ms) >= PRESS_GRACE_MS) {
        hide(s);
    }
    /* else: the finger that showed it, still down when the header came (a paused view reads the tap itself and
     * peeks before LVGL sees the finger lift). Its lift is not a tap on the picture. */
}

static void view_pressed(lv_event_t *e)
{
    fs_t *s = lv_event_get_user_data(e);
    s->press_ms = lv_tick_get();
    lv_point_t p = {0, 0};
    lv_indev_t *i = lv_indev_active();
    if (i) {
        lv_indev_get_point(i, &p);
    }
    s->press_y = p.y;
}

static void view_deleted(lv_event_t *e)
{
    fs_t *s = lv_event_get_user_data(e);
    s->view = NULL;
    lv_obj_delete(s->bar);                              /* frees s (bar_deleted) */
}

static void bar_deleted(lv_event_t *e)
{
    fs_t *s = lv_event_get_user_data(e);
    if (s->timer) {
        lv_timer_delete(s->timer);
    }
    if (s->shown) {
        vid_header(0);
    }
    lv_anim_delete(s->bar, NULL);
    if (s->view) {
        lv_obj_remove_event_cb_with_user_data(s->view, view_pressed, s);
        lv_obj_remove_event_cb_with_user_data(s->view, view_clicked, s);
        lv_obj_remove_event_cb_with_user_data(s->view, view_deleted, s);
    }
    free(s);
}

static fs_t *fs_of(lv_obj_t *bar)
{
    if (!bar) {
        return NULL;
    }
    for (uint32_t i = 0, n = lv_obj_get_event_count(bar); i < n; i++) {
        lv_event_dsc_t *d = lv_obj_get_event_dsc(bar, i);
        if (lv_event_dsc_get_cb(d) == bar_deleted) {
            return lv_event_dsc_get_user_data(d);
        }
    }
    return NULL;
}

lv_obj_t *gfx_fullscreen_bar(lv_obj_t *view, const char *title, lv_obj_t **actions, lv_event_cb_t leave_cb,
                             void *user)
{
    if (!view) {
        return NULL;
    }
    fs_t *s = calloc(1, sizeof(*s));
    if (!s) {
        return NULL;
    }
    s->view = view;
    s->timeout_ms = GFX_FULLSCREEN_MS;
    s->touch = GFX_FS_TOUCH_ANY;
    s->bar = gfx_topbar(lv_layer_top(), title, &s->actions);
    lv_obj_add_flag(s->bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s->bar, LV_OBJ_FLAG_CLICKABLE);     /* a tap on its empty part is not a tap on the picture */
    lv_obj_add_event_cb(s->bar, bar_deleted, LV_EVENT_DELETE, s);
    s->ret = gfx_return_button(s->actions, leave_cb, user);

    lv_obj_add_flag(view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(view, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_add_event_cb(view, view_pressed, LV_EVENT_PRESSED, s);
    lv_obj_add_event_cb(view, view_clicked, LV_EVENT_CLICKED, s);
    lv_obj_add_event_cb(view, view_deleted, LV_EVENT_DELETE, s);
    gfx_kbd_mark_escape(view);
    if (actions) {
        *actions = s->actions;
    }
    return s->bar;
}

void gfx_fullscreen_peek(lv_obj_t *bar)
{
    fs_t *s = fs_of(bar);
    if (s) {
        show(s);
    }
}

void gfx_fullscreen_hide(lv_obj_t *bar)
{
    fs_t *s = fs_of(bar);
    if (s) {
        hide(s);
    }
}

bool gfx_fullscreen_shown(lv_obj_t *bar)
{
    fs_t *s = fs_of(bar);
    return s && s->shown;
}

void gfx_fullscreen_on_change(lv_obj_t *bar, gfx_fullscreen_cb_t cb, void *user)
{
    fs_t *s = fs_of(bar);
    if (s) {
        s->cb = cb;
        s->user = user;
    }
}

void gfx_fullscreen_timeout(lv_obj_t *bar, uint32_t ms)
{
    fs_t *s = fs_of(bar);
    if (s) {
        s->timeout_ms = ms ? ms : GFX_FULLSCREEN_MS;
    }
}

void gfx_fullscreen_touch(lv_obj_t *bar, unsigned touches)
{
    fs_t *s = fs_of(bar);
    if (s) {
        s->touch = touches;
    }
}

bool gfx_fullscreen_touch_peeks(lv_obj_t *bar, int x, int y, int fingers)
{
    (void)x;
    fs_t *s = fs_of(bar);
    if (!s || fingers < 1) {
        return false;
    }
    return (s->touch & GFX_FS_TOUCH_ANY) || ((s->touch & GFX_FS_TOUCH_TOP) && y < GFX_FS_TOP_STRIP) ||
           ((s->touch & GFX_FS_TOUCH_TWO) && fingers >= 2);
}

void gfx_fullscreen_focus(lv_obj_t *bar, lv_obj_t *obj)
{
    fs_t *s = fs_of(bar);
    if (s) {
        s->focus = obj;
    }
}
