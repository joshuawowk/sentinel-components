/* Between gfx.c (LVGL's display) and gfx_video.c (the video window). Everything here runs with
 * gfx_lock held. */
#pragma once
#include <stdbool.h>
#include "lvgl.h"

/* gfx.c: wait for the accelerator's copy in flight, the back buffer to leave the panel, and copy
 * into it what LVGL drew into the other buffers since its last turn. Then it may be written. */
void gfx_priv_back_ready(void);
/* gfx.c: some task is blocked in gfx_lock() (callable without the lock). */
bool gfx_priv_lock_wanted(void);

/* gfx_video.c, called by gfx.c: */
/* The window shows pictures: LVGL must not draw inside *win (logical coordinates). */
bool vid_clip(lv_area_t *win);
/* At the start of a refresh's rendering: steps the window aside when something covers it. */
void vid_render_start(void);
/* LVGL has drawn its last area of a refresh into the back buffer. True: the swap is left to the
 * next picture (which goes into the same buffer); false: swap now. */
bool vid_lvgl_done(void);
/* Each turn of the UI task, before LVGL's timers: repaints the window's place once it stopped
 * showing pictures; swaps a buffer LVGL left waiting when no picture came. */
void vid_ui_tick(void);
/* gfx_pause(): whoever owns the panel now draws the window's place too. */
void vid_pause(bool pause);

/* gfx_video.c, called by fullscreen.c: a full-screen header covers the top `rows` of the screen (0: none).
 * A video window under it shows pictures below those rows, in the same place and size, their top left
 * out, instead of stepping aside. */
void vid_header(int32_t rows);

/* gfx_video.c: the "video" console command (gfx_register_cmds). */
void gfx_video_register_cmd(void);
