/* LVGL on the Tab5 panel: display, touch input, the UI task and its lock. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GFX_W 1280      /* logical (landscape) resolution */
#define GFX_H 720

/* Creates the LVGL lock. Call before the console starts: its commands take the lock. */
void gfx_early_init(void);
/*
 * Creates the LVGL display and starts the UI task. Call it after board_init(),
 * board_display_init() (which must have succeeded) and board_touch_init(), in that order: the
 * UI task's first refresh waits on the panel's frame signal. When the display is not up
 * (board_display_ready() false: board_display_init() not called, or it failed) gfx_init() logs
 * an error and returns ESP_ERR_INVALID_STATE without creating anything, so gfx_ready() stays
 * false. Before v0.22.0 it started the UI task, which stopped the app on a failed assert in
 * xQueueSemaphoreTake.
 */
esp_err_t gfx_init(void);
/* The display and the UI task are up. False before gfx_init() and when no panel was found. */
bool gfx_ready(void);

/* LVGL is not thread safe: hold the lock around any lv_* call outside the UI task. Tasks get it in the order they asked,
 * whatever their priority (since v0.37.0; only after 250 ms does priority decide). So a task that draws every frame
 * no longer keeps the console waiting; it still holds up the UI for as long as it holds the lock.
 * The UI task is on core 0. ESP-IDF ties a task to the core on which it first uses floating point, for good: a busy
 * task that does (a camera's, a decoder's) is better pinned to core 1 when it is created. While core 0 is full, a task tied to
 * it that waits for the lock slows the UI down, as the UI waits for it. */
void gfx_lock(void);
void gfx_unlock(void);
/* gfx_lock() that gives up after `ms` milliseconds: true when the lock is held (then call
 * gfx_unlock()). For tasks that must not wait forever, such as a server handler that a stop
 * from the UI task waits for. Since v0.21.0. */
bool gfx_lock_timeout(uint32_t ms);
/* Take the lock for good (waiting up to 0.5 s), so that the UI draws nothing more. sapp_core calls it
 * just before the restart; apps have no use for it. Since v0.32.0. */
void gfx_exit_hold(void);

/* Rotation in quarter turns (1 or 3 are the two landscape orientations). */
void gfx_set_rotation(int quarter_turns);
int gfx_rotation(void);

/* Inject a pointer press at logical coordinates for `ms` milliseconds (test automation). */
void gfx_inject_tap(int x, int y, int ms);
/* Inject a drag from (x0,y0) to (x1,y1) over `ms` milliseconds. */
void gfx_inject_drag(int x0, int y0, int x1, int y1, int ms);

/* Same, but returns at once while the gesture plays (to observe the screen mid-gesture). */
void gfx_inject_start(int x0, int y0, int x1, int y1, int ms);

/*
 * A gesture of up to two fingers: each rests at (x0,y0) for hold_ms, then moves in a straight
 * line to (x1,y1) over move_ms; all of them lift together afterwards. With `wait`, returns
 * when the gesture is over and its release has been read (not before 2 s past its end).
 * Logical coordinates.
 */
typedef struct {
    int x0, y0, x1, y1;
    int up_ms;              /* this finger lifts then, before the others (0: with them) */
} gfx_finger_t;
void gfx_inject_play(const gfx_finger_t *f, int n, int hold_ms, int move_ms, bool wait);

/*
 * For code that reads touch itself while LVGL is paused (gfx_pause), so that injected
 * gestures (tap, drag, touch2, hold) reach it the way fingers would: -1 when nothing is
 * playing (read the panel), else how many fingers are down, in native panel coordinates; 0
 * once, at the end (the release). LVGL's own pointer sees the first finger only.
 */
typedef struct {
    uint16_t x, y;
} gfx_pt_t;
int gfx_inject_points(gfx_pt_t *pts, int max);
/* Drop a gesture still playing (a view that closes must not leave it for the next screen). */
void gfx_inject_cancel(void);

/*
 * Did a finger on the panel cause this event? For a button that nobody may press from afar (Vault's "Approve"): ask in its callback for
 * LV_EVENT_CLICKED, or another event of a press. False for everything injected (console commands tap, drag, touch2, hold; the control
 * page), for a press that was injected only in part, for keys of any keyboard, and for events sent by code. UI task, inside the callback.
 */
bool gfx_event_by_finger(lv_event_t *e);

