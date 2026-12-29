/* sapp_gfx video window geometry: rectangle cut-outs, fitting at k/16 scales, DIG-734 shapes. */
#include <string.h>
#include "vid_geom.h"
#include "t.h"

static vid_rect_t R(int32_t x, int32_t y, int32_t w, int32_t h)
{
    vid_rect_t r = {x, y, x + w - 1, y + h - 1};
    return r;
}

static int64_t area(const vid_rect_t *r)
{
    return (int64_t)(r->x2 - r->x1 + 1) * (r->y2 - r->y1 + 1);
}

static bool inside(int32_t x, int32_t y, const vid_rect_t *r)
{
    return x >= r->x1 && x <= r->x2 && y >= r->y1 && y <= r->y2;
}

/* Every pixel of a is in exactly one part or in the hole, never both. */
static bool minus_exact(vid_rect_t a, vid_rect_t hole)
{
    vid_rect_t p[4];
    int n = vid_rect_minus(&a, &hole, p);
    for (int32_t y = a.y1; y <= a.y2; y++) {
        for (int32_t x = a.x1; x <= a.x2; x++) {
            int c = 0;
            for (int i = 0; i < n; i++) {
                c += inside(x, y, &p[i]);
            }
            if (c != (inside(x, y, &hole) ? 0 : 1)) {
                return false;
            }
        }
    }
    for (int i = 0; i < n; i++) {
        if (p[i].x1 > p[i].x2 || p[i].y1 > p[i].y2 || p[i].x1 < a.x1 || p[i].x2 > a.x2 || p[i].y1 < a.y1 ||
            p[i].y2 > a.y2) {
            return false;
        }
    }
    return true;
}

static void test_minus(void)
{
    vid_rect_t p[4];
    vid_rect_t band = R(0, 40, 1280, 40), win = R(0, 56, 1280, 664);
    /* a band crossing the window's top edge keeps the strip above it */
    CHECK(vid_rect_minus(&band, &win, p) == 1);
    CHECK(p[0].x1 == 0 && p[0].x2 == 1279 && p[0].y1 == 40 && p[0].y2 == 55);
    /* a band inside the window is gone; one outside is whole */
    vid_rect_t in = R(0, 100, 1280, 40), out = R(0, 0, 1280, 40);
    CHECK(vid_rect_minus(&in, &win, p) == 0);
    CHECK(vid_rect_minus(&out, &win, p) == 1 && memcmp(&p[0], &out, sizeof(out)) == 0);
    /* a window short of the right edge (the PTZ panel beside it): the band keeps its right end */
    vid_rect_t win2 = R(0, 56, 1044, 664);
    CHECK(vid_rect_minus(&in, &win2, p) == 1 && p[0].x1 == 1044 && p[0].x2 == 1279);
    /* a hole in the middle cuts four parts */
    vid_rect_t big = R(0, 0, 100, 100), mid = R(40, 40, 20, 20);
    CHECK(vid_rect_minus(&big, &mid, p) == 4);
    int64_t s = 0;
    for (int i = 0; i < 4; i++) {
        s += area(&p[i]);
    }
    CHECK(s == 100 * 100 - 20 * 20);
    /* exhaustive on small shapes */
    bool ok = true;
    for (int hx = -3; hx < 9 && ok; hx++) {
        for (int hy = -3; hy < 9 && ok; hy++) {
            for (int hw = 1; hw < 8 && ok; hw += 2) {
                for (int hh = 1; hh < 8 && ok; hh += 3) {
                    ok = minus_exact(R(0, 0, 6, 5), R(hx, hy, hw, hh));
                }
            }
        }
    }
    CHECK(ok);
}

