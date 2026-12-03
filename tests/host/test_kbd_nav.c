#include "kbd_nav.h"
#include "t.h"

static kbd_rect_t R(int32_t x, int32_t y, int32_t w, int32_t h)
{
    kbd_rect_t r = {x, y, x + w - 1, y + h - 1};
    return r;
}

/* Index of the cheapest target from a, or -1. */
static int best(kbd_rect_t a, const kbd_rect_t *c, int n, kbd_dir_t dir)
{
    int b = -1;
    int64_t bd = 0;
    for (int i = 0; i < n; i++) {
        int64_t d = kbd_nav_cost(&a, &c[i], dir);
        if (d >= 0 && (b < 0 || d < bd)) {
            b = i;
            bd = d;
        }
    }
    return b;
}

static void test_direction(void)
{
    kbd_rect_t a = R(100, 100, 50, 50);
    kbd_rect_t right = R(200, 100, 50, 50), left = R(0, 100, 50, 50);
    kbd_rect_t below = R(100, 200, 50, 50), above = R(100, 0, 50, 50);
    CHECK(kbd_nav_cost(&a, &right, KBD_RIGHT) > 0);
    CHECK(kbd_nav_cost(&a, &right, KBD_LEFT) == -1);
    CHECK(kbd_nav_cost(&a, &left, KBD_LEFT) > 0);
    CHECK(kbd_nav_cost(&a, &below, KBD_DOWN) > 0);
    CHECK(kbd_nav_cost(&a, &below, KBD_UP) == -1);
    CHECK(kbd_nav_cost(&a, &above, KBD_UP) > 0);
    CHECK(kbd_nav_cost(&a, &a, KBD_DOWN) == -1);           /* same centre: not in any direction */
}

/* The jiggler's page on 2026-12-03: Exit at the top right, three wide button matrices in
 * the right-hand card, a small switch at the bottom right. Down from Exit went to the
 * switch, skipping the matrices, because their centres are far to the left. */
static void test_wide_controls_in_line(void)
{
    kbd_rect_t exit_btn = R(1176, 14, 80, 52);
    kbd_rect_t c[] = {
        R(1150, 522, 80, 40),     /* switch */
        R(660, 130, 590, 110),    /* "Nudge every" */
        R(660, 290, 590, 56),     /* "Movement" */
        R(660, 400, 590, 56),     /* "Pause by itself after" */
    };
    CHECK(best(exit_btn, c, 4, KBD_DOWN) == 1);
    CHECK(best(c[1], c, 4, KBD_DOWN) == 2);
    CHECK(best(c[2], c, 4, KBD_DOWN) == 3);
    CHECK(best(c[3], c, 4, KBD_DOWN) == 0);
    CHECK(best(c[0], c, 4, KBD_UP) == 3);
    CHECK(best(c[0], c, 4, KBD_DOWN) == -1);
}

/* Right from the jiggler's Pause button: two matrices overlap its rows at the same
 * distance; the one centred on it wins. */
static void test_tie_centred(void)
{
    kbd_rect_t pause = R(44, 285, 320, 122);
    kbd_rect_t c[] = {R(642, 158, 588, 128), R(642, 330, 588, 64)};
    CHECK(best(pause, c, 2, KBD_RIGHT) == 1);
}

/* Left from Pause went to the narrower button under it, whose centre is a little to the
 * left. It is below Pause, not left of it. */
static void test_edges_past(void)
{
    kbd_rect_t pause = R(44, 285, 320, 122), mouse = R(44, 423, 259, 52);
    CHECK(kbd_nav_cost(&pause, &mouse, KBD_LEFT) == -1);
    CHECK(kbd_nav_cost(&pause, &mouse, KBD_DOWN) >= 0);
    CHECK(kbd_nav_cost(&mouse, &pause, KBD_UP) >= 0);
    CHECK(kbd_nav_cost(&mouse, &pause, KBD_RIGHT) == -1);
    kbd_rect_t wide = R(0, 0, 1000, 50), inside = R(400, 100, 100, 50);
    CHECK(kbd_nav_cost(&wide, &inside, KBD_LEFT) == -1);
    CHECK(kbd_nav_cost(&wide, &inside, KBD_RIGHT) == -1);
    CHECK(kbd_nav_cost(&inside, &wide, KBD_UP) >= 0);
    /* A button at the end of a clickable row: in line, so the centres decide. */
    kbd_rect_t row = R(0, 0, 1000, 60), end = R(880, 10, 100, 40);
    CHECK(kbd_nav_cost(&row, &end, KBD_RIGHT) >= 0);
    CHECK(kbd_nav_cost(&end, &row, KBD_LEFT) >= 0);
    CHECK(kbd_nav_cost(&row, &end, KBD_LEFT) == -1);
}

/* The launcher's Home tiles (2026-12-03): a ≡ button in each tile's top-right corner. Up from
 * the bottom tile went to its own button. */
