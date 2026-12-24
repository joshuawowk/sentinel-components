/* The color matrix limit (tab5_camera/cam_ccm.h) on SC202CS's own warm-light matrices: white stays white. */
#include <math.h>
#include <stdbool.h>
#include <string.h>
#include "t.h"
#include "../../tab5_camera/cam_ccm.h"

/* esp_cam_sensor, sc202cs_default.json, at 2292 K */
static const float M2292[3][3] = {{2.3384f, -0.0453f, -1.2931f}, {-0.7008f, 2.0795f, -0.3787f}, {-0.7768f, -2.7677f, 4.5445f}};
#define LIMIT   (4 - 1.0f / 1024)       /* 2 integer and 10 fraction bits */

static bool near(float a, float b)
{
    return fabsf(a - b) < 0.002f;
}

/* As esp_video: the white balance gains go into the columns. Then a white of the light through the result. */
static float fit(float gr, float gb, float out[3])
{
    float p[3][3];
    for (int i = 0; i < 3; i++) {
        p[i][0] = M2292[i][0] * gr;
        p[i][1] = M2292[i][1];
        p[i][2] = M2292[i][2] * gb;
    }
    float s = cam_ccm_fit(p, LIMIT);
    for (int i = 0; i < 3; i++) {
        out[i] = p[i][0] / gr + p[i][1] + p[i][2] / gb;
        for (int j = 0; j < 3; j++) {
            CHECK(fabsf(p[i][j]) <= LIMIT + 1e-5f);
        }
    }
    return s;
}

int main(void)
{
    float w[3];
    float s = fit(1.1f, 2.0f, w);
    CHECK(near(s, LIMIT / (4.5445f * 2)));
    CHECK(near(w[0], s) && near(w[1], s) && near(w[2], s));
    /* no blue gain: still 4.54, beyond the limit on its own */
    s = fit(1, 1, w);
    CHECK(near(s, LIMIT / 4.5445f));
    CHECK(near(w[0], w[1]) && near(w[1], w[2]));

    /* What fits stays as it is, to the bit; so does a matrix with a negative element at the limit. */
    float a[3][3] = {{2, -1, 0}, {-LIMIT, 1, 0}, {0, 0, LIMIT}}, b[3][3];
    memcpy(b, a, sizeof(a));
    CHECK(cam_ccm_fit(a, LIMIT) == 1 && !memcmp(a, b, sizeof(a)));
    /* A negative one counts too. */
    a[1][0] = -8;
    CHECK(near(cam_ccm_fit(a, LIMIT), LIMIT / 8) && near(a[1][0], -LIMIT) && near(a[0][0], LIMIT / 4));
    return DONE();
}
