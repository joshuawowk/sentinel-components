/*
 * sapp_radio, Wi-Fi mode: typed calls and events on top of radio_call() (sapp_radio.h). The
 * messages are in shared/srp_msg.h and shared/srp_wifi.h.
 *
 * The C5 must be in Wi-Fi mode first: radio_set_mode(SRP_MODE_WIFI). Every call returns SRP_OK,
 * a positive srp_err_t (from the C5, or SRP_ERR_BAD_PAYLOAD for an argument refused before sending;
 * radio_err_text() has its reason), or a negative SRP_E_* code,
 * like radio_call(). A reply too short to decode is SRP_E_REPLY. Calls wait 500 ms for the reply,
 * radio_wifi_send() 200 ms.
 *
 *   radio_wifi_on_state(on_state, NULL);
 *   radio_on_event(my_event, NULL);          // my_event() calls radio_wifi_handle_event(f)
 *   srp_wifi_connect_t c = {...};
 *   radio_wifi_connect(&c);                  // returns at once; progress arrives as state events
 *
 * Events: the app owns radio_on_event(), so it calls radio_wifi_handle_event() from there. The
 * callbacks it then runs are on the link task with the link held, like any radio event: keep them
 * short (copy and signal a task), and make no radio calls from them (they return SRP_E_BUSY).
 * Pointers a callback receives, and the CSI samples, are valid only during the callback. Set the
 * callbacks before the C5 can send the events; they are plain pointers, not locked.
 *
 * Bridge mode as a network interface: sapp_radio_wifi_netif.h. Once started, it takes state and
 * data events from radio_wifi_handle_event() before the callbacks below, which still fire.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "srp.h"
#include "srp_msg.h"
#include "srp_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Transmit power limit and power save. max_tx_dbm 2-20, or 0 for the C5's own cap (15 dBm in
 * US/Canada); the C5 may apply less. applied (may be NULL) gets what it applied and the country
 * code in use. */
int radio_wifi_config(int8_t max_tx_dbm, bool power_save, srp_wifi_config_t *applied);

/* Start a scan; the result arrives as a scan event. SRP_ERR_BUSY while one runs. */
int radio_wifi_scan(const srp_wifi_scan_req_t *req);
/* One page of the last scan's networks: up to max (0: as many as fit) records from offset, at
 * most cap into out. *total is the number the C5 holds, *n how many came back. Uses about 2 KB
 * of stack. */
int radio_wifi_scan_get(uint16_t offset, uint8_t max, srp_wifi_ap_t *out, size_t cap, uint16_t *total,
                        size_t *n);

/* Join a network; returns once the C5 has taken the request. */
int radio_wifi_connect(const srp_wifi_connect_t *req);
int radio_wifi_disconnect(void);
int radio_wifi_state(srp_wifi_status_t *out);

/* Bridge mode: one Ethernet II frame, 14-1514 bytes, no FCS, to the network. SRP_ERR_BUSY when the
 * C5 could not queue it; try again shortly. */
int radio_wifi_send(const uint8_t *frame, size_t len);

/* Measure the distance to an access point (FTM); the result arrives as an FTM event. */
int radio_wifi_ftm(const srp_wifi_ftm_req_t *req);
/* CSI on or off (req->on). Samples arrive as CSI events. */
int radio_wifi_csi(const srp_wifi_csi_req_t *req);
/* Local mode: start, replace or (interval_ms 0) stop a ping; each probe arrives as a ping event. */
int radio_wifi_ping(const srp_wifi_ping_req_t *req);

typedef void (*radio_wifi_scan_cb_t)(void *ctx, const srp_wifi_scan_done_t *done);
typedef void (*radio_wifi_state_cb_t)(void *ctx, const srp_wifi_status_t *st);
typedef void (*radio_wifi_data_cb_t)(void *ctx, const uint8_t *frame, size_t len);
typedef void (*radio_wifi_ftm_cb_t)(void *ctx, const srp_wifi_ftm_t *ftm);
typedef void (*radio_wifi_csi_cb_t)(void *ctx, const srp_wifi_csi_t *csi);
typedef void (*radio_wifi_ping_cb_t)(void *ctx, const srp_wifi_ping_t *probe);

/* NULL removes a callback. */
void radio_wifi_on_scan_done(radio_wifi_scan_cb_t cb, void *ctx);
void radio_wifi_on_state(radio_wifi_state_cb_t cb, void *ctx);
void radio_wifi_on_data(radio_wifi_data_cb_t cb, void *ctx);
void radio_wifi_on_ftm(radio_wifi_ftm_cb_t cb, void *ctx);
void radio_wifi_on_csi(radio_wifi_csi_cb_t cb, void *ctx);
void radio_wifi_on_ping(radio_wifi_ping_cb_t cb, void *ctx);

/* Call from the app's radio_on_event callback. True when f is a Wi-Fi event (an event of type
 * 0x20-0x29): it was decoded and given to the matching callback, if one is set. False for
 * anything else, which the app handles itself. */
bool radio_wifi_handle_event(const srp_frame_t *f);

#ifdef __cplusplus
}
#endif
