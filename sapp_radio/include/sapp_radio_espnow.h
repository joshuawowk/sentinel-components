/*
 * sapp_radio_espnow: typed calls for the C5's ESP-NOW mode, on top of sapp_radio.h. A generic
 * pipe for raw ESP-NOW frames: the C5 keeps no keys and does no crypto, so whatever talks to the
 * peers encrypts and checks the payloads itself. The messages and structs are in shared/srp_msg.h
 * and shared/srp_espnow.h.
 *
 *   radio_set_mode(SRP_MODE_ESPNOW);
 *   radio_on_event(my_event, NULL);                 // my_event() passes events on:
 *                                                   //   if (radio_espnow_handle_event(f)) return;
 *   radio_espnow_on_rx(my_rx, NULL);
 *   radio_espnow_on_sent(my_sent, NULL);
 *   radio_espnow_config(6, 0, NULL, 0);             // channel 6, every frame
 *   uint16_t id;
 *   radio_espnow_send(mac, payload, len, &id);      // the result comes to my_sent() with this ID
 *
 * Every call returns SRP_OK (0), an srp_err_t from the C5 (positive: SRP_ERR_MODE when the mode
 * is not running, SRP_ERR_DENIED for a channel the region does not allow, SRP_ERR_BUSY when too
 * many sends wait; radio_err_text() has its reason), or a failure on this side (negative,
 * SRP_E_*). An argument these calls can see is wrong is answered with SRP_ERR_BAD_PAYLOAD without
 * sending anything (radio_err_text() then says "not sent").
 *
 * Events arrive through radio_on_event(), which an app already owns for its own purposes: call
 * radio_espnow_handle_event() from it, first. Like every event it runs on the link task with the
 * link held: keep the callbacks short (copy what you need and return), and make no radio calls
 * from them (they return SRP_E_BUSY). The frame a callback gets is valid only during the call;
 * srp_espnow_rx_t.data points into the link's buffer. Set the callbacks before the C5 can send
 * the events; they are plain pointers, not locked.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sapp_radio.h"
#include "srp_espnow.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Set the channel (US/Canada: 2.4 GHz 1-11, 5 GHz 36, 40, 44, 48, 149, 153, 157, 161, 165) and
 * the receive filter. flags: SRP_ESPNOW_CFG_FILTER delivers only frames whose payload starts with
 * the filter (0-8 bytes); other bits must be 0. filter may be NULL when filter_len is 0. Takes
 * effect at once. The mode starts on channel 1 with no filter. */
int radio_espnow_config(uint8_t channel, uint8_t flags, const uint8_t *filter, uint8_t filter_len);

/* Send one frame of 1-250 bytes to mac (ff:ff:ff:ff:ff:ff: everyone on the channel). *send_id
 * (may be NULL) gets the ID that the send-status event will carry. Returns once the C5 has
 * queued the frame, not when it has been sent. Needs a region (US/Canada or Licensed Laboratory). */
int radio_espnow_send(const uint8_t mac[SRP_ESPNOW_MAC_LEN], const uint8_t *data, size_t len, uint16_t *send_id);

int radio_espnow_stat(srp_espnow_stat_t *out);

typedef void (*radio_espnow_rx_cb_t)(void *ctx, const srp_espnow_rx_t *rx);
typedef void (*radio_espnow_sent_cb_t)(void *ctx, const srp_espnow_sent_t *sent);
/* NULL cb: drop those events. */
void radio_espnow_on_rx(radio_espnow_rx_cb_t cb, void *ctx);
void radio_espnow_on_sent(radio_espnow_sent_cb_t cb, void *ctx);

/* For the app's radio_on_event callback: decodes an ESPNOW_RX or ESPNOW_SEND event, calls the
 * callback set for it, and returns true. False: not one of these, the app handles it. */
bool radio_espnow_handle_event(const srp_frame_t *f);

#ifdef __cplusplus
}
#endif
