/*
 * The Tab5 Keyboard (A164) for every app on sapp_gfx: an LVGL keypad input device fed
 * from tab5_board's event queue, a focus group that follows the front-most dialog (or
 * the screen), and the console command "kbd". Moved here from Sentinel Bootloader's
 * launcher (firmware/main/kbd.c), where it started. Behaviour: the on-screen keyboard
 * stays hidden while the physical one is attached, arrows navigate, Enter activates,
 * Esc leaves, and, if the app asks (gfx_kbd_offer_rotation), an attached keyboard
 * offers to turn the screen to face it. See gfx.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "lvgl_private.h"           /* event descriptor filters */
#include "board.h"
#include "sapp_console.h"
#include "gfx.h"
#include "gfx_kbd.h"
#include "gfx_theme.h"
#include "kbd_nav.h"

#define MAX_CANDS     256     /* more than the longest list (200 SD entries) plus the page's own controls */
#define REPEAT_DELAY  450000        /* us before a held key repeats */
#define REPEAT_EVERY  60000
#define KBD_ROTATION  1             /* the landscape orientation that faces the keyboard (LVGL's 90 degrees) */

/* HID usage ids */
enum {
    K_ENTER = 0x28, K_ESC = 0x29, K_BKSP = 0x2A, K_TAB = 0x2B, K_SPACE = 0x2C, K_HOME = 0x4A,
    K_PGUP = 0x4B, K_DEL = 0x4C, K_END = 0x4D, K_PGDN = 0x4E, K_RIGHT = 0x4F, K_LEFT = 0x50,
    K_DOWN = 0x51, K_UP = 0x52, K_KP_ENTER = 0x58,
};
#define MOD_CTRL  0x11
#define MOD_SHIFT 0x22
#define MOD_ALT   0x44

static lv_indev_t *s_indev;
static lv_group_t *s_group;
static lv_style_t s_focus_style;
static bool s_ring_hidden;          /* the screen was touched since the last key */
static bool s_ring_off = true;      /* no keyboard, so no ring: until the A164 attaches or a remote key comes */
static lv_obj_t *s_scope;               /* what the group covers */
static lv_obj_t *s_cands[MAX_CANDS];    /* the group's members, compared by address only */
static int s_ncands;
static bool s_dirty = true;
static bool s_scope_page;               /* s_scope was the screen, not a dialog over it */
static lv_obj_t *s_held;                /* a disabled button that keeps the focus (held_button) */
static int s_lost_index;                /* where in s_cands the deleted focused control was */
static int s_page_index;                /* ... and s_page_focus */
static bool s_page_lost;                /* s_page_focus was deleted while the dialog was up */
static bool s_connected;                /* as the UI last saw it */
static uint32_t s_out_key;              /* LVGL key being delivered (press, then release) */
static bool s_out_release;
static board_kbd_event_t s_rep;         /* key held down, for repeat */
static int64_t s_rep_at;
static lv_obj_t *s_page_focus;          /* focus on the page while a dialog is open over it */
static lv_obj_t *s_app_focus;           /* what the app last focused with gfx_kbd_focus(), until the next sync */
static lv_obj_t *s_prompt;              /* "turn the screen?" */
static bool s_offered;
static void (*s_on_turn)(int);          /* gfx_kbd_offer_rotation(); NULL: never ask */
static QueueHandle_t s_injected;        /* gfx_kbd_inject(): LVGL keys, delivered as they are */
static lv_obj_t *s_resume_focus;        /* the focus when the keyboard went away, for when it comes back */
static lv_obj_t *s_init_focus;          /* the control the app last focused with gfx_kbd_focus(), kept across syncs */
static lv_obj_t *s_on;                  /* the focused control, as on_focus() last saw it */
static bool s_pushed;                   /* it hid itself, and LVGL moved the focus on to Return to Sentinel */
static int s_pushed_at;                 /* ... where in s_cands it was */
static lv_obj_t *s_alone;               /* Return to Sentinel, focused only because the page had nothing else */
/* The page's focus is on Return to Sentinel, and not because the app put it there (ret_watch(), issue 148) */
static lv_obj_t *s_esc_field;           /* Esc in this text field put it there */
static bool s_esc_lost;                 /* ... and the field was deleted since */
static bool s_ret_armed;                /* the screen was touched, or a dialog opened over the page, just now */
static int s_ret_looks;                 /* ... for this many more ticks (RET_LOOKS) */
static bool s_ret_dialog;               /* a dialog was in front of the page at the last look */
static uint32_t s_ret_print;            /* ... page_print() just before that */
static bool s_ret_left;                 /* the page was switched since: it does not stay there */
static bool s_resuming;                 /* the keyboard went away and the group is empty: the next sync is a return */
static volatile int64_t s_remote_until;  /* gfx_kbd_remote_key(): a keyboard elsewhere counts as attached until then */

#define REMOTE_HOLD_US (60 * 1000000LL)

/* The A164 is attached, or keys came from a remote keyboard in the last minute. */
static bool kbd_present(void)
{
    return board_kbd_present() || esp_timer_get_time() < s_remote_until;
}

/* ------------------------------------------------------------ markers */

/* An event descriptor marks an object without claiming its user data or a flag. */
static void escape_marker(lv_event_t *e) { (void)e; }
/* gfx_return_button()'s own mark: Esc presses it only when no control in the scope has escape_marker. */
static void return_marker(lv_event_t *e) { (void)e; }
static void anykey_marker(lv_event_t *e) { (void)e; }
static void styled_marker(lv_event_t *e) { (void)e; }
static lv_obj_t *s_regroup_kb;          /* an on-screen keyboard its app hid while the group was refilled */
/* An on-screen keyboard that tick() hid, to be shown again. */
static void hidden_marker(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_regroup_kb) {
        s_regroup_kb = NULL;
    }
}
static void secret_marker(lv_event_t *e) { (void)e; }

/* LVGL moves the focus on by itself when the focused control is deleted (a page
 * rebuilt, a list reloaded); the next sync puts it on the default instead. */
static bool s_focus_lost;
static int index_of(lv_obj_t *o)
{
    for (int i = 0; i < s_ncands; i++) {
        if (s_cands[i] == o) {
            return i;
        }
    }
    return -1;
}

static void focus_watch(lv_event_t *e)
{
    if (s_group && lv_event_get_target(e) == lv_group_get_focused(s_group)) {
        if (!s_focus_lost) {        /* a list cleared: LVGL moves on through the rows, the first one counts */
            s_lost_index = index_of(lv_event_get_target(e));
        }
        s_focus_lost = true;
    }
    if (lv_event_get_target(e) == s_page_focus) {
        s_page_focus = NULL;
        s_page_lost = true;
    }
    if (lv_event_get_target(e) == s_app_focus) {
        s_app_focus = NULL;     /* gone: a later object at the same address must not inherit the focus */
    }
    if (lv_event_get_target(e) == s_resume_focus) {
        s_resume_focus = NULL;
    }
    if (lv_event_get_target(e) == s_init_focus) {
        s_init_focus = NULL;
    }
    if (lv_event_get_target(e) == s_on) {
        s_on = NULL;
    }
    if (lv_event_get_target(e) == s_alone) {
        s_alone = NULL;
    }
    if (lv_event_get_target(e) == s_esc_field) {
        s_esc_field = NULL;
        s_esc_lost = true;
    }
}

static bool has_marker(lv_obj_t *o, lv_event_cb_t cb)
{
    uint32_t n = lv_obj_get_event_count(o);
    for (uint32_t i = 0; i < n; i++) {
        if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(o, i)) == cb) {
            return true;
        }
    }
    return false;
}

static void add_marker(lv_obj_t *o, lv_event_cb_t cb)
{
    if (o && !has_marker(o, cb)) {
        lv_obj_add_event_cb(o, cb, LV_EVENT_DELETE, NULL);
    }
}

static void on_focus(lv_group_t *g)
{
    lv_obj_t *o = lv_group_get_focused(g);
    add_marker(o, focus_watch);
    if (o == s_on) {
        return;
    }
    /* lv_obj_add_flag(HIDDEN) on the focused control moves the focus to the next one, from the last one round to
     * the first. Nobody chose that: sync_group() moves it off Return to Sentinel. */
    s_pushed = o && s_on && lv_obj_has_flag(s_on, LV_OBJ_FLAG_HIDDEN) && has_marker(o, return_marker);
    s_pushed_at = s_pushed ? index_of(s_on) : -1;
    s_on = o;
}

void gfx_kbd_mark_escape(lv_obj_t *obj) { add_marker(obj, escape_marker); }
void gfx_kbd_mark_return(lv_obj_t *obj) { add_marker(obj, return_marker); }
void gfx_kbd_mark_any_key(lv_obj_t *obj) { add_marker(obj, anykey_marker); }
void gfx_kbd_mark_secret(lv_obj_t *obj) { add_marker(obj, secret_marker); }

/* ------------------------------------------------------------ raw keys (terminals) */

/* Eight: a terminal or a view's own, and a full-screen header's buttons (fullscreen.c takes one per
 * button, Return to Sentinel first). 96 bytes on the P4; raw_find() reads them all per key. */
#define MAX_RAW 8
static struct {
    lv_obj_t *obj;
    gfx_kbd_raw_fn_t fn;
    void *arg;
    bool own;           /* a full-screen header's button: what is typed there is no secret */
} s_raw[MAX_RAW];
static unsigned s_raw_refused;          /* gfx_kbd_set_raw() calls that found no slot (said once) */

static int raw_find(lv_obj_t *o)
{
    for (int i = 0; o && i < MAX_RAW; i++) {
        if (s_raw[i].obj == o) {
            return i;
        }
    }
    return -1;
}

static void raw_deleted(lv_event_t *e)
{
    int i = raw_find(lv_event_get_target(e));
    if (i >= 0) {
        s_raw[i].obj = NULL;
    }
}

void gfx_kbd_set_raw(lv_obj_t *obj, gfx_kbd_raw_fn_t fn, void *arg)
{
    int i = raw_find(obj);
    if (!fn) {
        if (i >= 0) {
            s_raw[i].obj = NULL;
            lv_obj_remove_event_cb(obj, raw_deleted);
        }
        s_dirty = true;
        return;
    }
    if (i < 0) {
        for (int j = 0; i < 0 && j < MAX_RAW; j++) {
            if (!s_raw[j].obj) {
                i = j;
            }
        }
        if (!obj) {
            return;
        }
        if (i < 0) {
            if (!s_raw_refused++) {
                printf("W gfx_kbd: gfx_kbd_set_raw: all %d raw-key slots are taken; a control gets no raw keys\n",
                       MAX_RAW);
            }
            return;
        }
        s_raw[i].obj = obj;
        lv_obj_add_event_cb(obj, raw_deleted, LV_EVENT_DELETE, NULL);
    }
    s_raw[i].fn = fn;
    s_raw[i].arg = arg;
    s_raw[i].own = false;
    s_dirty = true;
}

