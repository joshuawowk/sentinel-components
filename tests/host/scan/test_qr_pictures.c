/*
 * QR codes as the Tab5's camera sees them (1280 x 720), read the way sapp_qrscan does: at half size (every second pixel, as
 * camera_to_grey()), and at full size. The pictures are drawn here, not taken with a camera.
 */
#include <stdbool.h>
#include <stdio.h>
#include "sapp_scan.h"
#include "qr_picture.h"
#include "../t.h"
#include "../../../sapp_qrscan/qr_pix.h"

#define W 1280
#define H 720
enum { NONE = 0, HALF = 1, FULL = 2, BOTH = 3 };
static uint8_t g[W * H], small[W * H / 4], m[177 * 177];
static scan_result_t res[4];

static void clear(int grey) { memset(g, grey, sizeof(g)); }
static void put(const char *name, const look_t *k)
{
    const test_code_t *c = q_code(name);
    q_modules(c, m);
    q_draw(g, W, H, m, c->n, k);
}

static bool has(int n, const char *name)
{
    for (int i = 0; i < n; i++) {
        if (!res[i].truncated && !strcmp(res[i].text, q_code(name)->text)) {
            return true;
        }
    }
    return false;
}

static int read_it(bool full)
{
    const scan_opts_t o = {.formats = SCAN_QR, .try_harder = false, .try_invert = true, .max_codes = 4};      /* as qrscan.c */
    for (int y = 0; y < H / 2; y++) {
        for (int x = 0; x < W / 2; x++) {
            small[y * W / 2 + x] = g[y * 2 * W + x * 2];
        }
    }
    return full ? scan_grey(g, W, H, 0, &o, res, 4) : scan_grey(small, W / 2, H / 2, 0, &o, res, 4);
}

static void see(const char *what, const char *name, look_t k, int background, int want)
{
    clear(background);
    k.x = k.x ? k.x : W / 2;
    k.y = k.y ? k.y : H / 2;
    k.paper = k.paper || k.ink ? k.paper : 220;
    k.ink = k.ink || k.paper != 220 ? k.ink : 30;
    put(name, &k);
    q_lens(g, W, H, &k);
    int got = (has(read_it(false), name) ? HALF : 0) | (has(read_it(true), name) ? FULL : 0);
    printf("%-34s %-5s half %s, full %s\n", what, name, got & HALF ? "yes" : "-", got & FULL ? "yes" : "-");
    CHECK(want ? (got & want) == want : got == NONE);
}

static void test_looks(void)
{
    see("sharp", "one", (look_t){.px = 12}, 120, BOTH);
    see("fills the picture", "one", (look_t){.px = 17}, 120, BOTH);
    see("tiny, 3 px a module", "one", (look_t){.px = 3}, 120, FULL);
    see("too small, 1 px a module", "one", (look_t){.px = 1}, 120, NONE);
    see("in a corner", "one", (look_t){.px = 6, .x = 150, .y = 580}, 120, BOTH);
    for (int a = 15; a < 360; a += 30) {
        see("turned", "one", (look_t){.px = 9, .turn = (float)a}, 120, BOTH);
    }
    see("tilted to the side", "one", (look_t){.px = 11, .lean_x = 0.3f}, 120, BOTH);
    see("tilted back and turned", "one", (look_t){.px = 11, .lean_y = 0.18f, .turn = 20}, 120, BOTH);
    see("tilted back far and turned", "one", (look_t){.px = 11, .lean_y = 0.3f, .turn = 20}, 120, NONE);      /* the limit */
    see("blurred", "one", (look_t){.px = 12, .blur = 4}, 120, BOTH);
    see("dark", "one", (look_t){.px = 10, .ink = 8, .paper = 34, .noise = 3}, 12, BOTH);
    see("bright, little contrast", "one", (look_t){.px = 10, .ink = 190, .paper = 235, .noise = 6}, 250, BOTH);
    see("noisy", "one", (look_t){.px = 10, .noise = 50}, 120, BOTH);
    see("inverted (a dark page)", "one", (look_t){.px = 10, .ink = 230, .paper = 20}, 25, BOTH);
    see("ten accounts, 6 px", "ten", (look_t){.px = 6, .noise = 8}, 120, BOTH);
    see("ten accounts, 3 px", "ten", (look_t){.px = 3.2f}, 120, FULL);
    see("ten accounts, turned, blurred", "ten", (look_t){.px = 5.2f, .turn = 8, .blur = 1, .lean_x = 0.1f}, 120, FULL);
    see("the fullest code, 3.9 px", "full", (look_t){.px = 3.85f}, 220, FULL);
}

static void test_two(void)
{
    clear(200);
    put("one", &(look_t){.x = 330, .y = 360, .px = 9, .ink = 20, .paper = 230});
    put("bob", &(look_t){.x = 950, .y = 360, .px = 9, .ink = 20, .paper = 230, .turn = 10});
    int n = read_it(false);
    CHECK(n == 2 && has(n, "one") && has(n, "bob"));
    n = read_it(true);
    CHECK(n == 2 && has(n, "one") && has(n, "bob"));
    clear(128);
    CHECK(read_it(false) == 0 && read_it(true) == 0);
    look_t noise = {.noise = 127};
    q_lens(g, W, H, &noise);
    CHECK(read_it(false) == 0 && read_it(true) == 0);
}

static void test_limits(void)
{
    /* What is longer than the field is cut, and says so; the next field is not touched */
    clear(220);
    put("full", &(look_t){.x = W / 2, .y = H / 2, .px = 3.85f, .ink = 30, .paper = 220});
    memset(res, 0x55, sizeof(res));
    int n = read_it(true);
    CHECK(n == 1 && res[0].truncated == (strlen(q_code("full")->text) > SCAN_TEXT_MAX - 1));
    CHECK(strlen(res[0].text) == (res[0].truncated ? SCAN_TEXT_MAX - 1 : 2953));
    CHECK(((uint8_t *)&res[1])[0] == 0x55);
}

static void test_preview(void)
{
    /* A picture of 8 x 4 in rows of 10: halved, straight and mirrored; the spare pixels stay out of it */
    uint16_t in[40], out[9];
    for (int i = 0; i < 40; i++) {
        in[i] = (uint16_t)i;
    }
    memset(out, 0xff, sizeof(out));
    qr_pix_half(in, 8, 4, 10, out, false);
    static const uint16_t A[9] = {0, 2, 4, 6, 20, 22, 24, 26, 0xffff}, B[9] = {6, 4, 2, 0, 26, 24, 22, 20, 0xffff};
    CHECK(!memcmp(out, A, sizeof(A)));
    qr_pix_half(in, 8, 4, 10, out, true);
    CHECK(!memcmp(out, B, sizeof(B)));
}

int main(void)
{
    if (SCAN_TEXT_MAX > 2953) {             /* test_qr_short: only the cutting */
        test_looks();
        test_two();
    }
    test_limits();
    test_preview();
    return DONE();
}
