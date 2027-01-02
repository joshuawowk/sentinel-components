#include <math.h>
#include "tone.h"

#define PI_F 3.14159265f

void tone_fill(int16_t *lr, size_t frames, int64_t at, size_t len, uint32_t hz, uint32_t rate)
{
    size_t ramp = (size_t)rate * TONE_RAMP_MS / 1000;
    if (ramp > len / 2) {
        ramp = len / 2;
    }
    for (size_t i = 0; i < frames; i++) {
        int64_t k = at + (int64_t)i;
        int16_t v = 0;
        if (k >= 0 && k < (int64_t)len) {
            /* the phase in whole numbers: no drift however long the tone is */
            uint32_t ph = (uint32_t)(((uint64_t)k * hz) % rate);
            size_t edge = (size_t)k < len - 1 - (size_t)k ? (size_t)k : len - 1 - (size_t)k;    /* from the nearer end */
            float env = edge < ramp ? 0.5f - 0.5f * cosf(PI_F * (float)edge / (float)ramp) : 1.0f;
            v = (int16_t)lrintf(env * TONE_PEAK * sinf(2.0f * PI_F * (float)ph / (float)rate));
        }
        lr[2 * i] = v;
        lr[2 * i + 1] = 0;
    }
}