void gfx_kbd_set_raw_own(lv_obj_t *obj, gfx_kbd_raw_fn_t fn, void *arg)
{
    gfx_kbd_set_raw(obj, fn, arg);
    int i = fn ? raw_find(obj) : -1;
    if (i >= 0) {
        s_raw[i].own = true;
    }
}

/* ------------------------------------------------------------ focus targets */

static bool is_keyboard(lv_obj_t *o);
static bool inside(lv_obj_t *o, lv_obj_t *scope);
static bool on_page(lv_obj_t *o);

static lv_obj_t *front_scope(void)
{
    lv_obj_t *top = lv_layer_top();
    for (int32_t i = (int32_t)lv_obj_get_child_count(top) - 1; i >= 0; i--) {
        lv_obj_t *c = lv_obj_get_child(top, i);
#if LV_USE_DROPDOWN
        if (lv_obj_check_type(c, &lv_dropdownlist_class)) {
            continue;       /* an open dropdown's list: the dropdown keeps the focus and the arrows */
        }
#endif
        if (is_keyboard(c)) {
            continue;       /* an on-screen keyboard put on the top layer itself: it has no controls, its dialog does */
        }
        if (!lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) {
            return c;
        }
    }
    return lv_screen_active();
}

static bool usable(lv_obj_t *o)
{
    for (lv_obj_t *p = o; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_state(p, LV_STATE_DISABLED)) {
            return false;
        }
    }
    return true;
}

/* On screen: neither it nor a parent is hidden. */
static bool shown(lv_obj_t *o)
{
    for (lv_obj_t *p = o; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    return true;
}

/* Apps leave out the LVGL widgets they do not use (CONFIG_LV_USE_*), so each one is
 * referred to only when it is built. */
static bool is_textarea(lv_obj_t *o)
{
#if LV_USE_TEXTAREA
    return lv_obj_check_type(o, &lv_textarea_class);
#else
    (void)o;
    return false;
#endif
}

/* A text field that hides what is typed (a password), or one marked with gfx_kbd_mark_secret() because
 * it can show it: `kbd` shows neither its text nor the keys typed into it. */
static bool is_secret(lv_obj_t *o)
{
#if LV_USE_TEXTAREA
    return o && is_textarea(o) && (lv_textarea_get_password_mode(o) || has_marker(o, secret_marker));
#else
    (void)o;
    return false;
#endif
}

/* Keys that `kbd` must not print: those of a password field, and all of a control that takes every key (gfx_kbd_set_raw():
 * a terminal, another computer's screen), where nobody can tell which of them are a password. */
static bool keys_secret(lv_obj_t *o)
{
    int i = raw_find(o);
    return o && (is_secret(o) || (i >= 0 && !s_raw[i].own));
}

static int64_t s_secret_us;     /* when such a key was last typed (esp_timer) */

static bool is_keyboard(lv_obj_t *o)
{
#if LV_USE_KEYBOARD
    return lv_obj_check_type(o, &lv_keyboard_class);
#else
    (void)o;
    return false;
#endif
}

/* ------------------------------------------------------------ on-screen keyboards the app hides */

/*
 * An app that hides its keyboard while tick() has it hidden already: lv_obj_add_flag() then returns at once and
 * leaves no trace, so the keyboard came back when the A164 went away, often with no field to type in. The linker
 * (CMakeLists.txt, --wrap) puts the functions below in front of LVGL's, for the app's calls: hidden_marker goes, and
 * the keyboard stays hidden. Both, because lv_obj_set_flag() calls the other one inside LVGL's own file, past the
 * linker. Weak: a program that links kbd.c without the option builds, and keeps the old behaviour.
 *
 * Many apps hide it on their field's DEFOCUSED. LVGL sends that too while kbd.c fills the group again (between
 * regroup_begin() and regroup_end()), with the user still in the field: once as the group empties, and once more for
 * a field before the user's, which LVGL focuses as it is added. Such a hide counts only if the focus ends neither
 * where it was nor in the keyboard's own field (regroup_settle()), or if the app takes the field off the keyboard,
 * before the hide or after it: such an app has put its page back to "no keyboard" (Sentinel SSH centres its card), and
 * the keyboard shown again would type into nothing and cover the page's buttons.
 */
extern void __real_lv_obj_add_flag(lv_obj_t *o, lv_obj_flag_t f) __attribute__((weak));
extern void __real_lv_obj_set_flag(lv_obj_t *o, lv_obj_flag_t f, bool v) __attribute__((weak));
void __wrap_lv_obj_add_flag(lv_obj_t *o, lv_obj_flag_t f);
void __wrap_lv_obj_set_flag(lv_obj_t *o, lv_obj_flag_t f, bool v);

static bool s_regroup;

/* Empties the group. Until regroup_end(), an app's hide on DEFOCUSED is only noted. */
static void regroup_begin(void)
{
    s_regroup_kb = NULL;
    s_regroup = true;
    lv_group_remove_all_objs(s_group);
}

static void regroup_end(void) { s_regroup = false; }

/* The group is filled again (or left empty), the focus was on `was_on` and is on `on`: does a noted hide count? */
static void regroup_settle(lv_obj_t *was_on, lv_obj_t *on)
{
#if LV_USE_KEYBOARD
    if (s_regroup_kb) {
        lv_obj_t *field = lv_keyboard_get_textarea(s_regroup_kb);
        if (!field || (on != was_on && on != field)) {
            lv_obj_remove_event_cb(s_regroup_kb, hidden_marker);
        }
    }
#else
    (void)was_on;
    (void)on;
#endif
    s_regroup_kb = NULL;
}

static void app_hides(lv_obj_t *o)
{
    if (!is_keyboard(o) || !has_marker(o, hidden_marker)) {
        return;
    }
#if LV_USE_KEYBOARD
    if (s_regroup && lv_keyboard_get_textarea(o)) {
        s_regroup_kb = o;
        return;
    }
#endif
    lv_obj_remove_event_cb(o, hidden_marker);
}

void __wrap_lv_obj_add_flag(lv_obj_t *o, lv_obj_flag_t f)
{
    if (f & LV_OBJ_FLAG_HIDDEN) {
        app_hides(o);
    }
    __real_lv_obj_add_flag(o, f);
}

void __wrap_lv_obj_set_flag(lv_obj_t *o, lv_obj_flag_t f, bool v)
{
    if (v && (f & LV_OBJ_FLAG_HIDDEN)) {
        app_hides(o);
    }
    __real_lv_obj_set_flag(o, f, v);
}

static bool is_slider(lv_obj_t *o)
{
#if LV_USE_SLIDER
    return lv_obj_check_type(o, &lv_slider_class);
#else
    (void)o;
    return false;
#endif
}

static bool one_line_field(lv_obj_t *ta)
{
#if LV_USE_TEXTAREA
    return lv_textarea_get_one_line(ta);
#else
    (void)ta;
    return true;
#endif
}

/* An object that reads keys itself: a text field, one with an LV_EVENT_KEY handler (a PIN
 * pad, say), or a raw-key object (gfx_kbd_set_raw). It gets the keys a text field gets, Esc
 * included, instead of navigation. */
static bool takes_keys(lv_obj_t *o)
{
    if (is_textarea(o) || raw_find(o) >= 0) {
        return true;
    }
    uint32_t n = lv_obj_get_event_count(o);
    for (uint32_t i = 0; i < n; i++) {
        if ((lv_obj_get_event_dsc(o, i)->filter & 0xFF) == LV_EVENT_KEY) {
            return true;
        }
    }
    return false;
}

/* Widgets LVGL itself works with the keypad: Enter presses (toggles, opens) them. */
static bool is_widget(lv_obj_t *o)
{
#if LV_USE_SWITCH
    if (lv_obj_check_type(o, &lv_switch_class)) {
        return true;
    }
#endif
#if LV_USE_CHECKBOX
    if (lv_obj_check_type(o, &lv_checkbox_class)) {
        return true;
    }
#endif
#if LV_USE_DROPDOWN
    if (lv_obj_check_type(o, &lv_dropdown_class)) {
        return true;
    }
#endif
#if LV_USE_ROLLER
    if (lv_obj_check_type(o, &lv_roller_class)) {
        return true;
    }
#endif
#if LV_USE_BUTTONMATRIX
    if (lv_obj_check_type(o, &lv_buttonmatrix_class)) {
        return true;
    }
#endif
    return false;
}

/* Arrow keys go to it (choosing inside it) instead of moving the focus. */
static bool wants_arrows(lv_obj_t *o)
{
#if LV_USE_BUTTONMATRIX
    if (lv_obj_check_type(o, &lv_buttonmatrix_class)) {
        return true;
    }
#endif
#if LV_USE_ROLLER
    if (lv_obj_check_type(o, &lv_roller_class)) {
        return true;
    }
#endif
#if LV_USE_DROPDOWN
    if (lv_obj_check_type(o, &lv_dropdown_class) && lv_dropdown_is_open(o)) {
        return true;
    }
#endif
    return false;
}

/* A control: something that does something when pressed, or takes keys itself.
 * (Every LVGL object is clickable by default, containers included.) */
static bool is_control(lv_obj_t *o)
{
    if (is_slider(o) || takes_keys(o) || is_widget(o)) {
        return true;
    }
    if (!lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) {
        return false;
    }
    uint32_t n = lv_obj_get_event_count(o);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t f = lv_obj_get_event_dsc(o, i)->filter & 0xFF;
        if (f == LV_EVENT_CLICKED || f == LV_EVENT_SHORT_CLICKED || f == LV_EVENT_PRESSED ||
            (f == LV_EVENT_VALUE_CHANGED && lv_obj_has_flag(o, LV_OBJ_FLAG_CHECKABLE))) {
            return true;
        }
    }
    return false;
}

static void collect(lv_obj_t *o, lv_obj_t *scope, lv_obj_t **out, int *n)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || is_keyboard(o)) {
        return;
    }
    /* The scope itself counts only when it reads keys (a full-screen PIN pad). */
    if ((o != scope || takes_keys(o)) && *n < MAX_CANDS && (!lv_obj_has_state(o, LV_STATE_DISABLED) || o == s_held) &&
        is_control(o)) {
        out[(*n)++] = o;
    }
    uint32_t c = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < c; i++) {
        collect(lv_obj_get_child(o, i), scope, out, n);
    }
}

