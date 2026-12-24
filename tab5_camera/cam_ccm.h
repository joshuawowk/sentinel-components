/*
 * A color matrix the ISP can take (cam_fix.c). Plain C for the host test.
 */
#pragma once
#include <math.h>

/*
 * Scale the whole matrix so that no element is beyond +-limit; the scale (1: nothing to do). All of it, not the one
 * element: each row times the raw white of the light adds up to 1, so with a common factor white stays white and only
 * gets darker. Cutting blue-to-blue alone takes the blue out of white.
 */
static inline float cam_ccm_fit(float m[3][3], float limit)
{
    float max = 0;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            max = fmaxf(max, fabsf(m[i][j]));
        }
    }
    if (!(max > limit)) {
        return 1;
    }
    float s = limit / max;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            m[i][j] *= s;
        }
    }
    return s;
}
