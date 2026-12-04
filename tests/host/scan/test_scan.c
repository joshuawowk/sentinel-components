/* sapp_scan: draws the codes of scan_vectors.h into grey pictures and reads them back through the
 * C API, as an app does with a camera frame. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "sapp_scan.h"
#include "scan_vectors.h"
#include "../t.h"

typedef struct {
    uint8_t *px;
    int w, h, stride;
} pic_t;

static pic_t pic_new(int w, int h, int stride)
{
    pic_t p = {malloc((size_t)stride * h), w, h, stride};
    memset(p.px, 0xff, (size_t)stride * h);  /* white paper */
    return p;
}

static int qr_size(const char *const *m)
{
    return (int)strlen(m[0]);
}

/* A QR code at (x0, y0), `scale` pixels per module, dark modules at grey level `ink`. */
static void draw_qr(pic_t *p, const char *const *m, int x0, int y0, int scale, uint8_t ink)
{
    for (int r = 0; m[r]; r++) {
        for (int c = 0; m[r][c]; c++) {
            if (m[r][c] != '1') {
                continue;
            }
            for (int y = 0; y < scale; y++) {
                memset(p->px + (size_t)(y0 + r * scale + y) * p->stride + x0 + c * scale, ink, (size_t)scale);
            }
        }
    }
}

/* A 1D code at (x0, y0), `scale` pixels per module, `height` rows tall. */
static void draw_bars(pic_t *p, const char *mods, int x0, int y0, int scale, int height)
{
    for (int i = 0; mods[i]; i++) {
        if (mods[i] != '1') {
            continue;
        }
        for (int y = 0; y < height; y++) {
            memset(p->px + (size_t)(y0 + y) * p->stride + x0 + i * scale, 0, (size_t)scale);
        }
    }
}

static scan_result_t res[4];

static void test_qr(void)
{
    int n = qr_size(qr_asset), scale = 6, quiet = 4 * scale;
    int side = n * scale + 2 * quiet;
    pic_t p = pic_new(side, side, side);
    draw_qr(&p, qr_asset, quiet, quiet, scale, 0);
    int got = scan_grey(p.px, p.w, p.h, 0, NULL, res, 4);
    CHECK(got == 1);
    CHECK(!strncmp(res[0].format, "QR Code", 7));   /* "QR Code" or "QR Code Model 2" */
    CHECK(!strcmp(res[0].text, QR_ASSET_TEXT));
    CHECK(!res[0].truncated);
    /* Corners: the symbol's outer edges, give or take a module. */
    int lo = quiet, hi = quiet + n * scale;
    CHECK(abs(res[0].x[0] - lo) <= scale && abs(res[0].y[0] - lo) <= scale);
    CHECK(abs(res[0].x[1] - hi) <= scale && abs(res[0].y[1] - lo) <= scale);
    CHECK(abs(res[0].x[2] - hi) <= scale && abs(res[0].y[2] - hi) <= scale);
    CHECK(abs(res[0].x[3] - lo) <= scale && abs(res[0].y[3] - hi) <= scale);

    /* Only QR asked for: still found. Only linear codes asked for: not. */
    scan_opts_t o = {.formats = SCAN_QR};
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 1);
    o.formats = SCAN_LINEAR;
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 0);
    o.formats = SCAN_DATAMATRIX | SCAN_AZTEC | SCAN_PDF417;
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 0);
    free(p.px);
}

/* A camera sees grey on grey: dark grey ink on light grey paper, with a gradient. */
static void test_qr_low_contrast(void)
{
    int n = qr_size(qr_wifi), scale = 4, quiet = 5 * scale;
    int side = n * scale + 2 * quiet;
    pic_t p = pic_new(side, side, side);
    for (int y = 0; y < side; y++) {
        for (int x = 0; x < side; x++) {
            p.px[y * side + x] = (uint8_t)(170 + x * 40 / side);
        }
    }
    draw_qr(&p, qr_wifi, quiet, quiet, scale, 90);
    int got = scan_grey(p.px, p.w, p.h, 0, NULL, res, 4);
    CHECK(got == 1 && !strcmp(res[0].text, QR_WIFI_TEXT));
    free(p.px);
}

/* Light on dark (a code on a screen in dark mode) needs try_invert. */
static void test_qr_inverted(void)
{
    int n = qr_size(qr_asset), scale = 5, quiet = 4 * scale;
    int side = n * scale + 2 * quiet;
    pic_t p = pic_new(side, side, side);
    draw_qr(&p, qr_asset, quiet, quiet, scale, 0);
    for (int i = 0; i < side * side; i++) {
        p.px[i] = (uint8_t)(255 - p.px[i]);
    }
    scan_opts_t o = {0};
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 0);
    o.try_invert = true;
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 1 && !strcmp(res[0].text, QR_ASSET_TEXT));
    free(p.px);
}