static lv_obj_t *find_marked(lv_obj_t *o, lv_event_cb_t marker)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        return NULL;
    }
    if (has_marker(o, marker)) {
        return o;
    }
    for (int32_t i = (int32_t)lv_obj_get_child_count(o) - 1; i >= 0; i--) {
        lv_obj_t *m = find_marked(lv_obj_get_child(o, i), marker);
        if (m) {
            return m;
        }
    }
    return NULL;
}

/* The control Esc presses in `scope`: one marked with gfx_kbd_mark_escape() (a sub-page's Back, a dialog's
 * Close), else the Return to Sentinel button. A sub-page that keeps the header's Return to Sentinel and adds
 * its own Back goes Back on Esc; it does not leave the app (v0.30.0; before, the right-most mark won). Among
 * several gfx_kbd_mark_escape() controls the order is as before: the last child, depth first. */
static lv_obj_t *find_escape(lv_obj_t *scope)
{
    lv_obj_t *m = find_marked(scope, escape_marker);
    return m ? m : find_marked(scope, return_marker);
}

/* Outlines a button of a focused matrix that has none selected. */
static void select_button(lv_obj_t *o)
{
#if LV_USE_BUTTONMATRIX
    /* LVGL outlines a button of a matrix focused from the keypad, but a focus moved here
     * has no input device and LVGL takes it for the touch screen: nothing would be
     * outlined, and Enter would press nothing. Outline the chosen one, else the first. */
    if (lv_obj_check_type(o, &lv_buttonmatrix_class) &&
        lv_buttonmatrix_get_selected_button(o) == LV_BUTTONMATRIX_BUTTON_NONE) {
        lv_buttonmatrix_t *m = (lv_buttonmatrix_t *)o;
        uint32_t pick = LV_BUTTONMATRIX_BUTTON_NONE;
        for (uint32_t i = 0; i < m->btn_cnt; i++) {
            if (m->ctrl_bits[i] & (LV_BUTTONMATRIX_CTRL_HIDDEN | LV_BUTTONMATRIX_CTRL_DISABLED)) {
                continue;
            }
            if (pick == LV_BUTTONMATRIX_BUTTON_NONE) {
                pick = i;
            }
            if (m->ctrl_bits[i] & LV_BUTTONMATRIX_CTRL_CHECKED) {
                pick = i;
                break;
            }
        }
        if (pick != LV_BUTTONMATRIX_BUTTON_NONE) {
            lv_buttonmatrix_set_selected_button(o, pick);
        }
    }
#else
    (void)o;
#endif
}

static void focus(lv_obj_t *o)
{
    if (!o) {
        return;
    }
    if (lv_obj_get_group(o) != s_group) {
        lv_group_add_obj(s_group, o);
    }
    lv_group_focus_obj(o);
    select_button(o);
    lv_obj_scroll_to_view_recursive(o, LV_ANIM_ON);
}

/* Where focus goes when a dialog opens or the focused control disappears: a text
 * field, else the way out (Cancel: a confirmation is never answered by a stray
 * Enter), else the top-left control. A dialog without a way out (an install in
 * progress, whose one button cancels it) starts with nothing focused, unless an
 * arrow key asks for a starting point.
 * `again`: a page that had the focus before (a page or tab switch hid the control,
 * or it was disabled or deleted). A text field is not picked for being first there:
 * the page's Back, else the top-left other control in view (a list keeps its scroll
 * position), else a field (issue 128). Return to Sentinel only when it is alone: Enter
 * pressed again must not leave the app, and Esc presses it from any other button. */
static lv_obj_t *default_focus(lv_obj_t *scope, lv_obj_t **c, int n, bool asked, bool again)
{
    for (int i = 0; i < n && !again; i++) {
        if (is_textarea(c[i])) {
            return c[i];
        }
    }
    for (int i = 0; i < n; i++) {
        if (takes_keys(c[i]) && !is_textarea(c[i])) {
            return c[i];
        }
    }
    if (scope != lv_screen_active() || again) {
        lv_obj_t *esc = find_escape(scope);
        for (int i = 0; i < n && esc; i++) {
            if (c[i] == esc && usable(esc) && !(again && has_marker(esc, return_marker))) {
                return esc;
            }
        }
        if (scope != lv_screen_active() && !asked) {
            return NULL;
        }
    }
    lv_obj_t *best = NULL;
    lv_area_t bb = {0};
    bool best_seen = false;
    for (int i = 0; i < n; i++) {
        lv_area_t a;
        lv_obj_get_coords(c[i], &a);
        if (again && (is_textarea(c[i]) || has_marker(c[i], return_marker))) {
            continue;
        }
        bool seen = !again || lv_obj_is_visible(c[i]);      /* not scrolled out of view */
        if (!best || seen > best_seen || (seen == best_seen && (a.y1 < bb.y1 || (a.y1 == bb.y1 && a.x1 < bb.x1)))) {
            best = c[i];
            bb = a;
            best_seen = seen;
        }
    }
    for (int i = 0; i < n && again && !best; i++) {
        best = is_textarea(c[i]) ? c[i] : NULL;
    }
    return best ? best : n > 0 && again ? c[0] : NULL;
}

/* The page's focused button (or, back from a dialog or the keyboard's absence, the one it was on) when it
 * is disabled but still shown: it stays in the group and keeps the focus. LVGL ignores Enter on it, Tab and
 * the arrows move away, and it works again once enabled. Not a text field, slider or widget, and not a
 * control under a disabled parent, which LVGL would still press. */
static lv_obj_t *held_button(lv_obj_t *scope)
{
    lv_obj_t *o = scope != lv_screen_active() ? NULL : s_resuming ? s_resume_focus : s_page_focus ? s_page_focus :
                  s_focus_lost ? NULL : lv_group_get_focused(s_group);
    if (!o || !inside(o, scope) || !shown(o) || !lv_obj_has_state(o, LV_STATE_DISABLED) ||
        (lv_obj_get_parent(o) && !usable(lv_obj_get_parent(o))) || takes_keys(o) || is_slider(o) || is_widget(o)) {
        return NULL;
    }
    return o;
}

/* The page's focused control was deleted (a list rebuilt) or disabled: the control now at its place, else the
 * nearest one that is neither a text field nor a way out, so that Enter pressed again never leaves. Else a
 * field, else the page's Back. */
static lv_obj_t *neighbour(lv_obj_t *scope, lv_obj_t **c, int n, int at)
{
    lv_obj_t *esc = find_escape(scope);
    at = at < 0 ? 0 : at;
    for (int d = 0; d <= n + at; d++) {
        for (int side = -1; side <= 1; side += 2) {
            int i = at + side * d;
            if (i >= 0 && i < n && c[i] != esc && !is_textarea(c[i]) && !has_marker(c[i], return_marker)) {
                return c[i];
            }
        }
    }
    for (int i = 0; i < n; i++) {
        if (is_textarea(c[i])) {
            return c[i];
        }
    }
    for (int i = 0; i < n && esc; i++) {
        if (c[i] == esc && !has_marker(esc, return_marker)) {
            return esc;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------ on Return to Sentinel while the page switches */

/* The other page switches are noticed because they hide the focused control. Return to Sentinel stays on the screen,
 * so while the page's focus is on it a switch is told by what the page shows (issue 148). */

/* What the page is made of: its controls, the containers that hold something, and which of them are checked (a tab).
 * Not its texts, icons and bars, which come and go on any page, and not an on-screen keyboard or a dropdown's list. */
static uint32_t page_print_of(lv_obj_t *o, uint32_t h)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || is_keyboard(o)) {
        return h;
    }
    bool checked = lv_obj_has_state(o, LV_STATE_CHECKED);
#if LV_USE_DROPDOWN
    if (lv_obj_check_type(o, &lv_dropdownlist_class)) {
        return h;
    }
    checked = checked && !lv_obj_check_type(o, &lv_dropdown_class);     /* checked while its list is open */
#endif
    uint32_t n = lv_obj_get_child_count(o);
    if (n > 0 || is_control(o)) {
        h = (h ^ (uint32_t)(uintptr_t)o ^ (checked ? 1u : 0u)) * 16777619u;     /* FNV-1a; an address is even */
    }
    for (uint32_t i = 0; i < n; i++) {
        h = page_print_of(lv_obj_get_child(o, i), h);
    }
    return h;
}

static uint32_t page_print(void)
{
    return page_print_of(lv_screen_active(), 2166136261u);
}

/* The page's focus, also while a dialog has the group's or the keyboard is away; NULL: none. */
static lv_obj_t *page_focus(void)
{
    lv_obj_t *o = s_page_focus ? s_page_focus : s_resuming ? s_resume_focus : s_focus_lost ? NULL :
                  lv_group_get_focused(s_group);
    return o && on_page(o) ? o : NULL;
}

static bool ret_has_focus(void)
{
    lv_obj_t *o = page_focus();
    /* The app's own choice stays, as after every page switch (s_init_focus). */
    return o && has_marker(o, return_marker) && o != s_app_focus && o != s_init_focus;
}

/* How long a page switch counts as the doing of a touch, in ticks of 100 ms: 0.6 s from the finger's release. A click
 * handler that builds the page itself is seen at the first tick. Apps that note the tap and build the page from their
 * own UI timer do it every 250 to 500 ms, so 500 ms and one tick. Without an end, a row that a timer adds minutes later
 * would take the focus. Ticks, not a clock: they wait while a handler blocks the UI task to build its page. */
#define RET_LOOKS 6

/* From here a change of the page moves its focus off Return to Sentinel. */
static void ret_arm(void)
{
    if (ret_has_focus()) {
        s_ret_armed = true;
        s_ret_looks = RET_LOOKS;
        s_ret_print = page_print();
    }
}

/* Before a sync and a touch: was the page switched while its focus is on Return to Sentinel? After Esc in a text
 * field, when that field is gone. Else only just after the user did something else than press a key there (a touch, a
 * dialog): a page that changes under a focus the user moved there and sees leaves it alone. */
static void ret_watch(void)
{
    bool dialog = front_scope() != lv_screen_active();
    if (!ret_has_focus()) {
        s_esc_field = NULL;
        s_esc_lost = s_ret_armed = s_ret_left = false;
        s_ret_dialog = dialog;
        return;
    }
    bool counts = s_ret_armed && (s_ret_looks > 0 || !dialog);         /* 0 with a dialog up: see ret_tick() */
    s_ret_left |= s_esc_lost || (s_esc_field && !shown(s_esc_field)) || (counts && page_print() != s_ret_print);
    if (dialog && !s_ret_dialog && !s_ret_armed) {
        ret_arm();                      /* it opened with no touch: from code */
    } else if (!dialog && s_ret_dialog) {
        s_ret_looks = RET_LOOKS;        /* it closed: the page may follow a moment later */
    }
    s_ret_dialog = dialog;
}

/* After each tick's ret_watch(): the touch is over after RET_LOOKS of them. While a dialog is in front, what the page
 * does behind it from then on does not count, until the dialog is used again or closes. */
static void ret_tick(void)
{
    if (s_ret_armed && (s_ret_looks == 0 || --s_ret_looks == 0)) {
        s_ret_armed = s_ret_dialog;
        s_ret_print = s_ret_dialog ? page_print() : 0;
    }
}

/* A key: in a dialog it may switch the page behind it, as a touch does. On the page the ring shows where the focus is,
 * and a page that changes leaves it there. */
static void ret_key(void)
{
    s_ret_armed = false;
    if (front_scope() != lv_screen_active()) {
        ret_arm();
    }
}

/* A control that reads keys (a text field, a console, a PIN pad) and was on the page before it changed, or any while
 * the field Esc was pressed in is still there (esc_field; after a dialog the group no longer knows the page's).
 * No page switch put it there, and in it the next Esc might not leave. */
static bool old_reader(lv_obj_t *o, bool esc_field)
{
    return takes_keys(o) && (esc_field || index_of(o) >= 0);
}

/* Off Return to Sentinel, not into an old_reader(): the page's other controls, by the rule of default_focus(). NULL:
 * there is none. */
static lv_obj_t *other_control(lv_obj_t *scope, lv_obj_t **c, int n, bool esc_field)
{
    static lv_obj_t *rest[MAX_CANDS];
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (!has_marker(c[i], return_marker) && !old_reader(c[i], esc_field)) {
            rest[m++] = c[i];
        }
    }
    return default_focus(scope, rest, m, false, true);
}

