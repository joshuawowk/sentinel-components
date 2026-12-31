/* usbser_desc.h */
#include "usbser_desc.h"

int usbser_acm_interface(const uint8_t *cfg, size_t len)
{
    size_t at = 0;
    while (at + 2 <= len && cfg[at] >= 2 && at + cfg[at] <= len) {
        const uint8_t *d = cfg + at;
        /* interface descriptor: number [2], class [5], subclass [6], protocol [7] */
        if (d[1] == 0x04 && d[0] >= 9 && d[5] == 0x02 && d[6] == 0x02 && d[7] != 0xFF) {
            return d[2];
        }
        at += d[0];
    }
    return -1;
}
