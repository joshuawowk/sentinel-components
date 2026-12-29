/*
 * sapp_radio_wifi_promisc: typed calls for the C5's receive-only Wi-Fi capture (promiscuous/
 * monitor) mode, on top of sapp_radio.h. The C5 captures raw 802.11 frames on one channel (or
 * hops channels) and sends each to the Tab5; the 802.11 decoding is the app's. The messages and
 * structs are in shared/srp_msg.h and shared/srp_wifi_promisc.h.
 *
 *   radio_set_mode(SRP_MODE_WIFI_PROMISC);
 *   radio_on_event(my_event, NULL);                 // my_event() passes events on:
 *                                                   //   if (radio_wifi_promisc_handle_event(f)) return;
 *   radio_wifi_promisc_on_frame(my_frame, NULL);
 *   srp_wifi_promisc_config_t want = {.channel = 6}, got;
 *   radio_wifi_promisc_config(&want, &got);         // frames now arrive in my_frame()
 *
 * Every call returns SRP_OK (0), an srp_err_t from the C5 (positive: SRP_ERR_MODE when the mode
 * is not running; radio_err_text() has its reason), or a failure on this side (negative, SRP_E_*).
 * An argument these calls can see is wrong is answered with SRP_ERR_BAD_PAYLOAD without sending
 * anything (radio_err_text() then says "not sent").
 *
 * Events arrive through radio_on_event(), which an app already owns for its own purposes: call
 * radio_wifi_promisc_handle_event() from it, first. Like every event it runs on the link task
 * with the link held: keep the callback short (copy what you need and return), and make no radio
 * calls from it (they return SRP_E_BUSY). The frame a callback gets is valid only during the
 * call; srp_wifi_promisc_rx_t.bytes points into the link's buffer.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sapp_radio.h"
#include "srp_wifi_promisc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Set the channel, band, receive filter, snaplen and channel-hopping (srp_wifi_promisc_config_t).
 * `applied` (may be NULL) gets what the C5 used: the snaplen capped, the filter reduced to the
 * bits the radio honours. Takes effect at once. */
int radio_wifi_promisc_config(const srp_wifi_promisc_config_t *want, srp_wifi_promisc_config_t *applied);

int radio_wifi_promisc_stats(srp_wifi_promisc_stats_t *out);

typedef void (*radio_wifi_promisc_frame_cb_t)(void *ctx, const srp_wifi_promisc_rx_t *f);
/* NULL cb: drop those events. */
void radio_wifi_promisc_on_frame(radio_wifi_promisc_frame_cb_t cb, void *ctx);

/* For the app's radio_on_event callback: decodes a PROMISC_RX event, calls the frame callback,
 * and returns true. False: not this event, the app handles it. */
bool radio_wifi_promisc_handle_event(const srp_frame_t *f);

#ifdef __cplusplus
}
#endif
