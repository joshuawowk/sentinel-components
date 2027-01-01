/* Inside sapp_gfx: the Tab5 Keyboard's LVGL side (kbd.c). The API is in gfx.h. */
#pragma once
#include "lvgl.h"

void gfx_kbd_init(lv_display_t *disp);

/* Drop key events queued while LVGL was paused and forget the held key (gfx_pause(false)):
 * presses made while a view owned the panel must not reach the UI afterwards. */
void gfx_kbd_flush(void);

/* gfx_return_button()'s Esc mark: a weaker gfx_kbd_mark_escape(). Esc presses it only when no other control
 * in the dialog or page in front is marked with gfx_kbd_mark_escape() (gfx.h, "Esc"). */
void gfx_kbd_mark_return(lv_obj_t *obj);

/* gfx_kbd_set_raw() for a control of sapp_gfx itself (a full-screen header's button), where nothing secret is typed: the console's `kbd` prints
 * its keys, and hides only what went to the view before. */
void gfx_kbd_set_raw_own(lv_obj_t *obj, gfx_kbd_raw_fn_t fn, void *arg);