/* Keep the group equal to the controls of the front-most scope. */
static void sync_group(void)
{
    static lv_obj_t *now[MAX_CANDS];
    lv_obj_t *scope = front_scope();
    int n = 0;
    lv_obj_update_layout(scope);
    s_held = held_button(scope);
    collect(scope, scope, now, &n);
    bool same = !s_dirty && scope == s_scope && n == s_ncands && !memcmp(now, s_cands, sizeof(lv_obj_t *) * (size_t)n);
    /* The same addresses can be new objects (a list cleared and filled again): those are not in the group. */
    for (int i = 0; same && i < n; i++) {
        same = lv_obj_get_group(now[i]) == s_group;
    }
    bool page = scope == lv_screen_active();
    ret_watch();
    lv_obj_t *ret = page && s_ret_left ? page_focus() : NULL;   /* Return to Sentinel, which loses the focus */
    bool esc_field = ret && s_esc_field && shown(s_esc_field);
    if (ret) {
        s_ret_armed = s_ret_left = false;       /* done */
    }
    if (ret && !esc_field) {
        s_esc_field = NULL;                     /* once: Return to Sentinel may be all there is */
        s_esc_lost = false;
    }
    if (same && !s_pushed && !ret) {        /* pushed: the control hid itself and is back (a refresh) */
        s_app_focus = NULL;
        return;
    }
#if LV_USE_DROPDOWN
    /* Rebuilding sends the focused control DEFOCUSED, and LVGL closes a dropdown's list on that: while the
     * list is open the rebuild waits, and runs once it closed (issue 122). */
    lv_obj_t *open = lv_group_get_focused(s_group);
    if (scope == s_scope && !s_focus_lost && open && lv_obj_check_type(open, &lv_dropdown_class) &&
        lv_dropdown_is_open(open)) {
        for (int i = 0; i < n; i++) {
            if (now[i] == open) {
                s_app_focus = NULL;
                return;
            }
        }
    }
#endif
    bool new_scope = scope != s_scope;
    lv_obj_t *keep = lv_group_get_focused(s_group);
    /* On Return to Sentinel, and neither the user nor the app put it there: it does not stay. */
    bool pushed = page && !new_scope && s_pushed && keep && keep != s_app_focus;
    bool drop = pushed || (ret && keep == ret) ||
                (page && !new_scope && keep && keep == s_alone && keep != s_app_focus && n > 1);
    int pushed_at = s_pushed_at;
    bool from_dialog = page && s_scope && !s_scope_page;
    if (new_scope && s_scope == lv_screen_active() && !s_page_focus) {
        /* A dialog opens over the page. gfx_kbd_focus() may have recorded the page's focus
         * already, when the app moved the focus into the dialog before this sync. */
        s_page_focus = s_focus_lost ? NULL : keep;
        s_page_lost = s_focus_lost;
        s_page_index = s_focus_lost ? s_lost_index : index_of(keep);
        add_marker(s_page_focus, focus_watch);
    }
    /* A page that had the focus before: not a first build (nothing was focused, also a page first seen
     * under a start-up dialog), which opens on its own first field as it always did. */
    bool again = page && (s_resuming || (from_dialog ? s_page_focus || s_page_lost
                                                     : s_focus_lost || keep || (s_scope && new_scope)));
    /* Deleted or disabled, not hidden: the focus keeps its place (neighbour()), and Esc's control is not
     * picked. Another screen is a page switch, as a hidden control is. */
    bool gone = false;
    int at = -1;
    if (again && !s_resuming) {
        if (from_dialog) {
            gone = !ret && (s_page_lost || (s_page_focus && inside(s_page_focus, scope) && shown(s_page_focus)));
            at = s_page_index;
        } else if (!new_scope) {
            gone = s_focus_lost || (keep && inside(keep, scope) && shown(keep));
            at = s_focus_lost ? s_lost_index : index_of(keep);
            if (drop && !s_focus_lost) {
                gone = pushed;              /* the control now at the place of the one that hid itself */
                at = pushed_at;
            }
        }
    }
    lv_obj_t *back_to = NULL;
    if (page) {
        back_to = s_page_focus != ret ? s_page_focus : NULL;    /* ... and closes: back where we were */
        s_page_focus = NULL;
        s_page_lost = false;
    }
    lv_obj_t *was_on = lv_group_get_focused(s_group);
    regroup_begin();
    for (int i = 0; i < n; i++) {
        lv_group_add_obj(s_group, now[i]);
        if (!has_marker(now[i], styled_marker)) {
            lv_obj_add_style(now[i], &s_focus_style, LV_STATE_FOCUSED);
            /* A touch must not take the keyboard focus: LVGL scrolls a newly focused
             * control into view, which would jerk a list just as a drag starts. A text
             * field is the exception: the one tapped is the one typed into. */
            if (!takes_keys(now[i])) {
                lv_obj_remove_flag(now[i], LV_OBJ_FLAG_CLICK_FOCUSABLE);
            }
            add_marker(now[i], styled_marker);
        }
    }
    /* The focus stays where it is within the same scope, and also into a new one when the app
     * put it there itself (gfx_kbd_focus() on the control that opened a dialog, as it closes). */
    bool kept = false;
    for (int i = 0; i < n && keep && (!new_scope || keep == s_app_focus) && !s_focus_lost && !drop; i++) {
        kept |= now[i] == keep;
    }
    /* What the app focused itself since the last sync wins over the way back, even when the
     * group did not hold it at the time (the dialog's controls were still in it) or the focused
     * control was deleted since (s_focus_lost). s_app_focus is cleared by every sync. */
    for (int i = 0; i < n && s_app_focus && !kept; i++) {
        if (now[i] == s_app_focus) {
            keep = s_app_focus;
            kept = true;
        }
    }
    for (int i = 0; i < n && back_to && !kept; i++) {
        if (now[i] == back_to) {
            keep = back_to;
            kept = true;
        }
    }
    /* The keyboard came back after the remote-key hold ran out (or was unplugged): the group was emptied,
     * and the first control in it is not where the user was. Back to where the focus was, else to what the
     * app focused, else to the page's Back (issue 130). The same for a page whose focused control
     * went with a page or tab switch (issue 128), except that a control that reads keys comes before Esc's, and
     * that Return to Sentinel is passed over (default_focus()).
     * A dialog keeps its own default (its text field). */
    lv_obj_t *esc = NULL;
    for (int i = 0; i < n && s_resuming && !kept; i++) {
        if (s_resume_focus && now[i] == s_resume_focus && s_resume_focus != ret) {
            keep = s_resume_focus;
            kept = true;
        }
    }
    for (int i = 0; i < n && (s_resuming || (again && !gone)) && !kept; i++) {
        if (s_init_focus && now[i] == s_init_focus && !(ret && old_reader(s_init_focus, esc_field))) {
            keep = s_init_focus;
            kept = true;
        }
    }
    if (s_resuming && !kept && scope == lv_screen_active()) {
        lv_obj_t *m = find_escape(scope);
        for (int i = 0; i < n && m && !esc; i++) {
            esc = now[i] == m && usable(m) && !has_marker(m, return_marker) ? m : NULL;
        }
    }
    s_resuming = false;
    s_resume_focus = NULL;
    s_focus_lost = false;
    lv_obj_t *f = kept ? keep : esc ? esc : gone ? neighbour(scope, now, n, at) : default_focus(scope, now, n, false, again);
    if (ret && !kept && f && old_reader(f, esc_field)) {
        lv_obj_t *other = other_control(scope, now, n, esc_field);
        /* None: the reader it is, except back into the field Esc was pressed in or one beside it. */
        kept = !other && esc_field;
        f = other ? other : esc_field ? ret : f;
    }
    if (f) {
        lv_group_focus_obj(f);
        if (again && !kept && !takes_keys(f)) {     /* a PIN pad with its own keys would take Enter as a button */
            select_button(f);
        }
    }
    regroup_end();
    lv_obj_t *on = lv_group_get_focused(s_group);
    regroup_settle(was_on, on);
    bool alone = kept ? on == s_alone && on != s_app_focus && n == 1 : again || n == 1;
    s_alone = page && on && alone && has_marker(on, return_marker) ? on : NULL;
    s_pushed = false;
    /* One ring, on the focused control. A control can carry LV_STATE_FOCUSED from outside the group:
     * LVGL focuses a tapped object by itself when it is in no group (the keyboard was absent, so the
     * group was empty, and the control was not styled yet, so it was still click-focusable). The
     * ring style it gets above would then draw beside the real one, and no focus move clears it
     * (issue 91). */
    for (int i = 0; i < n; i++) {
        if (now[i] != f && lv_obj_has_state(now[i], LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY | LV_STATE_EDITED)) {
            lv_obj_remove_state(now[i], LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY | LV_STATE_EDITED);
        }
    }
    memcpy(s_cands, now, sizeof(lv_obj_t *) * (size_t)n);
    s_ncands = n;
    s_scope = scope;
    s_scope_page = page;
    s_dirty = false;
    s_app_focus = NULL;
}

static kbd_rect_t rect_of(lv_obj_t *o)
{
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    kbd_rect_t r = {a.x1, a.y1, a.x2, a.y2};
    return r;
}

