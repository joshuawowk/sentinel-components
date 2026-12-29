/*
 * App handoff: start another app through Sentinel's launcher with a short argument, and read
 * the argument this app was started with ("open KVM on 10.0.0.5", "open the Serial console on
 * /dev/ttyACM0"). Needs Sentinel Bootloader v0.1.14 or later; the format is in
 * shared/sn_handoff.h.
 *
 * The launcher shows the app it is about to start for 3 seconds; touching the screen (or any
 * key) stays in the launcher instead. An app it cannot find on flash or in the SD library is
 * named in a message there.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SAPP_HANDOFF_MAX 127    /* longest app name or argument, in bytes */

/* True when the launcher that started this app takes handoffs (its partition table lists the
 * mailbox). An app can hide its "Open in ..." actions when it does not. */
bool sapp_handoff_available(void);

/*
 * Ask the launcher to start `app` with `arg`, then return to it (runs the sapp_on_exit
 * functions). `app` is the other app's ESP-IDF project name ("sentinel-kvm") or the name the
 * launcher shows for it; `arg` may be NULL. Returns only when it did not start to leave:
 * ESP_ERR_INVALID_ARG for an empty name or a value over SAPP_HANDOFF_MAX bytes,
 * ESP_ERR_NOT_SUPPORTED when sapp_handoff_available() is false, ESP_ERR_NO_MEM. When the mailbox
 * cannot be written the app returns to the launcher without the request, with an error in the log
 * (before v0.32.0: ESP_FAIL; the camera has stopped by then).
 */
esp_err_t sapp_handoff(const char *app, const char *arg);

/*
 * The handoff this app was started with: true with `arg` (and `from`, the project name of the
 * app that asked; either buffer may be NULL) filled, false when it was started some other way.
 * The same answer for the whole run; the launcher hands an argument over once.
 */
bool sapp_handoff_arg(char *arg, size_t arg_len, char *from, size_t from_len);

#ifdef __cplusplus
}
#endif
