/* Where a press on the screen comes from: the panel, or gfx_inject_*() (console, control page). Pure logic, see tests/host/test_touch_origin.c. */
#pragma once
#include <stdbool.h>

typedef struct {
    bool down;      /* the last read was a press */
    bool real;      /* of the press that lasts, or that ended last: every read of it came from the panel */
} touch_origin_t;

/* For every read that LVGL gets. One injected read makes the whole press an injected one, up to and with its release: a finger that rests
 * on the glass can't lend its press to an injected one, and an injected press that is broken off stays one until it is released. */
static inline void touch_origin_read(touch_origin_t *o, bool pressed, bool injected)
{
    if (pressed && !o->down) {
        o->real = !injected;
    } else if (injected) {
        o->real = false;
    }
    o->down = pressed;
}
