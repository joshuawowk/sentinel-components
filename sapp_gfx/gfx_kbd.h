/* Inside sapp_gfx: the Tab5 Keyboard's LVGL side (kbd.c). The API is in gfx.h. */
#pragma once
#include "lvgl.h"

void gfx_kbd_init(lv_display_t *disp);

/* Drop key events queued while LVGL was paused and forget the held key (gfx_pause(false)):
 * presses made while a view owned the panel must not reach the UI afterwards. */
void gfx_kbd_flush(void);
