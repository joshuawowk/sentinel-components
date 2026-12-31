/* Waiting until the answer to a return or a start has arrived, before the app leaves (leave_wait.c). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* At most this long: a client that is gone, or a link that stands still for longer, does not keep the app. */
#define LW_LIMIT_MS 4000

/* Until everything sent on the TCP connection between these two ports has been confirmed by the other side, or the connection is
 * gone: true; false after LW_LIMIT_MS. What a client does with the connection afterwards does not matter. A port of 0 (not known): a
 * fixed 600 ms, and false. For a task of its own that may block, one at a time. */
bool lw_wait(uint16_t here, uint16_t peer);
