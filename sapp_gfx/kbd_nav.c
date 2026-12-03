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

static bool inside(const kbd_rect_t *in, const kbd_rect_t *out)
{
    return in->x1 >= out->x1 && in->x2 <= out->x2 && in->y1 >= out->y1 && in->y2 <= out->y2;
}

int64_t kbd_nav_cost(const kbd_rect_t *a, const kbd_rect_t *b, kbd_dir_t dir)
{
    /* A control inside the other (a tile's corner button): reached sideways only. Up from
     * the tile goes to the tile above, not to its own button. */
    if ((dir == KBD_UP || dir == KBD_DOWN) && (inside(b, a) || inside(a, b))) {
        return -1;
    }
    /* Centres, doubled to stay in integers. */
    int64_t dx = (int64_t)b->x1 + b->x2 - a->x1 - a->x2;
    int64_t dy = (int64_t)b->y1 + b->y2 - a->y1 - a->y2;
    int64_t fwd, near, cross, off;
    bool beyond;    /* b lies wholly past a in that direction */
    switch (dir) {
    case KBD_RIGHT:
        beyond = b->x1 > a->x2;
        fwd = dx; near = (int64_t)b->x1 - a->x2; cross = gap(a->y1, a->y2, b->y1, b->y2); off = dy;
        break;
    case KBD_LEFT:
        beyond = b->x2 < a->x1;
        fwd = -dx; near = (int64_t)a->x1 - b->x2; cross = gap(a->y1, a->y2, b->y1, b->y2); off = dy;
        break;
    case KBD_DOWN:
        beyond = b->y1 > a->y2;
        fwd = dy; near = (int64_t)b->y1 - a->y2; cross = gap(a->x1, a->x2, b->x1, b->x2); off = dx;
        break;
    default:
        beyond = b->y2 < a->y1;
        fwd = -dy; near = (int64_t)a->y1 - b->y2; cross = gap(a->x1, a->x2, b->x1, b->x2); off = dx;
        break;
    }
    /* In line, the centre decides (a button at the end of a row is right of the row); out of
     * line, b must lie wholly past a (which implies fwd > 0): Up from a tile in the top row
     * does not go to the sidebar button level with it. */
    if (cross == 0 ? fwd <= 0 : !beyond) {
        return -1;
    }
    /* Distance is from a's edge to b's near edge (0 when they overlap): of a tile below and the
     * small button in that tile's top corner, the tile is nearer. The offset of the centres
     * only breaks ties: of two controls in line at the same distance, the one centred on a
     * wins. */
    if (near < 0) {
        near = 0;
    }
    return near * near + 4 * cross * cross + (off < 0 ? -off : off) / 2;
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
