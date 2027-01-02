/* Draws a code of sapp_qrscan/test_codes.h into a grey picture as a camera would see it: turned, tilted, blurred, dark, noisy. */
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../../../sapp_qrscan/test_codes.h"

typedef struct {
    float x, y;                 /* the middle of the code, in pixels */
    float px;                   /* pixels a module */
    float turn, lean_x, lean_y; /* degrees; perspective: how much smaller the far edge is, 0 to 0.5 */
    int ink, paper;             /* grey levels; ink > paper: light on dark */
    int blur;                   /* radius of a box blur in pixels, twice */
    int noise;                  /* +- grey levels */
} look_t;

static uint32_t q_r = 1;
static uint32_t q_rnd(void) { q_r ^= q_r << 13; q_r ^= q_r >> 17; q_r ^= q_r << 5; return q_r; }

static const test_code_t *q_code(const char *name)
{
    for (size_t i = 0; i < sizeof(TEST_CODES) / sizeof(TEST_CODES[0]); i++) {
        if (!strcmp(TEST_CODES[i].name, name)) {
            return &TEST_CODES[i];
        }
    }
    abort();
}

static void q_modules(const test_code_t *c, uint8_t *m)
{
    int w = (c->n + 3) / 4;
    for (int y = 0; y < c->n; y++) {
        for (int x = 0; x < c->n; x++) {
            char h = c->rows[y * w + x / 4];
            m[y * c->n + x] = (h <= '9' ? h - '0' : h - 'a' + 10) >> (3 - x % 4) & 1;
        }
    }
}

/* The code with its quiet zone of four modules over what is in the picture already */
static void q_draw(uint8_t *g, int w, int h, const uint8_t *m, int n, const look_t *k)
{
    float c = cosf(k->turn * 3.14159265f / 180), s = sinf(k->turn * 3.14159265f / 180), half = (float)n / 2 + 4;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float dx = ((float)x + 0.5f - k->x) / k->px, dy = ((float)y + 0.5f - k->y) / k->px;
            float p = 1 + k->lean_x * dx / half + k->lean_y * dy / half;
            if (p < 0.2f) {
                continue;
            }
            dx /= p;
            dy /= p;
            float u = c * dx + s * dy, v = -s * dx + c * dy;
            if (fabsf(u) >= half || fabsf(v) >= half) {
                continue;
            }
            int mx = (int)floorf(u + (float)n / 2), my = (int)floorf(v + (float)n / 2);
            g[y * w + x] = (uint8_t)(mx >= 0 && my >= 0 && mx < n && my < n && m[my * n + mx] ? k->ink : k->paper);
        }
    }
}

static void q_lens(uint8_t *g, int w, int h, const look_t *k)
{
    uint8_t *t = (uint8_t *)malloc((size_t)(w > h ? w : h));
    for (int pass = 0; k->blur && pass < 4; pass++) {
        bool rows = !(pass & 1);
        int lines = rows ? h : w, len = rows ? w : h, step = rows ? 1 : w, r = k->blur;
        for (int l = 0; l < lines; l++) {
            uint8_t *p = g + (rows ? l * w : l);
            int sum = 0;
            for (int i = -r; i <= r; i++) {
                sum += p[(i < 0 ? 0 : i >= len ? len - 1 : i) * step];
            }
            for (int i = 0; i < len; i++) {
                t[i] = (uint8_t)(sum / (2 * r + 1));
                int in = i + r + 1, out = i - r;
                sum += p[(in >= len ? len - 1 : in) * step] - p[(out < 0 ? 0 : out) * step];
            }
            for (int i = 0; i < len; i++) {
                p[i * step] = t[i];
            }
        }
    }
    free(t);
    for (int i = 0; k->noise && i < w * h; i++) {
        int v = g[i] + (int)(q_rnd() % (uint32_t)(2 * k->noise + 1)) - k->noise;
        g[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}
