/* LVGL on the Tab5 panel: display, touch input, the UI task and its lock. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

#define GFX_W 1280      /* logical (landscape) resolution */
#define GFX_H 720

/* Creates the LVGL lock. Call before the console starts: its commands take the lock. */
void gfx_early_init(void);
esp_err_t gfx_init(void);
/* The display and the UI task are up. False before gfx_init() and when no panel was found. */
bool gfx_ready(void);

/* LVGL is not thread safe: hold the lock around any lv_* call outside the UI task. */
void gfx_lock(void);
void gfx_unlock(void);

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
 * For code that reads touch itself while LVGL is paused (gfx_pause), so that injected
 * gestures (tap, drag) reach it the way a finger would: true while a gesture is playing,
 * with its point in native panel coordinates; *down is false once, at its end (the release).
 */
bool gfx_inject_poll(uint16_t *nx, uint16_t *ny, bool *down);

/* Milliseconds since the last real or injected touch. */
uint32_t gfx_idle_ms(void);

/*
 * Stop LVGL from rendering so that something else can draw straight into the frame
 * buffers (board_framebuffer_back/put/swap), e.g. full-screen video. Unpausing repaints
 * the whole UI. Touch is still read by LVGL's input device only while not paused.
 */
void gfx_pause(bool pause);
bool gfx_paused(void);
lv_display_t *gfx_display(void);

/* Register shot, tap, drag, touch, rot, settle and bl on the console. */
void gfx_register_cmds(void);
