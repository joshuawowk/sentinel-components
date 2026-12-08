/*
 * sapp_radio_zigbee: typed calls for the C5's Zigbee mode, on top of sapp_radio.h. The C5 must run
 * the Zigbee image (firmware/c5_zigbee: hello's SRP_CAP_ZIGBEE, the launcher's image `sentinel-zigbee`).
 * The messages and structs are in shared/srp_msg.h and shared/srp_zigbee.h.
 *
 *   radio_set_mode(SRP_MODE_ZIGBEE);                // starts the stack; once per C5 start
 *   radio_on_event(my_event, NULL);                 // my_event() passes events on:
 *                                                   //   if (radio_zb_handle_event(f)) return;
 *   radio_zb_on_scan(my_scan, NULL);
 *   radio_zb_scan(SRP_ZB_SCAN_BEACON, SRP_ZB_CH_ALL, 0);   // the result comes to my_scan()
 *   srp_zb_state_t st;
 *   radio_zb_state(&st);
 *
 * Every call returns SRP_OK (0), an srp_err_t from the C5 (positive: SRP_ERR_MODE when the mode is not
 * running, SRP_ERR_BUSY while another scan or a table read holds the stack, SRP_ERR_UNSUPPORTED for
 * what the image does not do yet), or a failure on this side (negative, SRP_E_*). An argument these
 * calls can see is wrong is answered with SRP_ERR_BAD_PAYLOAD without sending anything.
 *
 * Leaving the mode restarts the C5 (the stack cannot be stopped): radio_set_mode(SRP_MODE_IDLE)
 * returns, the link drops, and the C5's hello event says it is back. Events arrive through
 * radio_on_event(), on the link task with the link held: keep the callbacks short, copy what you
 * need, and make no radio calls from them (they return SRP_E_BUSY). The payload a callback gets is
 * valid only during the call (srp_zb_scan_ev_t.rec points into the link's buffer).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sapp_radio.h"
#include "srp_zigbee.h"

#ifdef __cplusplus
extern "C" {
#endif

/* op: SRP_ZB_NET_*. channel_mask 0: all. The C5 sends nothing until this is called with op JOIN or FORM. */
int radio_zb_net(uint8_t op, uint32_t channel_mask, uint8_t flags, int8_t tx_dbm);
int radio_zb_state(srp_zb_state_t *out);
/* A page of the neighbour or route table: first entry, at most max records into rec (0..SRP_ZB_LIST_MAX).
 * *total is the table's size, *n the records returned. */
int radio_zb_nbr(uint16_t first, srp_zb_nbr_t *rec, uint8_t max, uint16_t *total, uint8_t *n);
int radio_zb_route(uint16_t first, srp_zb_route_t *rec, uint8_t max, uint16_t *total, uint8_t *n);
/* Live neighbour samples as events every interval_s (5-60) seconds; on = false stops them. */
int radio_zb_link(bool on, uint16_t interval_s);
/* kind: SRP_ZB_SCAN_ENERGY or SRP_ZB_SCAN_BEACON. dwell_ms 0: the default. Returns at once. */
int radio_zb_scan(uint8_t kind, uint32_t channel_mask, uint16_t dwell_ms);
int radio_zb_stats(srp_zb_stats_t *out);

typedef void (*radio_zb_state_cb_t)(void *ctx, const srp_zb_state_t *st);
typedef void (*radio_zb_scan_cb_t)(void *ctx, const srp_zb_scan_ev_t *ev);
typedef void (*radio_zb_link_cb_t)(void *ctx, const srp_zb_link_ev_t *ev);
typedef void (*radio_zb_result_cb_t)(void *ctx, const srp_zb_result_t *res);
/* NULL cb: drop those events. */
void radio_zb_on_state(radio_zb_state_cb_t cb, void *ctx);
void radio_zb_on_scan(radio_zb_scan_cb_t cb, void *ctx);
void radio_zb_on_link(radio_zb_link_cb_t cb, void *ctx);
void radio_zb_on_result(radio_zb_result_cb_t cb, void *ctx);

/* For the app's radio_on_event callback: decodes a Zigbee event, calls the callback set for it and
 * returns true. False: not one of these, the app handles it. */
bool radio_zb_handle_event(const srp_frame_t *f);

#ifdef __cplusplus
}
#endif