/*
 * Something on the screen that nobody may see from afar (Vault's camera picture of a code that holds a secret): the console's `shot` and
 * sapp_mirror's page show a grey rectangle where `obj` is, also just after it was deleted. The Tab5's own screen is unchanged. For as
 * long as `obj` lives; at most four at a time, with more the whole picture is black. UI task or with gfx_lock held. Since v0.43.0.
 */
void gfx_private_area(lv_obj_t *obj);
/* For code that copies the screen: greys those places in a copy of w x h RGB565 pixels. `native`: a copy of
 * board_framebuffer(), else of what LVGL draws (logical coordinates). In the same gfx_lock as the copying. */
void gfx_private_blank(uint16_t *px, int w, int h, bool native);

/* Milliseconds since the last real or injected touch. */
uint32_t gfx_idle_ms(void);

/*
 * Stop LVGL from rendering so that something else can draw straight into the frame
 * buffers (board_framebuffer_back/put/swap), e.g. full-screen video. Unpausing repaints
 * the whole UI. Touch is still read by LVGL's input device only while not paused.
 */
void gfx_pause(bool pause);

/*
 * A live picture is on screen: an image LVGL redraws every frame (a camera view, say). While on,
 * LVGL draws into internal-RAM bands, as it does while something scrolls, which renders and
 * copies to the panel much faster than the PSRAM bands. Costs 80 KiB of internal RAM while on
 * (CONFIG_SAPP_GFX_BAND_LINES); if that is not free the PSRAM bands stay. Any task may call it.
 */
void gfx_live_view(bool on);
bool gfx_paused(void);
lv_display_t *gfx_display(void);

/*
 * Video window: pictures go straight into the frame buffers, scaled to fit, turned to the panel's
 * portrait scan and colour-converted by the pixel-processing accelerator (PPA) in one pass,
 * instead of LVGL redrawing an image (about 150 ms for a full screen; this is a few ms of the
 * accelerator's time and none of a CPU's).
 *
 * The window is a rectangle of the screen (logical coordinates), or all of it. LVGL keeps
 * running around it: touch, the Tab5 Keyboard (Esc still presses the control marked with
 * gfx_kbd_mark_escape(), so Esc can close a full-screen view) and everything outside the window.
 * Nothing LVGL draws inside the window on the screen itself is shown while it shows pictures
 * (the app's own image of the picture, say), and LVGL does not render there.
 *
 * The window steps aside by itself - pictures stop, LVGL draws its place again - while anything
 * visible on lv_layer_top() overlaps it (a dialog, a menu, an on-screen keyboard), while another
 * screen is loaded or a screen change animates, and while gfx_pause(true) holds. gfx_video_show()
 * then returns ESP_ERR_INVALID_STATE: draw the picture the LVGL way meanwhile (an lv_image), so
 * whatever shows through around the dialog is current. The next picture after that brings the
 * window back. LVGL changes outside the window go out with the next picture (or after 80 ms
 * when none comes).
 *
 * A full-screen header (gfx_fullscreen_bar(), gfx_theme.h) is the exception: while it shows, the
 * window shows pictures below its rows, in the same place and size with their top rows left out,
 * and gfx_video_show() goes on returning ESP_OK.
 *
 * Any task may call these; gfx_video_show() takes gfx_lock while it writes the frame buffer.
 */
typedef enum {
    GFX_VIDEO_RGB565 = 0,   /* as LVGL's and the JPEG decoder's RGB565 */
    GFX_VIDEO_RGB888,       /* 3 bytes a pixel, B G R in memory (LVGL's RGB888) */
    GFX_VIDEO_YUV420,       /* the P4's own 4:2:0 layout (JPEG decoder, PPA, H.264 encoder): 1.5
                             * bytes a pixel, even rows U Y Y, odd rows V Y Y for each two pixels */
} gfx_video_fmt_t;

enum {
    GFX_VIDEO_FILL = 1 << 0,        /* cover the window, cropping the picture's edges evenly,
                                     * instead of fitting all of it with black bars */
    GFX_VIDEO_FULL_RANGE = 1 << 1,  /* YUV: full range (JPEG); default limited (video, 16-235) */
    GFX_VIDEO_BT709 = 1 << 2,       /* YUV: BT.709 colours (HD video); default BT.601 */
};

typedef struct {
    const void *data;       /* the picture; any memory the PPA can read (PSRAM or internal) */
    gfx_video_fmt_t fmt;
    int stride;             /* pixels from one row to the next (even for YUV); 0 = x + w */
    int x, y, w, h;         /* the part of it to show (even values for YUV): usually 0, 0 and its size */
    unsigned flags;         /* GFX_VIDEO_* */
} gfx_video_pic_t;

