/* Arrow-key navigation geometry. See kbd_nav.h. */
#include "kbd_nav.h"

/* Space between two spans on one axis, 0 when they overlap. */
static int64_t gap(int32_t a1, int32_t a2, int32_t b1, int32_t b2)
{
    if (b1 > a2) {
        return (int64_t)b1 - a2;
    }
    if (a1 > b2) {
        return (int64_t)a1 - b2;
    }
    return 0;
}

int64_t kbd_nav_cost(const kbd_rect_t *a, const kbd_rect_t *b, kbd_dir_t dir)
{
    /* Centres, doubled to stay in integers. */
    int64_t dx = (int64_t)b->x1 + b->x2 - a->x1 - a->x2;
    int64_t dy = (int64_t)b->y1 + b->y2 - a->y1 - a->y2;
    int64_t fwd, cross, off;
    bool edges;     /* both of b's edges are past a's in that direction */
    switch (dir) {
    case KBD_RIGHT:
        edges = b->x1 > a->x1 && b->x2 > a->x2;
        fwd = dx; cross = gap(a->y1, a->y2, b->y1, b->y2); off = dy;
        break;
    case KBD_LEFT:
        edges = b->x1 < a->x1 && b->x2 < a->x2;
        fwd = -dx; cross = gap(a->y1, a->y2, b->y1, b->y2); off = dy;
        break;
    case KBD_DOWN:
        edges = b->y1 > a->y1 && b->y2 > a->y2;
        fwd = dy; cross = gap(a->x1, a->x2, b->x1, b->x2); off = dx;
        break;
    default:
        edges = b->y1 < a->y1 && b->y2 < a->y2;
        fwd = -dy; cross = gap(a->x1, a->x2, b->x1, b->x2); off = dx;
        break;
    }
    /* In line, the centre decides (a button at the end of a row is right of the row);
     * out of line, both edges must be past (edges implies fwd > 0). */
    if (cross == 0 ? fwd <= 0 : !edges) {
        return -1;
    }
    fwd /= 2;
    /* The offset of the centres only breaks ties: of two controls in line at the same
     * distance, the one centred on a wins. */
    return fwd * fwd + 4 * cross * cross + (off < 0 ? -off : off) / 2;
}

bool kbd_nav_btnm_edge(const kbd_rect_t *areas, const bool *skip, uint32_t n, uint32_t sel, kbd_dir_t dir)
{
    if (sel >= n) {
        return true;
    }
    const kbd_rect_t *s = &areas[sel];
    for (uint32_t i = 0; i < n; i++) {
        if (i == sel || (skip && skip[i])) {
            continue;
        }
        const kbd_rect_t *b = &areas[i];
        switch (dir) {
        case KBD_UP:
            if (b->y1 < s->y1) {
                return false;
            }
            break;
        case KBD_DOWN:
            if (b->y1 > s->y1) {
                return false;
            }
            break;
        case KBD_LEFT:
            if (b->y1 == s->y1 && b->x1 < s->x1) {
                return false;
            }
            break;
        default:
            if (b->y1 == s->y1 && b->x1 > s->x1) {
                return false;
            }
            break;
        }
    }
    return true;
}
