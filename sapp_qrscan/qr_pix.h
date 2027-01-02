#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Every second pixel of every second row of a w x h picture (rows `stride` pixels apart) into out, w / 2 pixels a row; mirrored
 * left to right, as a person expects of a camera on the screen's side. */
void qr_pix_half(const uint16_t *px, int w, int h, int stride, uint16_t *out, bool mirror);