static void test_safe(void)
{
    /* the strip that stalled the accelerator (1184x6 at 270 degrees: seen by the engine as 6x1184) */
    CHECK(!vid_ppa_safe(6, 1184, 16));
    /* ordinary video blits */
    CHECK(vid_ppa_safe(640, 360, 32));
    CHECK(vid_ppa_safe(1280, 720, 16));
    CHECK(vid_ppa_safe(1920, 1080, 10));
    /* one unit is always fine */
    CHECK(vid_ppa_safe(64, 16, 16));
    CHECK(vid_ppa_safe(1, 1, 16));
    /* 65 columns: a one-column leftover unit of 16 rows (256 bits) */
    CHECK(!vid_ppa_safe(65, 16, 16));
    CHECK(!vid_ppa_safe(0, 10, 16) && !vid_ppa_safe(10, 10, 0) && !vid_ppa_safe(10, 10, 256));
}

static void test_fit(void)
{
    vid_fit_t f;
    /* 640x360 into a 1280x720 screen: exactly twice */
    CHECK(vid_fit(0, 0, 640, 360, 1280, 720, VID_FIT_EVEN, &f));
    CHECK(f.k == 32 && f.out_w == 1280 && f.out_h == 720 && f.out_x == 0 && f.out_y == 0);
    CHECK(f.in_x == 0 && f.in_y == 0 && f.in_w == 640 && f.in_h == 360);
    /* into CCTV's 1280x664 picture area: height decides, 29/16. The whole width would come out
     * 1160 columns, 8 past a unit of 64 (a leftover unit of 8x14 pixels, too close to the FIFO),
     * so 2 columns go each side: 1152 */
    CHECK(vid_fit(0, 0, 640, 360, 1280, 664, VID_FIT_EVEN, &f));
    CHECK(f.k == 29 && f.in_x == 2 && f.in_w == 636 && f.in_h == 360);
    CHECK(f.out_w == 1152 && f.out_h == 652 && f.out_x == 64 && f.out_y == 6);
    /* filled instead: 1280 wide, the top and bottom cropped */
    CHECK(vid_fit(0, 0, 640, 360, 1280, 664, VID_FIT_EVEN | VID_FIT_FILL, &f));
    CHECK(f.k == 32 && f.out_w == 1280 && f.out_h <= 664 && f.out_h >= 660);
    CHECK(f.in_w == 640 && f.in_h < 360 && f.in_y > 0 && (f.in_y & 1) == 0 && (f.in_h & 1) == 0);
    /* 1080p down: 10/16 */
    CHECK(vid_fit(0, 0, 1920, 1080, 1280, 720, 0, &f));
    CHECK(f.k == 10 && f.out_w == 1200 && f.out_h == 675 && f.out_x == 40 && f.out_y == 22);
    /* a crop of the picture keeps its offset */
    CHECK(vid_fit(100, 50, 320, 180, 1280, 720, 0, &f));
    CHECK(f.in_x == 100 && f.in_y == 50 && f.k == 64 && f.out_w == 1280);
    /* odd offsets and sizes are made even for YUV */
    CHECK(vid_fit(1, 1, 641, 361, 1280, 720, VID_FIT_EVEN, &f));
    CHECK((f.in_x & 1) == 0 && (f.in_y & 1) == 0 && (f.in_w & 1) == 0 && (f.in_h & 1) == 0);
    CHECK(f.in_x >= 1 && f.in_x + f.in_w <= 642 && f.in_y + f.in_h <= 362);
    /* tiny pictures stop at 16x; huge ones do not fit */
    CHECK(vid_fit(0, 0, 8, 8, 1280, 720, 0, &f) && f.k == 255 && f.out_w == 127);
    CHECK(!vid_fit(0, 0, 30000, 30000, 1280, 720, 0, &f));
    CHECK(!vid_fit(0, 0, 0, 10, 1280, 720, 0, &f) && !vid_fit(-2, 0, 10, 10, 1280, 720, 0, &f));
    /* every result is safe for the PPA and inside the window, over many shapes */
    bool ok = true;
    for (int w = 2; w <= 2000 && ok; w += 37) {
        for (int h = 2; h <= 1200 && ok; h += 23) {
            for (unsigned fl = 0; fl < 4 && ok; fl++) {
                if (!vid_fit(0, 0, w, h, 1044, 664, fl, &f)) {
                    continue;
                }
                ok = vid_ppa_safe(f.in_w, f.in_h, f.k) && f.out_w <= 1044 && f.out_h <= 664 && f.out_x >= 0 &&
                     f.out_y >= 0 && f.in_x + f.in_w <= w && f.in_y + f.in_h <= h &&
                     f.out_w == f.in_w * f.k / 16 && f.out_h == f.in_h * f.k / 16;
                if (!ok) {
                    printf("bad fit %dx%d flags %u: k %d in %d,%d %dx%d out %d,%d %dx%d\n", w, h, fl, (int)f.k,
                           (int)f.in_x, (int)f.in_y, (int)f.in_w, (int)f.in_h, (int)f.out_x, (int)f.out_y,
                           (int)f.out_w, (int)f.out_h);
                }
            }
        }
    }
    CHECK(ok);
}

