/*
 * Arrow-key navigation geometry for the Tab5 Keyboard, kept free of LVGL so the host tests
 * can check it. kbd.c turns LVGL coordinates into these rectangles.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int32_t x1, y1, x2, y2;         /* inclusive, as LVGL's lv_area_t */
} kbd_rect_t;

typedef enum { KBD_LEFT, KBD_RIGHT, KBD_UP, KBD_DOWN } kbd_dir_t;

/* Cost of moving the focus from a to b with an arrow: lower is better, -1 when b is not in
 * that direction.
 *  - b is in line when its span overlaps a's across the direction of travel, however wide it
 *    is, so Down from a small button reaches the full-width control under it before a small
 *    one further down. In line, b's centre must be past a's (a button at the end of a row is
 *    right of the row).
 *  - Out of line, b must lie wholly past a: a narrower button under a wide one is below it,
 *    not left of it, and a sidebar button level with a tile is not above the tile.
 *  - A control inside the other (a tile's corner button) is reached with Left and Right only.
 *  - Distance runs from a's edge to b's near edge, so a tile below beats the small button in
 *    its top corner; the offset of the centres breaks ties. */
int64_t kbd_nav_cost(const kbd_rect_t *a, const kbd_rect_t *b, kbd_dir_t dir);

/* True when no usable button of a button matrix lies past button sel in that direction:
 * above or below for Up and Down, earlier or later in the same row for Left and Right. The
 * arrow then leaves the matrix instead of staying in it. skip may be NULL, or mark buttons
 * that are hidden or disabled. */
bool kbd_nav_btnm_edge(const kbd_rect_t *areas, const bool *skip, uint32_t n, uint32_t sel, kbd_dir_t dir);