static kbd_dir_t nav_dir(lv_dir_t dir)
{
    return dir == LV_DIR_LEFT ? KBD_LEFT : dir == LV_DIR_RIGHT ? KBD_RIGHT : dir == LV_DIR_TOP ? KBD_UP : KBD_DOWN;
}

/* Arrow keys: the nearest control in that direction, preferring ones in line
 * (kbd_nav_cost). False when there is none, and the focus stays. */
static bool move(lv_dir_t dir)
{
    static lv_obj_t *c[MAX_CANDS];
    lv_obj_t *scope = front_scope();
    lv_obj_t *from = lv_group_get_focused(s_group);
    int n = 0;
    collect(scope, scope, c, &n);
    if (!from) {
        lv_obj_t *start = default_focus(scope, c, n, true, false);
        focus(start);
        return start != NULL;
    }
    kbd_rect_t a = rect_of(from);
    lv_obj_t *best = NULL;
    int64_t best_d = INT64_MAX;
    for (int i = 0; i < n; i++) {
        if (c[i] == from) {
            continue;
        }
        kbd_rect_t b = rect_of(c[i]);
        int64_t d = kbd_nav_cost(&a, &b, nav_dir(dir));
        if (d >= 0 && d < best_d) {
            best_d = d;
            best = c[i];
        }
    }
    focus(best);
    return best != NULL;
}

#if LV_USE_BUTTONMATRIX
/* An arrow in a button matrix chooses inside it, except past its edge (Up in its top
 * row, Left on the first button of a row...), where it leaves for the next control. */
static bool btnm_edge(lv_obj_t *o, lv_dir_t dir)
{
    enum { MAX_BTNS = 128 };
    static kbd_rect_t areas[MAX_BTNS];
    static bool skip[MAX_BTNS];
    lv_buttonmatrix_t *m = (lv_buttonmatrix_t *)o;
    uint32_t sel = lv_buttonmatrix_get_selected_button(o);
    if (sel == LV_BUTTONMATRIX_BUTTON_NONE || m->btn_cnt > MAX_BTNS) {
        return false;
    }
    for (uint32_t i = 0; i < m->btn_cnt; i++) {
        lv_area_t *b = &m->button_areas[i];
        areas[i] = (kbd_rect_t){b->x1, b->y1, b->x2, b->y2};
        skip[i] = m->ctrl_bits[i] & (LV_BUTTONMATRIX_CTRL_HIDDEN | LV_BUTTONMATRIX_CTRL_DISABLED);
    }
    return kbd_nav_btnm_edge(areas, skip, m->btn_cnt, sel, nav_dir(dir));
}
#endif

static bool scrolls_vertically(lv_obj_t *o)
{
    return lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && (lv_obj_get_scroll_dir(o) & LV_DIR_VER) &&
           lv_obj_get_scroll_top(o) + lv_obj_get_scroll_bottom(o) > 0;
}

/* The first object under `o` that has something to scroll, depth first. */
static lv_obj_t *find_scrollable(lv_obj_t *o, int depth)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        return NULL;
    }
    if (scrolls_vertically(o)) {
        return o;
    }
    uint32_t n = depth < 4 ? lv_obj_get_child_count(o) : 0;
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *s = find_scrollable(lv_obj_get_child(o, i), depth + 1);
        if (s) {
            return s;
        }
    }
    return NULL;
}

static void page_scroll(int sign)
{
    /* The list the focused control is in; with the focus elsewhere (the rail, a header
     * button) the page or dialog in front. */
    lv_obj_t *f = lv_group_get_focused(s_group), *target = NULL;
    for (lv_obj_t *p = f ? lv_obj_get_parent(f) : NULL; p && !target; p = lv_obj_get_parent(p)) {
        if (scrolls_vertically(p)) {
            target = p;
        }
    }
    if (!target) {
        target = find_scrollable(front_scope(), 0);
    }
    if (target) {
        /* A positive dy moves the content down, towards the top of the page. */
        lv_obj_scroll_by_bounded(target, 0, sign * lv_obj_get_height(target) * 4 / 5, LV_ANIM_ON);
    }
}

#if LV_USE_KEYBOARD
/* The front-most on-screen keyboard under `o` that shows: the last child first, depth first. */
static lv_obj_t *shown_keyboard_in(lv_obj_t *o, int depth)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        return NULL;
    }
    if (is_keyboard(o)) {
        return o;
    }
    for (int32_t i = depth < 16 ? (int32_t)lv_obj_get_child_count(o) - 1 : -1; i >= 0; i--) {
        lv_obj_t *kb = shown_keyboard_in(lv_obj_get_child(o, i), depth + 1);
        if (kb) {
            return kb;
        }
    }
    return NULL;
}
#endif

/* An on-screen keyboard that shows, on the top layer or the screen. They are hidden while the keyboard
 * is attached (tick), so this finds one only on the first key after it attaches. */
static lv_obj_t *shown_keyboard(void)
{
#if LV_USE_KEYBOARD
    lv_obj_t *kb = shown_keyboard_in(lv_layer_top(), 0);
    return kb ? kb : shown_keyboard_in(lv_screen_active(), 0);
#else
    return NULL;
#endif
}

static void show_onscreen_keyboards(lv_obj_t *o, bool show);

/* Esc while an on-screen keyboard shows: what its close key does to it (LV_EVENT_CANCEL), to the
 * keyboard only. The app's handler usually hides it; if it still shows, it is hidden as the attached
 * keyboard hides them all (tick). The dialog stays. */
static void cancel_keyboard(lv_obj_t *kb)
{
    if (lv_obj_send_event(kb, LV_EVENT_CANCEL, NULL) == LV_RESULT_OK && shown(kb)) {
        show_onscreen_keyboards(kb, false);
    }
}

#if LV_USE_KEYBOARD
static lv_obj_t *keyboard_for(lv_obj_t *o, lv_obj_t *ta, int depth)
{
    /* Hidden ones too: an attached A164 hides every on-screen keyboard (show_onscreen_keyboards). */
    if (is_keyboard(o)) {
        return lv_keyboard_get_textarea(o) == ta ? o : NULL;
    }
    uint32_t n = depth < 16 ? lv_obj_get_child_count(o) : 0;
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *kb = keyboard_for(lv_obj_get_child(o, i), ta, depth + 1);
        if (kb) {
            return kb;
        }
    }
    return NULL;
}
#endif

/* The on-screen keyboard that types into `ta`, if there is one: anywhere on the screen or the
 * top layer, not only beside the field (an app may keep one keyboard for a whole page). */
static lv_obj_t *bound_keyboard(lv_obj_t *ta)
{
#if LV_USE_KEYBOARD
    lv_obj_t *kb = keyboard_for(lv_layer_top(), ta, 0);
    return kb ? kb : keyboard_for(lv_screen_active(), ta, 0);
#else
    (void)ta;
    return NULL;
#endif
}

/* The control marked with gfx_kbd_mark_escape() in the dialog (or page) in front, if it can be pressed. */
static lv_obj_t *escape_control(void)
{
    lv_obj_t *esc = find_escape(front_scope());
    return esc && usable(esc) ? esc : NULL;
}

/* Esc on anything but a field that takes it: hides an on-screen keyboard that shows, else presses the
 * marked control. One event either way (gfx.h, "Esc"). */
static void escape(void)
{
    lv_obj_t *kb = shown_keyboard();
    if (kb) {
        cancel_keyboard(kb);
        return;
    }
    lv_obj_t *esc = escape_control();
    if (esc) {
        lv_obj_send_event(esc, LV_EVENT_CLICKED, NULL);
    }
}

/*
 * Enter in a one-line field: what the on-screen keyboard's OK key does, so an app sees the same events
 * from the A164 as from a touch. LVGL sends READY to the keyboard, then, if the keyboard is still there,
 * to the field it types into. The keyboard may be hidden: the attached A164 hides them all, and an app
 * keeps its OK on the keyboard's READY. Without an on-screen keyboard the field alone gets it.
 */
static void field_enter(lv_obj_t *field)
{
    lv_obj_t *kb = bound_keyboard(field);
    if (!kb) {
        lv_obj_send_event(field, LV_EVENT_READY, NULL);
        return;
    }
#if LV_USE_KEYBOARD
    if (lv_obj_send_event(kb, LV_EVENT_READY, NULL) != LV_RESULT_OK) {
        return;                         /* a handler deleted the keyboard */
    }
    lv_obj_t *ta = lv_keyboard_get_textarea(kb);
    if (ta) {
        lv_obj_send_event(ta, LV_EVENT_READY, NULL);
    }
#endif
}

/*
 * Esc in a text field, one event for the app (gfx.h, "Esc"):
 *   - its on-screen keyboard shows: CANCEL to that keyboard, which hides; the dialog stays;
 *   - on a page (no dialog in front): CANCEL to its keyboard, hidden as it is, or with none bound to the
 *     field; then, if the field still has the focus, the focus goes to the marked control without
 *     pressing it. One Esc while typing never leaves the app (Return to Sentinel is the marked control
 *     of a first screen); the next one presses it. A handler that moves the focus itself keeps its choice;
 *   - in a dialog the marked control is pressed, which closes the dialog;
 *   - else (nothing marked) CANCEL to its keyboard, hidden as it is, or with no keyboard to the field.
 * Until v0.28.0 a bound keyboard, shown or hidden, got CANCEL and then the field got it too, and the
 * marked control was pressed only with no keyboard bound.
 */
static void field_escape(lv_obj_t *field)
{
    lv_obj_t *kb = bound_keyboard(field);
    if (kb && shown(kb)) {
        cancel_keyboard(kb);
        return;
    }
    lv_obj_t *esc = escape_control();
    if (front_scope() == lv_screen_active()) {
        /* Watched from here: a handler of CANCEL or DEFOCUSED may delete the field, and focus_watch() then clears
         * s_esc_field (a new object may have its address). It counts while the focus is on Return to Sentinel, also
         * when the handler put it there; ret_watch() forgets it otherwise. */
        s_esc_field = field;
        s_esc_lost = false;
        add_marker(field, focus_watch);
        bool there = lv_obj_send_event(kb ? kb : field, LV_EVENT_CANCEL, NULL) == LV_RESULT_OK;
        esc = escape_control();         /* the handler may have rebuilt the page */
        if (there && s_esc_field && esc && lv_group_get_focused(s_group) == field) {
            focus(esc);
        }
        return;
    }
    if (esc) {
        lv_obj_send_event(esc, LV_EVENT_CLICKED, NULL);
    } else {
        lv_obj_send_event(kb ? kb : field, LV_EVENT_CANCEL, NULL);
    }
}

/* ------------------------------------------------------------ keys */

