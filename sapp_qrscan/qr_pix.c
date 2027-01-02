#include "qr_pix.h"

void qr_pix_half(const uint16_t *px, int w, int h, int stride, uint16_t *out, bool mirror)
{
    int ow = w / 2, oh = h / 2;
    for (int y = 0; y < oh; y++) {
        const uint16_t *in = px + (long)y * 2 * stride;
        uint16_t *o = out + (long)y * ow;
        if (mirror) {
            for (int x = 0; x < ow; x++) {
                o[ow - 1 - x] = in[x * 2];
            }
        } else {
            for (int x = 0; x < ow; x++) {
                o[x] = in[x * 2];
            }
        }
    }
}
