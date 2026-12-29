#include "vid_geom.h"

int vid_rect_minus(const vid_rect_t *a, const vid_rect_t *hole, vid_rect_t out[4])
{
    vid_rect_t i = {
        a->x1 > hole->x1 ? a->x1 : hole->x1,
        a->y1 > hole->y1 ? a->y1 : hole->y1,
        a->x2 < hole->x2 ? a->x2 : hole->x2,
        a->y2 < hole->y2 ? a->y2 : hole->y2,
    };
    if (i.x1 > i.x2 || i.y1 > i.y2) {
        out[0] = *a;
        return 1;
    }
    int n = 0;
    if (a->y1 < i.y1) {
        out[n++] = (vid_rect_t){a->x1, a->y1, a->x2, i.y1 - 1};
    }
    if (a->y2 > i.y2) {
        out[n++] = (vid_rect_t){a->x1, i.y2 + 1, a->x2, a->y2};
    }
    if (a->x1 < i.x1) {
        out[n++] = (vid_rect_t){a->x1, i.y1, i.x1 - 1, i.y2};
    }
    if (a->x2 > i.x2) {
        out[n++] = (vid_rect_t){i.x2 + 1, i.y1, a->x2, i.y2};
    }
    return n;
}

#define FIFO_BITS 1536

/* One reading of the DIG-734 rule: w_out output columns from in_h input rows, macro blocks of mb rows. */
static bool unit_ok(int64_t w_out, int64_t in_h, int64_t k, int64_t mb)
{
    if (w_out < 1) {
        return false;
    }
    int64_t w_left = w_out % 64 ? w_out % 64 : 64;
    int64_t h_in_left = in_h % mb ? in_h % mb : mb;
    int64_t h_left = h_in_left * k / 16;
    bool several = w_out > 64 || in_h > mb;
    return !several || w_left * h_left * 16 > 2 * FIFO_BITS;
}

bool vid_ppa_safe(int32_t in_w, int32_t in_h, int32_t k)
{
    if (in_w < 1 || in_h < 1 || k < 1 || k > VID_K_MAX) {
        return false;
    }
    for (int64_t mb = 16; mb <= 32; mb *= 2) {
        if (!unit_ok((int64_t)in_w * k / 16, in_h, k, mb) || !unit_ok((int64_t)in_h * k / 16, in_w, k, mb)) {
            return false;
        }
    }
    return true;
}

#define TRIM_MAX 32         /* pixels a side of the block may lose to dodge DIG-734 */

bool vid_fit(int32_t x, int32_t y, int32_t w, int32_t h, int32_t win_w, int32_t win_h, unsigned flags,
             vid_fit_t *out)
{
    bool even = flags & VID_FIT_EVEN;
    if (even) {
        if (x & 1) {
            x++;
            w--;
        }
        if (y & 1) {
            y++;
            h--;
        }
        w &= ~1;
        h &= ~1;
    }
    if (x < 0 || y < 0 || w < 1 || h < 1 || win_w < 1 || win_h < 1) {
        return false;
    }
    int64_t kx, ky, k;
    if (flags & VID_FIT_FILL) {
        kx = ((int64_t)win_w * 16 + w - 1) / w;
        ky = ((int64_t)win_h * 16 + h - 1) / h;
        k = kx > ky ? kx : ky;
    } else {
        kx = (int64_t)win_w * 16 / w;
        ky = (int64_t)win_h * 16 / h;
        k = kx < ky ? kx : ky;
    }
    if (k < 1) {
        return false;
    }
    if (k > VID_K_MAX) {
        k = VID_K_MAX;
    }
    /* The part of the block that fits at that scale: all of it unless filling. */
    int64_t cw = (int64_t)win_w * 16 / k, ch = (int64_t)win_h * 16 / k;
    cw = cw < w ? cw : w;
    ch = ch < h ? ch : h;
    if (even) {
        cw &= ~1;
        ch &= ~1;
    }
    int step = even ? 2 : 1;
    for (int total = 0; total <= 2 * TRIM_MAX; total += step) {
        for (int dh = 0; dh <= total; dh += step) {
            int dw = total - dh;
            if (dw > TRIM_MAX || dh > TRIM_MAX) {
                continue;
            }
            int64_t bw = cw - dw, bh = ch - dh;
            if (bw < step || bh < step || bw * k / 16 < 1 || bh * k / 16 < 1 || !vid_ppa_safe((int32_t)bw, (int32_t)bh, (int32_t)k)) {
                continue;
            }
            int64_t bx = x + (w - bw) / 2, by = y + (h - bh) / 2;
            if (even) {
                bx &= ~1;
                by &= ~1;
            }
            out->k = (int32_t)k;
            out->in_x = (int32_t)bx;
            out->in_y = (int32_t)by;
            out->in_w = (int32_t)bw;
            out->in_h = (int32_t)bh;
            out->out_w = (int32_t)(bw * k / 16);
            out->out_h = (int32_t)(bh * k / 16);
            out->out_x = (win_w - out->out_w) / 2;
            out->out_y = (win_h - out->out_h) / 2;
            return true;
        }
    }
    return false;
}

bool vid_crop_top(vid_fit_t *f, int32_t top, unsigned flags)
{
    if (f->out_y >= top) {
        return true;
    }
    int step = (flags & VID_FIT_EVEN) ? 2 : 1;
    int64_t k = f->k, bottom = (int64_t)f->out_y + f->out_h;     /* the row below the picture stays */
    int64_t c = (((int64_t)top - f->out_y) * 16 + k - 1) / k;    /* input rows that cover the rows above top */
    c = (c + step - 1) / step * step;
    for (int64_t extra = 0; extra <= TRIM_MAX; extra += step) {
        int64_t bh = f->in_h - c - extra;
        if (bh < step || bh * k / 16 < 1) {
            return false;
        }
        if (!vid_ppa_safe(f->in_w, (int32_t)bh, (int32_t)k)) {
            continue;
        }
        int64_t oh = bh * k / 16;
        f->in_y += (int32_t)(c + extra);
        f->in_h = (int32_t)bh;
        f->out_h = (int32_t)oh;
        f->out_y = (int32_t)(bottom - oh);
        return true;
    }
    return false;
}