static char ascii(uint8_t code, bool shift)
{
    static const char plain[] = "abcdefghijklmnopqrstuvwxyz1234567890";
    static const char shifted[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()";
    static const char sym[] = " -=[]\\\\;'`,./";        /* 0x2C .. 0x38 */
    static const char sym_s[] = " _+{}||:\"~<>?";
    if (code >= 0x04 && code <= 0x27) {
        return shift ? shifted[code - 0x04] : plain[code - 0x04];
    }
    if (code >= K_SPACE && code <= 0x38) {
        return shift ? sym_s[code - K_SPACE] : sym[code - K_SPACE];
    }
    return 0;
}

static bool repeats(uint8_t code)
{
    return code == K_BKSP || code == K_DEL || (code >= K_RIGHT && code <= K_UP) || ascii(code, false);
}

/* A dropdown has no child label: it is known by its text (lv_dropdown_set_text) if it has one, else by
 * the chosen option. NULL for anything else. The text is valid until the next call. */
static const char *dropdown_name(lv_obj_t *o)
{
#if LV_USE_DROPDOWN
    static char buf[64];
    if (!lv_obj_check_type(o, &lv_dropdown_class)) {
        return NULL;
    }
    const char *t = lv_dropdown_get_text(o);
    if (t && *t) {
        return t;
    }
    buf[0] = 0;
    lv_dropdown_get_selected_str(o, buf, sizeof(buf));
    return buf[0] ? buf : NULL;
#else
    (void)o;
    return NULL;
#endif
}

/* What a control is known by: its first label that is a word, not an icon or initials. */
static const char *known_as(lv_obj_t *o, int depth)
{
    if (is_secret(o)) {
        return NULL;
    }
    const char *dd = dropdown_name(o);
    if (dd) {
        return strlen(dd) > 0 && isalnum((unsigned char)dd[0]) ? dd : NULL;
    }
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char *t = lv_label_get_text(o);
        return t && strlen(t) > 2 && isalnum((unsigned char)t[0]) ? t : NULL;
    }
    uint32_t n = depth < 4 ? lv_obj_get_child_count(o) : 0;
    for (uint32_t i = 0; i < n; i++) {
        const char *t = known_as(lv_obj_get_child(o, i), depth + 1);
        if (t) {
            return t;
        }
    }
    return NULL;
}

/* A letter or digit typed outside a text field: focus the next control whose name starts
 * with it. In a long list that is quicker than the arrow keys. */
static void jump_to(char c)
{
    int n = (int)lv_group_get_obj_count(s_group), start = -1;
    lv_obj_t *f = lv_group_get_focused(s_group);
    for (int i = 0; i < n; i++) {
        if (lv_group_get_obj_by_index(s_group, (uint32_t)i) == f) {
            start = i;
        }
    }
    for (int k = 1; k <= n; k++) {
        lv_obj_t *o = lv_group_get_obj_by_index(s_group, (uint32_t)((start + k + n) % n));
        const char *t = known_as(o, 0);
        if (t && tolower((unsigned char)t[0]) == tolower((unsigned char)c)) {
            lv_group_focus_obj(o);
            lv_obj_scroll_to_view_recursive(o, LV_ANIM_ON);
            return;
        }
    }
}

/*
 * The outline says where the keyboard is, so it is drawn after a key and hidden when the
 * screen is touched: a touch does not move the keyboard focus (below), and the outline would
 * go on marking a control the user is not using, even the rail button of another page. The
 * focus itself stays; the next key shows it where it was, and does nothing else if it would act
 * on that control (acts_on()).
 */
static void ring_show(bool show)
{
    if (show != s_ring_hidden) {
        return;
    }
    s_ring_hidden = !show;
    lv_style_set_outline_opa(&s_focus_style, show ? LV_OPA_COVER : LV_OPA_TRANSP);
    lv_obj_report_style_change(&s_focus_style);
}

static bool inside(lv_obj_t *o, lv_obj_t *scope)
{
    for (; o; o = lv_obj_get_parent(o)) {
        if (o == scope) {
            return true;
        }
    }
    return false;
}

static void app_focus(lv_obj_t *obj, bool scroll);
static void way_back(lv_obj_t *obj);

/* The finger is up; LVGL sends this before the control's own RELEASED and CLICKED, whose handlers switch pages. */
static void on_release(lv_event_t *e)
{
    (void)e;
    if (s_group) {
        ret_watch();                    /* a swipe may have switched the page already */
        ret_arm();
    }
}

/*
 * A press on the screen. The ring hides, and a text field of the dialog or page in front takes the
 * keyboard focus: what is typed goes where the user tapped (issue 93). It runs from the touch input
 * device's PRESSED, which LVGL sends before the field's own PRESSED and CLICKED, so an app that shows
 * its on-screen keyboard on CLICKED and hides it on DEFOCUSED sees the old field's DEFOCUSED first.
 * Only the focus moves: no on-screen keyboard is shown or hidden here.
 */
static void on_touch(lv_event_t *e)
{
    ring_show(false);
    if (s_group) {
        ret_watch();                    /* what the last touch did, before this one counts */
        ret_arm();
    }
    lv_obj_t *o = lv_event_get_param(e);
    if (!s_group || !o || !is_textarea(o) || !usable(o) || !inside(o, front_scope())) {
        return;
    }
    if (!lv_obj_has_flag(o, LV_OBJ_FLAG_CLICK_FOCUSABLE)) {
        app_focus(o, false);        /* LVGL will not focus it: do it here */
        return;
    }
    /* LVGL focuses a click-focusable object itself right after this, in its group if it has one (and
     * scrolls it into view). Doing it here too would send it FOCUSED twice: LVGL sends FOCUSED again
     * when the focused object is focused again. So only make sure it is in the group, and remember it
     * as the app's choice, which the next sync keeps (also the first sync after the keyboard attaches). */
    way_back(o);
    s_app_focus = o;
    add_marker(o, focus_watch);     /* forgotten if it is deleted first */
    if (!lv_obj_get_group(o) && lv_group_get_obj_count(s_group) > 0) {
        /* The group's focus moves to it, and the field that had it gets DEFOCUSED. (Into an empty group,
         * LVGL would focus the first object as it is added and then again: LVGL then focuses it outside
         * any group, nothing else is focused there, and s_app_focus brings it in when the keyboard attaches.) */
        lv_group_add_obj(s_group, o);
    }
}

/* A control as large as the screen (a full-screen view): its ring would be drawn outside the screen. */
static bool fills_screen(lv_obj_t *o)
{
    lv_area_t a, scr;
    lv_obj_get_coords(o, &a);
    lv_obj_get_coords(lv_screen_active(), &scr);
    return a.x1 <= scr.x1 && a.y1 <= scr.y1 && a.x2 >= scr.x2 && a.y2 >= scr.y2;
}

/*
 * `k` would press `f` or change its value. When no ring marked `f` as the key came (a touch hid it, or there was no
 * keyboard), such a key only shows the ring (issue 151). Not in a control that reads keys: a text field has its
 * cursor, and the header of a full-screen view draws its own ring. Nor in an open dropdown, whose list is in front.
 */
static bool acts_on(lv_obj_t *f, uint8_t k)
{
    if (takes_keys(f) || fills_screen(f)) {
        return false;
    }
    switch (k) {
    case K_ENTER:
    case K_KP_ENTER:
    case K_SPACE:
#if LV_USE_DROPDOWN
        return !lv_obj_check_type(f, &lv_dropdown_class) || !lv_dropdown_is_open(f);
#else
        return true;
#endif
    case K_LEFT:
    case K_RIGHT:
        return is_slider(f);
#if LV_USE_ROLLER
    case K_UP:
    case K_DOWN:
        return lv_obj_check_type(f, &lv_roller_class);
#endif
    default:
        return false;
    }
}

/*
 * One key press. Navigation is done here; keys LVGL itself should see (text,
 * cursor, Enter on a control, Tab) are returned to be delivered through the indev.
 * Anything done here may delete the scope: the group is rebuilt afterwards.
 */
