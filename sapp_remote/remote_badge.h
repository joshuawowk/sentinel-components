/* The "Remote" sign of sapp_remote (remote.c): shown while `active` says so. Host-tested
 * (tests/host/test_remote_badge.c). With gfx_lock held, once LVGL runs. */
#pragma once
#include <stdbool.h>

/* `active` is asked four times a second on the LVGL task. */
void rb_make(bool (*active)(void));