/* Opens the video window at (x, y), w x h, or moves an open one there. Nothing changes on
 * screen until the first picture. ESP_ERR_INVALID_STATE before gfx_init(). */
esp_err_t gfx_video_open(int x, int y, int w, int h);
/* Closes it; LVGL draws its place again. */
void gfx_video_close(void);
/*
 * Shows a picture in the window: the largest scale (in steps of 1/16) that fits it, centred, the
 * rest black (or with GFX_VIDEO_FILL the smallest that covers the window). It is on screen from
 * the panel's next frame on, and the buffer is free again, when this returns.
 *   ESP_OK                 shown
 *   ESP_ERR_INVALID_STATE  no window, or it is stepped aside (see above): draw it the LVGL way
 *   ESP_ERR_INVALID_ARG    a picture it cannot show (over 16 times the window's size, odd YUV)
 *   ESP_ERR_TIMEOUT        the accelerator stopped answering: the window stays off from now on
 */
esp_err_t gfx_video_show(const gfx_video_pic_t *pic);
/* The window is open and its last picture is on screen (it has not stepped aside since). */
bool gfx_video_showing(void);
/* For a small indicator on lv_layer_sys(), over which the window's pictures would go: the window leaves the
 * screen's top `rows` to LVGL, as it does for a full-screen header (0: none). True while the window shows pictures
 * and has given up rows for this (no header covers them): what LVGL has there is then an old picture, so draw a
 * background. With gfx_lock held or on the LVGL task. */
bool gfx_video_top_rows(int32_t rows);

/* Register shot, tap, drag, touch2, hold, holddrag, touch, rot, settle, bl and video on the console. */
void gfx_register_cmds(void);

