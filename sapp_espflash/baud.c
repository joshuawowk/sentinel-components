/* Baud plan, see baud.h. */
#include "baud.h"
#include "resetseq.h"

uint32_t baud_normalize(int32_t setting)
{
    return setting == 460800 || setting == 921600 ? (uint32_t)setting : BAUD_SYNC;
}

int baud_plan(uint16_t vid, uint32_t wanted, uint32_t out[3])
{
    int n = 0;
    if (!rs_is_native_usb(vid)) {
        if (wanted >= 921600) {
            out[n++] = 921600;
        }
        if (wanted >= 460800) {
            out[n++] = 460800;
        }
    }
    out[n++] = BAUD_SYNC;
    return n;
}