static uint32_t handle(board_kbd_event_t ev)
{
    lv_display_trigger_activity(NULL);          /* an app's screen policy wakes it */
    bool unmarked = s_ring_hidden || s_ring_off;
    s_ring_off = false;
    ring_show(true);
    lv_obj_t *scope = front_scope();
    lv_obj_t *any = find_marked(scope, anykey_marker);
    if (any) {
        lv_obj_send_event(any, LV_EVENT_PRESSED, NULL);
        s_dirty = true;
        return 0;
    }
    sync_group();
    ret_key();
    uint8_t k = ev.keycode;
    lv_obj_t *f = lv_group_get_focused(s_group);
    /* A terminal takes every key as it comes; one it hands back is navigation, as for a
     * plain control (its way out, typically Esc with a modifier, presses the marked one). */
    int r = raw_find(f);
    if (r >= 0 && s_raw[r].fn(f, k, ev.modifier, s_raw[r].arg)) {
        return 0;
    }
    bool raw = r >= 0;
    if (unmarked && f && acts_on(f, k)) {
        lv_obj_scroll_to_view_recursive(f, LV_ANIM_ON);     /* the touch may have scrolled it away */
        s_rep.keycode = 0;                      /* held down, it does not act either */
        return 0;
    }
    /* These may open, close or rebuild what is on screen, so the group is rebuilt at the next sync.
     * Not for a dropdown that takes them itself: Enter or Space opens its list or picks from it, Esc
     * closes the open list. Rebuilding sends the dropdown DEFOCUSED, and LVGL closes the list on it,
     * so the list Enter had just opened shut at the next tick. (A pick that changes the page still
     * changes the controls, and a sync rebuilds the group whenever they change.) */
    bool dd_takes = false;
#if LV_USE_DROPDOWN
    if (f && lv_obj_check_type(f, &lv_dropdown_class)) {
        dd_takes = k != K_ESC || lv_dropdown_is_open(f);
    }
#endif
    s_dirty |= (k == K_ENTER || k == K_KP_ENTER || k == K_SPACE || k == K_ESC) && !dd_takes;
    bool shift = ev.modifier & MOD_SHIFT;
    bool chord = ev.modifier & (MOD_CTRL | MOD_ALT);

    if (f && !raw && takes_keys(f) && !is_textarea(f)) {
        switch (k) {
        case K_ENTER:
        case K_KP_ENTER: return LV_KEY_ENTER;
        case K_ESC: return LV_KEY_ESC;
        case K_TAB: return shift ? LV_KEY_PREV : LV_KEY_NEXT;
        case K_BKSP: return LV_KEY_BACKSPACE;
        case K_DEL: return LV_KEY_DEL;
        case K_LEFT: return LV_KEY_LEFT;
        case K_RIGHT: return LV_KEY_RIGHT;
        case K_UP: return LV_KEY_UP;
        case K_DOWN: return LV_KEY_DOWN;
        case K_HOME: return LV_KEY_HOME;
        case K_END: return LV_KEY_END;
        default: return chord ? 0 : (uint32_t)(uint8_t)ascii(k, shift);
        }
    }

    if (f && !raw && is_textarea(f)) {
        bool one_line = one_line_field(f);
        switch (k) {
        case K_ENTER:
        case K_KP_ENTER:
            if (!one_line) {
                return LV_KEY_ENTER;
            }
            field_enter(f);                    /* the dialog's OK, as the on-screen OK key */
            return 0;
        case K_ESC:
            field_escape(f);
            return 0;
        case K_TAB: return shift ? LV_KEY_PREV : LV_KEY_NEXT;
        case K_BKSP: return LV_KEY_BACKSPACE;
        case K_DEL: return LV_KEY_DEL;
        case K_LEFT: return LV_KEY_LEFT;
        case K_RIGHT: return LV_KEY_RIGHT;
        case K_HOME: return LV_KEY_HOME;
        case K_END: return LV_KEY_END;
        case K_UP:
        case K_DOWN:
            if (!one_line) {
                return k == K_UP ? LV_KEY_UP : LV_KEY_DOWN;
            }
            move(k == K_UP ? LV_DIR_TOP : LV_DIR_BOTTOM);
            return 0;
        default:
            return chord ? 0 : (uint32_t)(uint8_t)ascii(k, shift);
        }
    }

    if (f && wants_arrows(f)) {
        lv_dir_t dir = k == K_LEFT ? LV_DIR_LEFT : k == K_RIGHT ? LV_DIR_RIGHT : k == K_UP ? LV_DIR_TOP : LV_DIR_BOTTOM;
        bool arrow = k == K_LEFT || k == K_RIGHT || k == K_UP || k == K_DOWN;
        (void)dir;              /* unused when the app builds neither widget */
        (void)arrow;
#if LV_USE_BUTTONMATRIX
        if (arrow && lv_obj_check_type(f, &lv_buttonmatrix_class) && btnm_edge(f, dir) && move(dir)) {
            return 0;
        }
#endif
#if LV_USE_ROLLER
        /* A roller chooses with Up and Down; Left and Right go to the next control. */
        if ((k == K_LEFT || k == K_RIGHT) && lv_obj_check_type(f, &lv_roller_class)) {
            move(dir);
            return 0;
        }
#endif
        switch (k) {
        case K_LEFT: return LV_KEY_LEFT;
        case K_RIGHT: return LV_KEY_RIGHT;
        case K_UP: return LV_KEY_UP;
        case K_DOWN: return LV_KEY_DOWN;
        case K_ESC:
#if LV_USE_DROPDOWN
            if (lv_obj_check_type(f, &lv_dropdown_class)) {
                return LV_KEY_ESC;              /* closes the open list */
            }
#endif
            break;
        default: break;
        }
    }

    switch (k) {
    case K_ENTER:
    case K_KP_ENTER:
    case K_SPACE:
        return f ? LV_KEY_ENTER : 0;            /* nothing focused: an arrow picks a start */
    case K_ESC: escape(); return 0;
    case K_TAB: return shift ? LV_KEY_PREV : LV_KEY_NEXT;
    case K_LEFT:
    case K_RIGHT:
#if LV_USE_SLIDER
        if (f && is_slider(f)) {
            /* A twentieth of the range per press, finished like a touch drag (the
             * page saves the value on release). */
            int32_t min = lv_slider_get_min_value(f), max = lv_slider_get_max_value(f);
            int32_t step = (max - min) / 20 > 0 ? (max - min) / 20 : 1;
            lv_slider_set_value(f, lv_slider_get_value(f) + (k == K_LEFT ? -step : step), LV_ANIM_OFF);
            lv_obj_send_event(f, LV_EVENT_VALUE_CHANGED, NULL);
            lv_obj_send_event(f, LV_EVENT_RELEASED, NULL);
            return 0;
        }
#endif
        move(k == K_LEFT ? LV_DIR_LEFT : LV_DIR_RIGHT);
        return 0;
    case K_UP: move(LV_DIR_TOP); return 0;
    case K_DOWN: move(LV_DIR_BOTTOM); return 0;
    case K_PGUP: page_scroll(1); return 0;
    case K_PGDN: page_scroll(-1); return 0;
    default: {
        char c = chord ? 0 : ascii(k, shift);
        if (isalnum((unsigned char)c)) {
            jump_to(c);
        }
        return 0;
    }
    }
}

/* Next press from the keyboard, or a repeat of the key still held down. */
static bool next_press(board_kbd_event_t *ev)
{
    int64_t now = esp_timer_get_time();
    while (board_kbd_get(ev)) {
        if (ev->keycode == 0) {
            s_rep.keycode = 0;                  /* released */
            continue;
        }
        s_rep = *ev;
        s_rep_at = now + REPEAT_DELAY;
        return true;
    }
    if (s_rep.keycode && repeats(s_rep.keycode) && now >= s_rep_at && kbd_present()) {
        s_rep_at = now + REPEAT_EVERY;
        *ev = s_rep;
        return true;
    }
    return false;
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->key = s_out_key;
    if (s_out_release) {
        s_out_release = false;
        data->state = LV_INDEV_STATE_RELEASED;
        data->continue_reading = true;          /* there may be more queued */
        return;
    }
    data->state = LV_INDEV_STATE_RELEASED;
    uint32_t lk;
    if (s_injected && xQueueReceive(s_injected, &lk, 0) == pdTRUE) {
        ring_show(true);
        s_out_key = lk;
        s_out_release = true;
        data->key = lk;
        data->state = LV_INDEV_STATE_PRESSED;
        data->continue_reading = true;
        return;
    }
    board_kbd_event_t ev;
    while (next_press(&ev)) {
        if (s_group && keys_secret(lv_group_get_focused(s_group))) {
            s_secret_us = esp_timer_get_time();     /* `kbd` hides this key and the ones before */
        }
        uint32_t key = handle(ev);
        if (key) {
            s_out_key = key;
            s_out_release = true;
            data->key = key;
            data->state = LV_INDEV_STATE_PRESSED;
            data->continue_reading = true;
            return;
        }
    }
}

/* ------------------------------------------------------------ rotation */

static void prompt_close(void)
{
    if (s_prompt) {
        lv_obj_delete_async(s_prompt);
        s_prompt = NULL;
    }
}

static void on_prompt_no(lv_event_t *e)
{
    (void)e;
    prompt_close();
}

static void on_prompt_yes(lv_event_t *e)
{
    (void)e;
    gfx_set_rotation(KBD_ROTATION);
    if (s_on_turn) {
        s_on_turn(KBD_ROTATION);
    }
    prompt_close();
}

/* The keyboard attaches along one long edge; offer once each time it is attached to turn the
 * screen to face it. No and Esc decline. */
static void prompt_open(void)
{
    lv_obj_t *card = gfx_dialog("Keyboard connected", 640);
    s_prompt = lv_obj_get_parent(card);         /* the shade */
    lv_obj_t *t = gfx_label(card, "Turn the screen around so it faces the keyboard?", GFX_F_MD, GFX_C_MUTED);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(t, lv_pct(100));
    lv_obj_t *bar = gfx_dialog_buttons(card);
    gfx_kbd_mark_escape(gfx_button(bar, "No", GFX_BTN_NORMAL, on_prompt_no, NULL));
    gfx_button(bar, "Turn around", GFX_BTN_PRIMARY, on_prompt_yes, NULL);
}

/* ------------------------------------------------------------ tick */

