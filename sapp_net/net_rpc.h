/* Questions to the ESP32-C6, one at a time (net_rpc.c). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The app leaves: from now on only the calling task may ask the C6, everybody else's questions fail at once. Waits up to ms
 * for the question that is under way. False: the C6 is still busy, ask it nothing. */
bool net_rpc_last(uint32_t ms);
/* A question has been under way for more than 0.15 s: a scan, or the C6 does not answer. */
bool net_rpc_busy(void);
