/* The baud rates a session tries (start 115200, then faster if the bridge allows), no ESP-IDF dependency. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BAUD_SYNC 115200u

/* A "baud" setting made safe: 460800 or 921600, else 115200. */
uint32_t baud_normalize(int32_t setting);
/* The rates to try in turn for a session, fastest wanted first, always ending at 115200; the
 * target is reached at 115200 each time and the rate changed after that. A chip's own USB port
 * (vid 0x303A) has no baud rate: just {115200}. Returns how many (1 to 3). */
int baud_plan(uint16_t vid, uint32_t wanted, uint32_t out[3]);

#ifdef __cplusplus
}
#endif