static void test_nested(void)
{
    kbd_rect_t mj = R(412, 123, 264, 212), mj_btn = R(604, 139, 56, 56);
    kbd_rect_t mm = R(412, 355, 264, 212), mm_btn = R(604, 371, 56, 56);
    kbd_rect_t c[] = {mj, mj_btn, mm, mm_btn};
    CHECK(best(mm, c, 4, KBD_UP) == 0);             /* the tile above */
    CHECK(best(mm, c, 4, KBD_RIGHT) == 3);          /* its own button */
    CHECK(best(mm_btn, c, 4, KBD_LEFT) == 2);       /* back to its tile */
    CHECK(best(mj_btn, c, 4, KBD_DOWN) == 2);       /* the tile below, not its own tile */
    CHECK(best(mj, c, 4, KBD_DOWN) == 2);
    CHECK(kbd_nav_cost(&mm, &mm_btn, KBD_UP) == -1);
    /* The sidebar's Home button, level with the top row: not above it. */
    kbd_rect_t home = R(8, 96, 80, 84), add_app = R(345, 591, 168, 56);
    CHECK(kbd_nav_cost(&mj, &home, KBD_UP) == -1);
    CHECK(kbd_nav_cost(&mj, &home, KBD_LEFT) >= 0);
    /* Right from the Add app button (under the tiles): the tile above-right is not to its right. */
    CHECK(kbd_nav_cost(&add_app, &mm, KBD_RIGHT) == -1);
    CHECK(kbd_nav_cost(&add_app, &mm, KBD_UP) >= 0);
    CHECK(kbd_nav_cost(&mm_btn, &mm, KBD_DOWN) == -1);
}

/* A grid: in line beats diagonal, near beats far. */
static void test_grid(void)
{
    kbd_rect_t c[9];
    for (int i = 0; i < 9; i++) {
        c[i] = R(100 * (i % 3), 100 * (i / 3), 80, 80);
    }
    CHECK(best(c[0], c, 9, KBD_RIGHT) == 1);
    CHECK(best(c[0], c, 9, KBD_DOWN) == 3);
    CHECK(best(c[4], c, 9, KBD_UP) == 1);
    CHECK(best(c[4], c, 9, KBD_LEFT) == 3);
    CHECK(best(c[8], c, 9, KBD_LEFT) == 7);
    CHECK(best(c[2], c, 9, KBD_RIGHT) == -1);
}

/* With nothing in line, the nearest across wins. */
static void test_nothing_in_line(void)
{
    kbd_rect_t a = R(0, 0, 50, 50);
    kbd_rect_t c[] = {R(300, 200, 50, 50), R(100, 300, 50, 50)};
    CHECK(best(a, c, 2, KBD_DOWN) == 1);
}

/* Rows of 4, 4 and 3 buttons, like a choice matrix. */
static void test_btnm_edge(void)
{
    kbd_rect_t a[11];
    for (int i = 0; i < 8; i++) {
        a[i] = R(100 * (i % 4), 60 * (i / 4), 90, 50);
    }
    for (int i = 0; i < 3; i++) {
        a[8 + i] = R(130 * i, 120, 120, 50);
    }
    CHECK(kbd_nav_btnm_edge(a, NULL, 11, 0, KBD_UP));
    CHECK(!kbd_nav_btnm_edge(a, NULL, 11, 0, KBD_DOWN));
    CHECK(kbd_nav_btnm_edge(a, NULL, 11, 0, KBD_LEFT));
    CHECK(!kbd_nav_btnm_edge(a, NULL, 11, 0, KBD_RIGHT));
    CHECK(kbd_nav_btnm_edge(a, NULL, 11, 3, KBD_RIGHT));
    CHECK(!kbd_nav_btnm_edge(a, NULL, 11, 5, KBD_UP));
    CHECK(kbd_nav_btnm_edge(a, NULL, 11, 9, KBD_DOWN));
    CHECK(kbd_nav_btnm_edge(a, NULL, 11, 10, KBD_RIGHT));
    CHECK(!kbd_nav_btnm_edge(a, NULL, 11, 9, KBD_LEFT));
    /* The last row hidden: the middle row is the bottom. */
    bool skip[11] = {0};
    skip[8] = skip[9] = skip[10] = true;
    CHECK(kbd_nav_btnm_edge(a, skip, 11, 5, KBD_DOWN));
    CHECK(!kbd_nav_btnm_edge(a, NULL, 11, 5, KBD_DOWN));
    CHECK(kbd_nav_btnm_edge(a, NULL, 11, 11, KBD_DOWN));    /* no selection */
    /* One button. */
    CHECK(kbd_nav_btnm_edge(a, NULL, 1, 0, KBD_RIGHT));
}

int main(void)
{
    test_direction();
    test_wide_controls_in_line();
    test_tie_centred();
    test_edges_past();
    test_nested();
    test_grid();
    test_nothing_in_line();
    test_btnm_edge();
    return DONE();
}