/*
 * The Tab5 Keyboard (A164). gfx_init() starts it for every app; nothing else is needed for it
 * to work. Every Sentinel app must take full keyboard input, so do not read board_kbd_get()
 * while LVGL runs: it would take the keys from this. (While gfx_pause(true) holds, this reads
 * nothing, so a view that owns the panel can read the keyboard itself.)
 *
 * With the keyboard attached, the controls of the front-most dialog (the last visible child of
 * lv_layer_top()) or else of the screen form a focus group, outlined when a key is pressed:
 *   - arrows move to the nearest control in that direction, Tab / Shift+Tab step through them,
 *     Enter or Space presses the focused one, Page Up / Down scroll, a letter or digit jumps
 *     to the next control whose label starts with it;
 *   - Esc presses the control marked with gfx_kbd_mark_escape() (a dialog's Cancel, a page's
 *     Back, the first screen's gfx_return_button()), as set out under "Esc" below;
 *   - a text field takes the keys (held keys repeat); on a one-line field Enter does what its
 *     on-screen keyboard's OK key does: LV_EVENT_READY to the lv_keyboard bound to it, wherever
 *     on the screen that is and hidden or not, then to the field. With no keyboard Enter goes
 *     to the field. A dialog opens with its first text field focused, and so does a page the
 *     first time;
 *   - on-screen keyboards (lv_keyboard) are hidden while the keyboard is attached, and shown again when it goes
 *     away, except one the app hid itself in between (LV_OBJ_FLAG_HIDDEN, since v0.34.0).
 *
 * A key never presses or changes a control that no ring marks (since v0.33.0, issue 151). A touch hides the ring,
 * and with no A164 there is none until a remote keyboard's first key, also a minute after its last one. The next
 * Enter or Space, or an arrow on a slider or a roller, then only shows the ring (and scrolls the control into view);
 * pressed again it acts. That holds for a dialog's default button too, when a tap opened the dialog.
 * At once, as before: Esc, the keys that move the focus, every key of a control that reads keys (a text field, a
 * PIN pad, gfx_kbd_set_raw()), an open dropdown's list, and a control as large as the screen.
 *
 * On a page that had the focus, when the focused control (or the one a dialog was opened from):
 *   - is hidden, or another screen is loaded (a page or tab switch): the focus goes to what the app
 *     last gave gfx_kbd_focus(), if it is there; else to a control that reads keys itself (not a
 *     text field); else to the page's own control for Esc (its Back); else to the top-left control in
 *     view that is neither a text field nor gfx_return_button(), where another Enter would leave the
 *     app; else to a text field; Return to Sentinel only when it is alone, until something else shows.
 *     An app's own exit button marked with gfx_kbd_mark_escape() counts as a Back: use
 *     gfx_return_button() for the way out of the app;
 *   - hides itself (not a parent): LVGL moves the focus to the next control. From Return to Sentinel it
 *     moves on to the control now at the hidden one's place;
 *   - is disabled but still shown, and is a plain button: it keeps the focus. Enter does nothing
 *     on it, Tab and the arrows move away, and it works again once enabled;
 *   - is deleted (a list rebuilt), or is disabled and not a plain button: the control now at its
 *     place, else the nearest that is neither a text field nor a way out, else a text field, else Back.
 * While the focus is on Return to Sentinel, which no page switch hides (Esc in a text field puts it there),
 * it moves as for a hidden control when:
 *   - the field Esc was pressed in is hidden or deleted, by a tap or by code;
 *   - within 0.6 s of a touch, of a key or touch in a dialog, or of a dialog opening or closing, the page
 *     changed: a control, or a container with something in it, came or went, or another tab or choice is
 *     checked. A tap that changes nothing leaves the focus, and so does a list that a timer refills later.
 * A text field or another control that reads keys is passed over there if it was on the page before (a console
 * beside the tabs): the page's other controls come first. If there are none, the focus goes to it when the page
 * was switched, and stays on Return to Sentinel while the field Esc was pressed in is still shown.
 * A page built later than 0.6 s after the tap, with that field still shown and no tab checked at the tap, is not
 * noticed: call gfx_kbd_focus() on one of its controls when it is ready.
 * It stays there when the app put it there (gfx_kbd_focus()), and when the user moved it there with the keys
 * and has not touched the screen since. A page that redraws the same controls for another tab without
 * LV_STATE_CHECKED on that tab is not noticed: call gfx_kbd_focus() on the tab.
 * Gaps, where Return to Sentinel is left with the page's focus: a control that hides itself and opens a
 * dialog in the same handler; a loading page with nothing else on it when the keyboard goes before its
 * content shows. Call gfx_kbd_focus() on a control of the page first.
 * So only a hidden control sends the focus to a page's Back. An app that wants a field focused after a
 * switch calls gfx_kbd_focus() on it.
 * While a dropdown's list is open the group is not rebuilt; it is once the list closes.
 *
 * Esc. One press is one event for the app:
 *   - an on-screen keyboard shows (only on the first key after the A164 attaches, or a remote
 *     keyboard's first key, since they are hidden while it is attached): LV_EVENT_CANCEL to that
 *     keyboard alone, as its close key, and it is hidden if the app's handler left it showing.
 *     The dialog stays;
 *   - no on-screen keyboard shows (hidden, or none), in a dialog: the marked control gets
 *     LV_EVENT_CLICKED, which closes the dialog. A keyboard bound to the focused field gets no
 *     CANCEL, and the field gets none;
 *   - no on-screen keyboard shows, a text field on a page (no dialog in front): LV_EVENT_CANCEL to
 *     the keyboard bound to it, hidden as it is, or with none bound to the field. Then, if the
 *     field still has the focus, the focus moves to the marked control without pressing it; the
 *     next Esc presses it. A CANCEL handler that moves the focus itself (to a rail, say) keeps its
 *     choice. One Esc while typing in a page field never leaves the app;
 *   - any other control focused on a page, no on-screen keyboard showing: the marked control gets
 *     LV_EVENT_CLICKED (Return to Sentinel, Back);
 *   - several marked controls in the dialog or page in front: one marked with gfx_kbd_mark_escape() wins
 *     over gfx_return_button() (which marks itself more weakly), so a sub-page that keeps Return to
 *     Sentinel in its header and adds Back goes Back. Among controls marked with gfx_kbd_mark_escape(),
 *     the last one in the tree wins, as before. Since v0.30.0; before, the right-most mark won, and Esc on
 *     such a sub-page left the app;
 *   - nothing marked, with a text field in a dialog focused: LV_EVENT_CANCEL to the keyboard bound
 *     to it, hidden as it is; with no keyboard bound, to the field.
 * Since v0.28.0. Before, a field with a bound keyboard, shown or hidden, sent CANCEL to the
 * keyboard and then to the field, and nothing was pressed: an app could get two CANCELs for one
 * Esc. Handlers that tell the two apart (a time filter) keep working: they now get one.
 *
 * A tap on a text field of the dialog (or page) in front gives it the keyboard focus, so what is
 * typed goes there; an app need not call gfx_kbd_focus() from its CLICKED handler (it may: the call
 * is idempotent). The focus moves before the field's own PRESSED and CLICKED, so the field that had
 * it gets LV_EVENT_DEFOCUSED first. Nothing else changes: show the on-screen keyboard on CLICKED,
 * never on FOCUSED (a dialog focuses its first field as it opens, and an attached keyboard types
 * into it). Since v0.28.0.
 * An object with an LV_EVENT_KEY handler (a PIN pad, say) gets the keys as a text field does,
 * Esc included, and is focused first when nothing else takes keys; it may be the dialog
 * itself. Switches, checkboxes and dropdowns are pressed with Enter; button matrices, rollers
 * and an open dropdown take the arrows. A control is any of these, a slider, or a clickable
 * object with a CLICKED, SHORT_CLICKED or PRESSED handler (VALUE_CHANGED if it is checkable). The calls below refine this; all of them on the UI task or with gfx_lock
 * held, except gfx_kbd_inject().
 */
