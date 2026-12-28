/* The "Remote" indicator of sapp_remote (remote.c): shown while `active` says so. Host-tested
 * (tests/host/test_remote_badge.c). With gfx_lock held, once LVGL runs. */
#pragma once
#include <stdbool.h>

/* `active` is asked twice a second on the LVGL task; `tapped` runs there on a tap. */
void rb_make(bool (*active)(void), void (*tapped)(void));
