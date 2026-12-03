/* Boot output filter, see monfilter.h. */
#include "monfilter.h"

void monfilter_init(monfilter_t *f)
{
    f->state = 0;
}

size_t monfilter_feed(monfilter_t *f, const uint8_t *in, size_t n, char *out, size_t cap)
{
    size_t k = 0;
    for (size_t i = 0; i < n && k < cap; i++) {
        uint8_t c = in[i];
        if (f->state == 1) {
            f->state = c == '[' ? 2 : 0;    /* ESC [ starts a sequence; ESC and one more byte otherwise */
            continue;
        }
        if (f->state == 2) {
            if (c >= 0x40 && c <= 0x7E) {   /* the final byte of the sequence */
                f->state = 0;
            }
            continue;
        }
        if (c == 0x1B) {
            f->state = 1;
        } else if (c == '\n' || c == '\t') {
            out[k++] = (char)c;
        } else if (c == '\r' || c < 0x20 || c == 0x7F) {
            continue;
        } else if (c >= 0x80) {
            out[k++] = '?';
        } else {
            out[k++] = (char)c;
        }
    }
    return k;
}
