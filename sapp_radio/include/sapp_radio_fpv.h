/*
 * sapp_radio_fpv: typed calls for the C5's FPV video mode, on top of sapp_radio.h. The C5 receives
 * an ESP32 camera FPV air unit (hx-esp32-cam-fpv raw broadcast) and sends its video on as JPEG
 * frames, part by part; it transmits nothing. Messages and structs: shared/srp_msg.h and
 * shared/srp_fpv.h; the air unit's statistics decoder (fpv_airstats_get) and resolution names:
 * shared/fpv_air.h.
 *
 *   radio_set_mode(SRP_MODE_FPV);
 *   radio_on_event(my_event, NULL);                 // my_event() passes events on:
 *                                                   //   if (radio_fpv_handle_event(f)) return;
 *   radio_fpv_on_part(my_part, NULL);               // feed parts to an srp_fpv_asm_t
 *   radio_fpv_on_air(my_air, NULL);
 *   radio_fpv_config(7, SRP_FPV_F_VIDEO | SRP_FPV_F_AIR, 0, 0, NULL);
 *
 * Every call returns SRP_OK (0), an srp_err_t from the C5 (positive: SRP_ERR_MODE when the mode
 * is not running, SRP_ERR_BUSY while a channel search runs, SRP_ERR_UNKNOWN when the C5 firmware
 * was built without the mode; radio_err_text() has its reason), or a failure on this side
 * (negative, SRP_E_*).
 *
 * Events arrive through radio_on_event(), which the app owns: call radio_fpv_handle_event() from
 * it, first. Like every event they run on the link task with the link held: keep the callbacks
 * short (copy the part into the assembler and return), and make no radio calls from them. The
 * part a callback gets is valid only during the call.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "fpv_air.h"
#include "sapp_radio.h"
#include "srp_fpv.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Channel (srp_fpv_channel_ok()), flags SRP_FPV_F_*, air unit ID (0 any), max frames/s sent on
 * (0 no cap). *applied (may be NULL) gets what the C5 uses, the locked air unit ID included. */
int radio_fpv_config(uint8_t channel, uint8_t flags, uint16_t air_id, uint8_t max_fps, srp_fpv_config_t *applied);
int radio_fpv_stat(srp_fpv_stat_t *out);
/* Start a channel search of `bands` (1 2.4 GHz, 2 5 GHz, 3 both), dwell_ms per channel (0: 250).
 * *channels (may be NULL) gets how many channels it visits; the result comes to the scan callback. */
int radio_fpv_scan(uint8_t bands, uint16_t dwell_ms, uint8_t *channels);

typedef void (*radio_fpv_part_cb_t)(void *ctx, const srp_fpv_part_t *part);
typedef void (*radio_fpv_air_cb_t)(void *ctx, const srp_fpv_air_t *air);
typedef void (*radio_fpv_scan_cb_t)(void *ctx, const srp_fpv_found_t *found, size_t n);
/* NULL cb: drop those events. */
void radio_fpv_on_part(radio_fpv_part_cb_t cb, void *ctx);
void radio_fpv_on_air(radio_fpv_air_cb_t cb, void *ctx);
void radio_fpv_on_scan(radio_fpv_scan_cb_t cb, void *ctx);

/* For the app's radio_on_event callback: decodes an FPV event, calls the callback set for it, and
 * returns true. False: not one of these. */
bool radio_fpv_handle_event(const srp_frame_t *f);

#ifdef __cplusplus
}
#endif