void gfx_kbd_mark_escape(lv_obj_t *obj);
/*
 * A text field that holds a secret and can show it ("Show password"): the console's `kbd` never prints
 * its text or the keys typed into it, shown or not. A field in password mode needs no mark.
 */
void gfx_kbd_mark_secret(lv_obj_t *obj);
/* Any key presses `obj` (LV_EVENT_PRESSED) and is used up, e.g. to stop a countdown. */
void gfx_kbd_mark_any_key(lv_obj_t *obj);
/*
 * Give `obj` the keyboard focus (a text field the app has just opened, say). Calling it on the
 * control that has the focus does nothing (no second LV_EVENT_FOCUSED). This also holds
 * across a dialog opening or closing: focus a dialog's control as it opens and Esc later comes
 * back to the page's focused control; focus a page control as the dialog closes and it keeps
 * the focus (by default the focus returns to where it was on the page).
 */
void gfx_kbd_focus(lv_obj_t *obj);
/*
 * Raw keys, for a terminal. While `obj` has the keyboard focus every key press goes to `fn`
 * first, as the keyboard reports it: `usage` a HID keyboard usage, `modifier` the HID modifier
 * bits (0x01/0x10 Ctrl, 0x02/0x20 Shift, 0x04/0x40 Alt, 0x08/0x80 GUI). Ctrl and Alt chords,
 * Tab, Esc, Enter, arrows and function keys all arrive; held keys repeat as in a text field;
 * nothing of it is navigation. `fn` returns true when it used the key, false to hand it back:
 * it is then navigation as for a plain control (Esc presses the control marked with
 * gfx_kbd_mark_escape(), Tab and arrows move the focus). Keep one key as the way out that way
 * (Alt+Esc, say) and show it on screen. `obj` must be clickable with an LV_EVENT_CLICKED
 * handler; it counts as a control that takes keys, so it gets the focus first and keeps it when
 * tapped. The console's `kbd` prints none of these keys. NULL `fn` removes it; deleting `obj` does too. At most eight at a time; past that a control gets none (logged once). `fn` runs on
 * the UI task.
 */
typedef bool (*gfx_kbd_raw_fn_t)(lv_obj_t *obj, uint8_t usage, uint8_t modifier, void *arg);
void gfx_kbd_set_raw(lv_obj_t *obj, gfx_kbd_raw_fn_t fn, void *arg);
/* The A164 is attached, or a remote keyboard was used in the last minute: gfx_kbd_remote_key,
 * the mirror's keys, or the console's `kbd key` and `kbd type`. */
bool gfx_kbd_present(void);
/*
 * A key from a keyboard elsewhere (a browser showing the screen, say): pressed and released as
 * if typed on the A164, which need not be attached. For a minute after each such key the
 * keyboard counts as attached (focus outlines, on-screen keyboards hidden), as for the A164.
 * Any task.
 */
void gfx_kbd_remote_key(uint8_t usage, uint8_t modifier);
/* Queue an LVGL key (LV_KEY_* or a character, UTF-8 bytes packed in memory order) for the
 * focused control as if typed, bypassing the navigation above (Enter acts with no ring, too). Any task; test
 * automation. */
bool gfx_kbd_inject(uint32_t lv_key);
/* Offer, once each time the keyboard is attached, to turn the screen to face it (rotation 1).
 * on_turn(quarter_turns) runs after turning, to save the setting. Off unless called. */
void gfx_kbd_offer_rotation(void (*on_turn)(int quarter_turns));
lv_group_t *gfx_kbd_group(void);

#ifdef __cplusplus
}
#endif