/* Rows wider than the picture (a crop of a camera frame) and a YUYV frame read in place. */
static void test_stride_and_yuyv(void)
{
    int n = qr_size(qr_asset), scale = 4, quiet = 4 * scale;
    int side = n * scale + 2 * quiet, stride = side + 37;
    pic_t p = pic_new(side, side, stride);
    for (int y = 0; y < side; y++) {
        memset(p.px + (size_t)y * stride + side, 0, (size_t)(stride - side));  /* black beyond the edge */
    }
    draw_qr(&p, qr_asset, quiet, quiet, scale, 0);
    CHECK(scan_grey(p.px, side, side, stride, NULL, res, 4) == 1 && !strcmp(res[0].text, QR_ASSET_TEXT));

    int ystride = side * 2 + 8;
    uint8_t *yuyv = malloc((size_t)ystride * side);
    for (int y = 0; y < side; y++) {
        for (int x = 0; x < side; x++) {
            yuyv[y * ystride + 2 * x] = p.px[y * stride + x];
            yuyv[y * ystride + 2 * x + 1] = (uint8_t)(x & 1 ? 200 : 40);  /* chroma must be skipped */
        }
    }
    CHECK(scan_yuyv(yuyv, side, side, ystride, NULL, res, 4) == 1 && !strcmp(res[0].text, QR_ASSET_TEXT));
    CHECK(scan_yuyv(yuyv, side, side, 0, NULL, res, 4) <= 1);  /* wrong stride: no crash */
    free(yuyv);
    free(p.px);
}

static void test_long_text(void)
{
    int n = qr_size(qr_long), scale = 3, quiet = 4 * scale;
    int side = n * scale + 2 * quiet;
    pic_t p = pic_new(side, side, side);
    draw_qr(&p, qr_long, quiet, quiet, scale, 0);
    CHECK(scan_grey(p.px, p.w, p.h, 0, NULL, res, 4) == 1);
    CHECK(res[0].truncated);
    CHECK(strlen(res[0].text) == SCAN_TEXT_MAX - 1);
    CHECK(!memcmp(res[0].text, "ABCDEFGHIJKLMNOPQRSTUVWXYZABC", 29));
    CHECK(res[0].text[SCAN_TEXT_MAX - 2] == 'A' + (SCAN_TEXT_MAX - 2) % 26);
    free(p.px);
}

/* Two codes in one picture; max_codes and `max` both limit the results. */
static void test_two_codes(void)
{
    int na = qr_size(qr_asset), nw = qr_size(qr_wifi), n = na > nw ? na : nw;
    int scale = 4, quiet = 4 * scale, cell = n * scale + 2 * quiet;
    pic_t p = pic_new(cell * 2, cell, cell * 2);
    draw_qr(&p, qr_asset, quiet + (n - na) * scale / 2, quiet + (n - na) * scale / 2, scale, 0);
    draw_qr(&p, qr_wifi, cell + quiet + (n - nw) * scale / 2, quiet + (n - nw) * scale / 2, scale, 0);
    int got = scan_grey(p.px, p.w, p.h, 0, NULL, res, 4);
    CHECK(got == 2);
    if (got == 2) {
        int a = !strcmp(res[0].text, QR_ASSET_TEXT) ? 0 : 1;
        CHECK(!strcmp(res[a].text, QR_ASSET_TEXT) && !strcmp(res[1 - a].text, QR_WIFI_TEXT));
    }
    scan_opts_t o = {.max_codes = 1};
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 1);
    CHECK(scan_grey(p.px, p.w, p.h, 0, NULL, res, 1) == 1);
    free(p.px);
}

static void test_linear(void)
{
    int scale = 3, quiet = 12 * scale, len = (int)strlen(c128);
    pic_t p = pic_new(len * scale + 2 * quiet, 120, len * scale + 2 * quiet);
    draw_bars(&p, c128, quiet, 20, scale, 80);
    CHECK(scan_grey(p.px, p.w, p.h, 0, NULL, res, 4) == 1);
    CHECK(!strcmp(res[0].format, "Code 128") && !strcmp(res[0].text, C128_TEXT));
    scan_opts_t o = {.formats = SCAN_LINEAR};
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 1);
    o.formats = SCAN_QR;
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 0);
    free(p.px);

    len = (int)strlen(ean13);
    p = pic_new(len * scale + 2 * quiet, 120, len * scale + 2 * quiet);
    draw_bars(&p, ean13, quiet, 20, scale, 80);
    CHECK(scan_grey(p.px, p.w, p.h, 0, NULL, res, 4) == 1);
    CHECK(!strcmp(res[0].format, "EAN-13") && !strcmp(res[0].text, EAN13_TEXT));
    free(p.px);
}

static void test_nothing_and_bad_args(void)
{
    pic_t p = pic_new(160, 120, 160);
    for (int i = 0; i < 160 * 120; i++) {
        p.px[i] = (uint8_t)((i * 2654435761u) >> 24);  /* noise */
    }
    scan_opts_t o = {.try_harder = true, .try_invert = true};
    CHECK(scan_grey(p.px, p.w, p.h, 0, &o, res, 4) == 0);
    CHECK(scan_grey(NULL, 160, 120, 0, NULL, res, 4) == -1);
    CHECK(scan_grey(p.px, 160, 120, 0, NULL, NULL, 4) == -1);
    CHECK(scan_grey(p.px, 160, 120, 0, NULL, res, 0) == -1);
    CHECK(scan_grey(p.px, 0, 120, 0, NULL, res, 4) == -1);
    CHECK(scan_grey(p.px, 160, 120, 100, NULL, res, 4) == -1);   /* stride < width */
    CHECK(scan_yuyv(p.px, 80, 120, 100, NULL, res, 4) == -1);    /* stride < 2 * width */
    CHECK(!strncmp(scan_version(), "zxing-cpp 3.", 12));
    free(p.px);
}

int main(void)
{
    test_qr();
    test_qr_low_contrast();
    test_qr_inverted();
    test_stride_and_yuyv();
    test_long_text();
    test_two_codes();
    test_linear();
    test_nothing_and_bad_args();
    return DONE();
}
