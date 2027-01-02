/*
 * Broken QR codes: real ones with modules changed (so the reader gets past finding them and into the error correction and the
 * text), drawn in any size and turn, and pictures of noise. ASan and UBSan watch; the results must stay within their fields.
 *   fuzz_qr N [SEED]                            N pictures (part of the tests, with a small N)
 *   -DLIBFUZZER and clang -fsanitize=fuzzer     libFuzzer: the input is which code, how it lies, and the modules to turn over
 */
#include <stdbool.h>
#include <stdio.h>
#include "sapp_scan.h"
#include "qr_picture.h"

#define MUST(c) do { if (!(c)) { fprintf(stderr, "broken rule, line %d: %s\n", __LINE__, #c); abort(); } } while (0)
static uint8_t g[420 * 420], m[177 * 177];
static scan_result_t res[3];
static long s_found, s_same, s_other;

static void look(int w, int h, const scan_opts_t *o, const char *text)
{
    memset(&res[2], 0x55, sizeof(res[2]));
    int n = scan_grey(g, w, h, 0, o, res, 2);
    MUST(n >= 0 && n <= 2 && res[2].format[0] == 0x55);
    for (int i = 0; i < n; i++) {
        MUST(memchr(res[i].text, 0, sizeof(res[i].text)) && memchr(res[i].format, 0, sizeof(res[i].format)));
        s_found++;
        bool same = text && !strncmp(res[i].text, text, SCAN_TEXT_MAX - 1);
        s_same += same;
        s_other += !same;
        if (!same) {
            printf("picture of %d x %d, drawn: %.60s, read as %s: %.60s (%d bytes)\n", w, h, text ? text : "(noise)", res[i].format, res[i].text, (int)strlen(res[i].text));
        }
    }
}

static void one(const uint8_t *d, size_t len)
{
    uint8_t head[8] = {0};
    memcpy(head, d, len < 8 ? len : 8);
    d += len < 8 ? len : 8;
    len -= len < 8 ? len : 8;
    const test_code_t *c = &TEST_CODES[head[0] % 8];            /* without the fullest: it would take all the time */
    q_modules(c, m);
    for (size_t i = 0; i + 1 < len; i += 2) {                   /* each pair: a run of modules turned over */
        int at = (d[i] | d[i + 1] << 8) % (c->n * c->n);
        for (int k = 0; k < (d[i + 1] >> 6) + 1 && at + k < c->n * c->n; k++) {
            m[at + k] ^= 1;
        }
    }
    look_t k = {.px = 2 + (float)(head[1] % 32) / 16, .turn = head[2] & 1 ? (float)head[2] * 1.4f : 0, .lean_x = (float)(head[3] % 32) / 100,
                .ink = head[4] & 1 ? 230 : 20, .paper = head[4] & 1 ? 20 : 230, .blur = (head[4] >> 1) % 8 == 0, .noise = head[5] % 64};
    int side = (int)((float)(c->n + 8) * k.px) + head[6] % 16;
    side = side > 420 ? 420 : side;
    k.x = k.y = (float)side / 2;
    memset(g, 128, (size_t)side * (size_t)side);
    q_draw(g, side, side, m, c->n, &k);
    q_lens(g, side, side, &k);
    scan_opts_t o = {.formats = SCAN_QR, .try_harder = head[7] & 1, .try_invert = true, .max_codes = 2};
    look(side, side, &o, c->text);
}

#ifdef LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) { one(d, n); return 0; }
#else
int main(int argc, char **argv)
{
    long n = argc > 1 ? atol(argv[1]) : 400;
    uint32_t seed = argc > 2 ? (uint32_t)atol(argv[2]) : 1;
    for (long i = 0; i < n; i++) {
        q_r = (seed * 7919u + (uint32_t)i) * 2654435761u | 1;
        uint8_t d[8 + 400];
        for (size_t k = 0; k < sizeof(d); k++) {
            d[k] = (uint8_t)q_rnd();
        }
        d[0] = (uint8_t)(i % 8);
        one(d, 8 + q_rnd() % (i % 4 ? 30u : 400u));
        if (i % 50 == 0) {                                      /* noise, and squares: much that could be a finder pattern */
            int w = 40 + (int)(q_rnd() % 300), h = 40 + (int)(q_rnd() % 300), s = 1 + (int)(q_rnd() % 6);
            for (int y = 0; y < h; y++) {
                for (int x = 0; x < w; x++) {
                    g[y * w + x] = y % s && x ? y % s == 0 || x % s ? g[y * w + x - 1] : (uint8_t)q_rnd() : (uint8_t)q_rnd();
                }
            }
            scan_opts_t o = {.formats = SCAN_QR, .try_harder = true, .try_invert = true, .max_codes = 2};
            look(w, h, &o, NULL);
        }
    }
    printf("fuzz_qr: %ld pictures, %ld codes read, %ld of them as drawn, %ld with another text (a Micro QR code by chance has little to check)\n", n, s_found, s_same, s_other);
    return s_same ? 0 : 1;
}
#endif
