/*
 * sapp_radio_154: typed calls for the C5's raw IEEE 802.15.4 mode, on top of sapp_radio.h.
 * The messages and structs are in shared/srp_msg.h and shared/srp_154.h.
 *
 *   radio_set_mode(SRP_MODE_802154);
 *   radio_on_event(my_event, NULL);                 // my_event() passes events on:
 *                                                   //   if (radio_154_handle_event(f)) return;
 *   radio_154_on_frame(my_frame, NULL);
 *   srp_154_config_t want = {.channel = 15, .tx_dbm = 0, .pan_id = 0xFFFF, .short_addr = 0xFFFF}, got;
 *   radio_154_config(&want, &got);                  // got.tx_dbm is what the C5 will use
 *   radio_154_rx(true);                             // frames now arrive in my_frame()
 *
 * Every call returns SRP_OK (0), an srp_err_t from the C5 (positive: SRP_ERR_MODE when the mode
 * is not running, SRP_ERR_DENIED for a send with no region set; radio_err_text() has its reason),
 * or a failure on this side (negative, SRP_E_*). An argument these calls can see is wrong is
 * answered with SRP_ERR_BAD_PAYLOAD without sending anything (radio_err_text() then says
 * "not sent", not an old C5 reason).
 *
 * Events arrive through radio_on_event(), which an app already owns for its own purposes: call
 * radio_154_handle_event() from it, first. Like every event it runs on the link task with the
 * link held: keep the callbacks short (copy what you need and return), and make no radio calls
 * from them (they return SRP_E_BUSY). The frame or scan a callback gets is valid only during
 * the call; srp_154_frame_t.psdu points into the link's buffer.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sapp_radio.h"
#include "srp_154.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Set the channel (11-26), transmit power and flags; `applied` (may be NULL) gets what the C5
 * will use: the power is capped for the region, the flags reduced to what the radio can do.
 * Takes effect at once, also while receiving. */
int radio_154_config(const srp_154_config_t *want, srp_154_config_t *applied);

/* Start or stop capturing on the configured channel. Frames come to radio_154_on_frame(). */
int radio_154_rx(bool on);

/* Start an energy scan of the channels in mask (bit n = channel n, 11-26), dwell_ms (1-1000)
 * on each. Returns at once; the result comes to radio_154_on_ed() as one event when the scan is
 * done (SRP_ERR_BUSY while another runs). The capture pauses meanwhile. */
int radio_154_ed_scan(uint32_t mask, uint16_t dwell_ms);

/* Send one MAC frame on the configured channel, len 3-125 bytes, without its FCS (the radio adds
 * it). cca: listen first and give up if the channel is busy. Needs a region (US/Canada or
 * Licensed Laboratory). *result (may be NULL) gets what the radio did: SRP_154_TX_OK, ... */
int radio_154_tx(const uint8_t *frame, size_t len, bool cca, srp_154_tx_result_t *result);

int radio_154_stats(srp_154_stats_t *out);

typedef void (*radio_154_frame_cb_t)(void *ctx, const srp_154_frame_t *f);
typedef void (*radio_154_ed_cb_t)(void *ctx, const srp_154_ed_t *e);
/* NULL cb: drop those events. */
void radio_154_on_frame(radio_154_frame_cb_t cb, void *ctx);
void radio_154_on_ed(radio_154_ed_cb_t cb, void *ctx);

/* For the app's radio_on_event callback: decodes a 154_RX or 154_ED_SCAN event, calls the
 * callback set for it, and returns true. False: not one of these, the app handles it. */
bool radio_154_handle_event(const srp_frame_t *f);

#ifdef __cplusplus
}
#endif
