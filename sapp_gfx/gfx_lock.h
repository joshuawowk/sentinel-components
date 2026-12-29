/* gfx_lock.c: the lock's functions of gfx.h, without LVGL (host-tested), and what gfx.c and gfx_video.c use of it. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void gfx_early_init(void);
void gfx_lock(void);
void gfx_unlock(void);
bool gfx_lock_timeout(uint32_t ms);

/* Some task waits in gfx_lock() (callable without the lock). */
bool gfx_priv_lock_wanted(void);
/* gfx_exit_hold(): take it before every other waiting task of a lower priority. False: not free within `ms`. */
bool gfx_priv_lock_last(uint32_t ms);