static void show_onscreen_keyboards(lv_obj_t *o, bool show)
{
    if (is_keyboard(o)) {
        if (!show && !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
            add_marker(o, hidden_marker);
        } else if (show && has_marker(o, hidden_marker)) {
            lv_obj_remove_event_cb(o, hidden_marker);
            lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) {
        show_onscreen_keyboards(lv_obj_get_child(o, i), show);
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    bool present = kbd_present();
    if (present != s_connected) {
        s_connected = present;
        if (board_kbd_present()) {
            s_ring_off = false;     /* the A164 shows the ring as it attaches, a remote keyboard with its first key */
        }
        if (!present) {
            s_ring_off = true;
            s_resume_focus = s_focus_lost ? NULL : lv_group_get_focused(s_group);
            s_resuming = true;
            regroup_begin();            /* no focus outlines without a keyboard */
            regroup_end();
            regroup_settle(NULL, NULL); /* the user was in the field: shown again below, unless the app unbound it */
            s_ncands = 0;
            s_scope = NULL;
            s_rep.keycode = 0;
            prompt_close();
            s_offered = false;
            show_onscreen_keyboards(lv_layer_top(), true);
            show_onscreen_keyboards(lv_screen_active(), true);
        }
    }
    if (!present) {
        ret_watch();
        ret_tick();
        return;
    }
    show_onscreen_keyboards(lv_layer_top(), false);
    show_onscreen_keyboards(lv_screen_active(), false);
    if (!s_offered && s_on_turn && board_kbd_present()) {      /* a remote keyboard is not beside the screen */
        if (gfx_rotation() == KBD_ROTATION) {
            s_offered = true;                       /* already facing it: nothing to ask */
        } else if (lv_obj_get_child_count(lv_layer_top()) == 0) {
            s_offered = true;                       /* not over another dialog; asked once each time it is attached */
            prompt_open();
        }
    }
    sync_group();
    ret_tick();
}

/* ------------------------------------------------------------ console */

static const char *key_name(const board_kbd_event_t *e, char *buf, size_t n)
{
    static const struct { uint8_t code; const char *name; } names[] = {
        {K_ENTER, "enter"}, {K_ESC, "esc"}, {K_BKSP, "backspace"}, {K_TAB, "tab"}, {K_SPACE, "space"},
        {K_DEL, "del"}, {K_LEFT, "left"}, {K_RIGHT, "right"}, {K_UP, "up"}, {K_DOWN, "down"},
        {K_HOME, "home"}, {K_END, "end"}, {K_PGUP, "pgup"}, {K_PGDN, "pgdn"},
    };
    if (e->keycode == 0) {
        return "release";
    }
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (names[i].code == e->keycode) {
            return names[i].name;
        }
    }
    char c = ascii(e->keycode, e->modifier & MOD_SHIFT);
    snprintf(buf, n, c ? "'%c'" : "?", c);
    return buf;
}

/* The text of the first label with words in it, after any icon in front of them. */
static const char *first_words(lv_obj_t *o, int depth)
{
    if (is_secret(o)) {
        return NULL;
    }
    const char *dd = dropdown_name(o);
    if (dd) {
        return dd;
    }
    if (lv_obj_check_type(o, &lv_label_class)) {
        for (const char *t = lv_label_get_text(o); t && *t; t++) {
            if ((*t >= 'A' && *t <= 'Z') || (*t >= 'a' && *t <= 'z') || (*t >= '0' && *t <= '9')) {
                return t;
            }
        }
    }
    for (uint32_t i = 0; depth < 3 && i < lv_obj_get_child_count(o); i++) {
        const char *t = first_words(lv_obj_get_child(o, i), depth + 1);
        if (t) {
            return t;
        }
    }
    return NULL;
}

/* What `kbd` calls a control: the name it is known by (a list row's title, not its tile's initials), else the
 * first words inside it (issue 129). */
static const char *name_of(lv_obj_t *o)
{
    const char *t = known_as(o, 0);
    return t ? t : first_words(o, 0);
}

/* kbd                state and the last keys received
 * kbd scan           addresses answering on the keyboard's I2C bus
 * kbd regs           its registers (mode, queue length; 0x30 reads FF FF when empty)
 * kbd key <code> [m] inject a key press (HID usage id, modifier bits)
 * kbd type "<text>"  inject the keys that type <text>
 * key and type count as a remote keyboard (gfx_kbd_remote_key): for a minute after each, the
 * keyboard counts as attached, so focus outlines show and on-screen keyboards stay hidden,
 * as with the mirror. Without that a unit with no A164 has no focus group to move through. */
static void cmd_kbd(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "scan")) {
        uint8_t found[16];
        int n = board_kbd_scan(found, 16);
        if (n < 0) {
            console_err("keyboard bus not started");
            return;
        }
        char buf[16 * 3 + 1] = "";
        for (int i = 0; i < n; i++) {
            snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), " %02x", found[i]);
        }
        console_ok("kbd bus (SDA 0, SCL 1):%s", n ? buf : " nothing answers");
        return;
    }
    if (argc > 1 && !strcmp(argv[1], "regs")) {
        uint8_t sys[4], mode[2], hid[2];
        if (board_kbd_regs(sys, mode, hid) < 0) {
            console_err("keyboard not present");
            return;
        }
        /* The keyboard's HID registers hold the key that is down: not a secret one. */
        gfx_lock();
        bool in_secret = s_group && keys_secret(lv_group_get_focused(s_group));
        gfx_unlock();
        if (in_secret) {
            hid[0] = hid[1] = 0;
        }
        console_ok("kbd int_cfg %02x int_status %02x events %u brightness %u mode %u rgb_mode %u hid %02x %02x", sys[0],
                   sys[1], sys[2], sys[3], mode[0], mode[1], hid[0], hid[1]);
        return;
    }
    if (argc > 2 && !strcmp(argv[1], "key")) {
        /* kbd key <hid code> [modifier]: as if pressed and released (test automation) */
        board_kbd_event_t ev = {.modifier = argc > 3 ? (uint8_t)strtol(argv[3], NULL, 0) : 0,
                                .keycode = (uint8_t)strtol(argv[2], NULL, 0)};
        gfx_kbd_remote_key(ev.keycode, ev.modifier);
        console_ok("kbd key 0x%02x", ev.keycode);
        return;
    }
    if (argc > 2 && !strcmp(argv[1], "type")) {
        /* kbd type "<text>": letters, digits, space and - = [ ] ; ' ` , . / */
        int n = 0;
        for (const char *p = argv[2]; *p; p++) {
            for (uint8_t code = 0x04; code <= 0x38; code++) {
                bool shift = ascii(code, true) == *p && ascii(code, false) != *p;
                if (ascii(code, false) == *p || shift) {
                    board_kbd_event_t ev = {.modifier = shift ? 0x02 : 0, .keycode = code};
                    gfx_kbd_remote_key(ev.keycode, ev.modifier);
                    n++;
                    break;
                }
            }
        }
        console_ok("kbd typed %d", n);
        return;
    }
    gfx_lock();
    lv_obj_t *f = s_group ? lv_group_get_focused(s_group) : NULL;
    int members = s_group ? (int)lv_group_get_obj_count(s_group) : 0;
    char what[96] = "none focused", hidden[32];
    /* Is a ring on the screen: the focused control's own style says, not s_ring_hidden. A full-screen header
     * draws its ring also after a tap (fullscreen.c), when kbd.c's is hidden (issue 136). */
    bool ring = f && lv_obj_get_style_outline_width(f, LV_PART_MAIN) > 0 &&
                lv_obj_get_style_outline_opa(f, LV_PART_MAIN) > LV_OPA_TRANSP;
    bool secret = is_secret(f);
    int64_t secret_us = keys_secret(f) ? INT64_MAX : s_secret_us;
    if (f) {
        lv_area_t a;
        lv_obj_get_coords(f, &a);
        /* the first words inside tell which control it is; never a password's */
#if LV_USE_TEXTAREA
        const char *text = is_textarea(f) ? lv_textarea_get_text(f) : name_of(f);
        if (secret) {
            snprintf(hidden, sizeof(hidden), "(password, %u chars)", (unsigned)strlen(text ? text : ""));
            text = hidden;
        }
#else
        const char *text = name_of(f);
        (void)hidden;
#endif
        text = text ? text : "";
        snprintf(what, sizeof(what), "focused %s at %d,%d %dx%d \"%.40s\"",
                 is_textarea(f) ? "text field" : "control", (int)a.x1, (int)a.y1,
                 (int)lv_area_get_width(&a), (int)lv_area_get_height(&a), text);
    }
    gfx_unlock();
    board_kbd_event_t ev[8];
    uint32_t age[8];
    int n = board_kbd_history(ev, age, 8);
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < n; i++) {
        char nb[8];
        if (now - (int64_t)age[i] * 1000 <= secret_us) {
            console_line("key (hidden: for a password field or a control that takes every key) %u ms ago", (unsigned)age[i]);
            continue;
        }
        console_line("key %-9s code 0x%02x mod 0x%02x %u ms ago", key_name(&ev[i], nb, sizeof(nb)), ev[i].keycode,
                     ev[i].modifier, (unsigned)age[i]);
    }
    console_line("focus %d controls, %s, outline %s", members, what, ring ? "shown" : "hidden");
    console_ok("kbd %s firmware 0x%02x found_in_mode %u connects %u events %u",
               board_kbd_present() ? "present" : "absent", board_kbd_version(), board_kbd_mode_found(),
               (unsigned)board_kbd_connects(), (unsigned)board_kbd_events());
}

/* ------------------------------------------------------------ API */

bool gfx_kbd_present(void)
{
    return kbd_present();
}

void gfx_kbd_remote_key(uint8_t usage, uint8_t modifier)
{
    s_remote_until = esp_timer_get_time() + REMOTE_HOLD_US;
    board_kbd_event_t ev = {.modifier = modifier, .keycode = usage};
    board_kbd_inject(&ev);
}

static bool on_page(lv_obj_t *o)
{
    lv_obj_t *page = lv_screen_active();
    for (; o; o = lv_obj_get_parent(o)) {
        if (o == page) {
            return true;
        }
    }
    return false;
}

/* The focus moves from the page into a dialog over it: note the way back, as sync_group() would. */
static void way_back(lv_obj_t *obj)
{
    lv_obj_t *cur = lv_group_get_focused(s_group);
    if (s_scope == lv_screen_active() && !s_page_focus && cur && cur != obj && !s_focus_lost && on_page(cur) &&
        !on_page(obj)) {
        s_page_focus = cur;
        s_page_index = index_of(cur);
        s_page_lost = false;
        add_marker(cur, focus_watch);
        if (!s_ret_armed) {         /* else the touch that led here may have switched the page already */
            ret_arm();
        }
    }
}

/* gfx_kbd_focus(), and a tap on a text field (on_touch). Idempotent: focusing the focused control
 * again sends no second FOCUSED. */
static void app_focus(lv_obj_t *obj, bool scroll)
{
    if (!s_group || !obj) {
        return;
    }
    s_app_focus = obj;
    if (scroll) {
        s_init_focus = obj;     /* gfx_kbd_focus(), not a tap on a field */
        add_marker(obj, focus_watch);
    }
    if (lv_obj_get_group(obj) == s_group && lv_group_get_focused(s_group) == obj) {
        return;     /* refocusing would send FOCUSED again, and a handler that calls this would recurse */
    }
    way_back(obj);
    if (scroll) {
        focus(obj);
    } else {
        if (lv_obj_get_group(obj) != s_group) {
            lv_group_add_obj(s_group, obj);
        }
        lv_group_focus_obj(obj);
    }
}

void gfx_kbd_focus(lv_obj_t *obj)
{
    app_focus(obj, true);
}

bool gfx_kbd_inject(uint32_t lv_key)
{
    return s_injected && xQueueSend(s_injected, &lv_key, pdMS_TO_TICKS(50)) == pdTRUE;
}

void gfx_kbd_offer_rotation(void (*on_turn)(int quarter_turns))
{
    s_on_turn = on_turn;
}

lv_group_t *gfx_kbd_group(void)
{
    return s_group;
}

/* ------------------------------------------------------------ init */

/* From gfx_init(), before the UI task starts. */
void gfx_kbd_init(lv_display_t *disp)
{
    if (s_group) {
        return;
    }
    /* Drawn 2 px outside the control's edge, on the dark background, where the ring shows on every
     * button (inside it, it was 1.73:1 on amber). The cost: a container exactly as tall as its
     * children (a row or button bar) clips the part of the ring that falls outside it. */
    lv_style_init(&s_focus_style);
    lv_style_set_outline_width(&s_focus_style, 3);
    lv_style_set_outline_pad(&s_focus_style, 2);
    lv_style_set_outline_color(&s_focus_style, lv_color_hex(GFX_C_TEXT));
    lv_style_set_outline_opa(&s_focus_style, LV_OPA_COVER);

    s_injected = xQueueCreate(48, sizeof(uint32_t));
    s_group = lv_group_create();
    lv_group_set_focus_cb(s_group, on_focus);
    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(s_indev, read_cb);
    lv_indev_set_display(s_indev, disp);
    lv_indev_set_group(s_indev, s_group);
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) {
        if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER) {
            lv_indev_add_event_cb(i, on_touch, LV_EVENT_PRESSED, NULL);
            lv_indev_add_event_cb(i, on_release, LV_EVENT_RELEASED, NULL);
        }
    }
    lv_timer_create(tick, 100, NULL);
    console_register("kbd", "kbd [scan | regs | key <code> [mod] | type <text>]: Tab5 Keyboard", cmd_kbd);
    board_kbd_start();
}

void gfx_kbd_flush(void)
{
    board_kbd_event_t ev;
    for (int i = 0; i < 64 && board_kbd_get(&ev); i++) {
    }
    s_rep.keycode = 0;
}
