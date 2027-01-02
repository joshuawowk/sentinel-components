/* The samples of audio_tone() (tab5_audio/tone.c). */
#include <stdlib.h>
#include <string.h>
#include "t.h"
#include "tone.h"

#define RATE 48000

/* One tone with `pad` frames of silence on each side. */
static void check_tone(uint32_t hz, size_t len, uint32_t rate)
{
    const size_t pad = 100, n = len + 2 * pad;
    int16_t *lr = malloc(n * 2 * sizeof(int16_t)), *parts = malloc(n * 2 * sizeof(int16_t));
    tone_fill(lr, n, -(int64_t)pad, len, hz, rate);

    int right = 0, outside = 0, peak = 0, step = 0, cross = 0, sign = 0;
    for (size_t i = 0; i < n; i++) {
        int v = lr[2 * i];
        right |= lr[2 * i + 1];
        if (i < pad || i >= pad + len) {
            outside |= v;
        }
        if (abs(v) > peak) {
            peak = abs(v);
        }
        if (i && abs(v - lr[2 * (i - 1)]) > step) {
            step = abs(v - lr[2 * (i - 1)]);
        }
        if (v) {
            cross += sign && (v > 0) != (sign > 0);
            sign = v > 0 ? 1 : -1;
        }
    }
    CHECK(!right && !outside);
    CHECK(peak <= TONE_PEAK);
    CHECK(!len || (lr[2 * pad] == 0 && lr[2 * (pad + len - 1)] == 0));     /* starts and ends at zero */
    /* No jump: never more than the sine's own slope and the fade's. */
    size_t ramp = rate * TONE_RAMP_MS / 1000;
    if (ramp > len / 2) {
        ramp = len / 2;
    }
    CHECK(!ramp || step <= (int)(TONE_PEAK * 6.2832 * hz / rate + TONE_PEAK * 1.5708 / ramp) + 2);
    if (len >= 4 * ramp && ramp) {
        int want = (int)(2.0 * hz * len / rate);            /* the pitch: two sign changes a period */
        CHECK(cross >= want - 3 && cross <= want + 1);
        CHECK(peak > TONE_PEAK * 9 / 10);
    }
    /* In pieces of any size it is the same tone. */
    for (size_t at = 0, k; at < n; at += k) {
        k = n - at < 37 ? n - at : 37;
        tone_fill(parts + 2 * at, k, (int64_t)at - (int64_t)pad, len, hz, rate);
    }
    CHECK(!memcmp(lr, parts, n * 2 * sizeof(int16_t)));
    free(lr);
    free(parts);
}

int main(void)
{
    check_tone(880, RATE * 180 / 1000, RATE);
    check_tone(1760, RATE * 150 / 1000, RATE);
    check_tone(1000, RATE * 5, RATE);
    check_tone(20, RATE / 2, RATE);
    check_tone(1000, 800, 8000);
    check_tone(1000, 48, RATE);             /* shorter than two fades */
    check_tone(1000, 1, RATE);
    check_tone(1000, 0, RATE);

    /* The fade: quiet at the start, full after it. */
    int16_t lr[2 * 480];
    tone_fill(lr, 480, 0, 4800, 1000, RATE);
    int early = 0, late = 0;
    for (int i = 0; i < 48; i++) {
        early = abs(lr[2 * i]) > early ? abs(lr[2 * i]) : early;
        late = abs(lr[2 * (400 + i)]) > late ? abs(lr[2 * (400 + i)]) : late;
    }
    CHECK(early < TONE_PEAK / 20 && late > TONE_PEAK * 9 / 10);
    return DONE();
}