/* A header over the window's top rows: the picture loses its top, keeps its scale and bottom edge. */
static void test_crop_top(void)
{
    static const struct { int32_t w, h, ww, wh; unsigned fl; } C[] = {
        {1280, 720, 1280, 720, 0}, {1280, 720, 1280, 720, VID_FIT_EVEN}, {640, 360, 1280, 720, VID_FIT_EVEN},
        {1920, 1080, 1280, 720, 0}, {1280, 720, 1280, 664, 0}, {800, 600, 1280, 720, 0},
        {1280, 720, 1280, 720, VID_FIT_FILL}, {1920, 1080, 1280, 720, VID_FIT_EVEN | VID_FIT_FILL},
        {320, 240, 1280, 720, VID_FIT_EVEN}, {1024, 768, 720, 1280, 0},
    };
    for (size_t i = 0; i < sizeof(C) / sizeof(C[0]); i++) {
        int cropped = 0;
        vid_fit_t f0;
        CHECK(vid_fit(0, 0, C[i].w, C[i].h, C[i].ww, C[i].wh, C[i].fl, &f0));
        for (int32_t top = 0; top <= 200; top += 8) {
            vid_fit_t f, g;
            CHECK(vid_fit(0, 0, C[i].w, C[i].h, C[i].ww, C[i].wh, C[i].fl, &f));
            g = f;
            if (!vid_crop_top(&g, top, C[i].fl)) {
                CHECK(f.out_y < top);
                continue;
            }
            CHECK(g.out_y >= top);
            CHECK(g.k == f.k && g.in_x == f.in_x && g.in_w == f.in_w && g.out_x == f.out_x);
            CHECK(g.out_y + g.out_h == f.out_y + f.out_h);
            CHECK(g.in_y + g.in_h == f.in_y + f.in_h);
            CHECK(g.out_h == (int32_t)((int64_t)g.in_h * g.k / 16));
            CHECK(vid_ppa_safe(g.in_w, g.in_h, g.k));
            if (f.out_y >= top) {
                CHECK(!memcmp(&f, &g, sizeof(f)));
            } else {
                cropped++;
                /* no more of the picture lost than the rows under the header and a trim */
                CHECK(g.out_y - top <= 32 * g.k / 16 + 2);
            }
            if (C[i].fl & VID_FIT_EVEN) {
                CHECK(!(g.in_y & 1) && !(g.in_h & 1));
            }
        }
        CHECK(cropped > 10 || f0.out_y > 200);     /* a picture letterboxed below 200 is never cropped */
    }
    vid_fit_t f;
    CHECK(vid_fit(0, 0, 1280, 720, 1280, 720, 0, &f));
    CHECK(f.k == 16 && f.out_y == 0);
    CHECK(vid_crop_top(&f, 72, 0));
    CHECK(f.in_y >= 72 && f.out_y >= 72 && f.out_y + f.out_h == 720);
    CHECK(vid_fit(0, 0, 1280, 720, 1280, 720, 0, &f));
    CHECK(!vid_crop_top(&f, 720, 0));
}

int main(void)
{
    test_minus();
    test_safe();
    test_fit();
    test_crop_top();
    return DONE();
}
