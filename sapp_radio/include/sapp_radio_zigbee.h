/*
 * sapp_radio_zigbee: typed calls for the C5's Zigbee mode, on top of sapp_radio.h. The C5 must run
 * the Zigbee image (firmware/c5_zigbee: hello's SRP_CAP_ZIGBEE, the launcher's image `sentinel-zigbee`).
 * The messages and structs are in shared/srp_msg.h and shared/srp_zigbee.h.
 *
 *   radio_set_mode(SRP_MODE_ZIGBEE);                // starts the stack; once per C5 start
 *   radio_on_event(my_event, NULL);                 // my_event() passes events on:
 *                                                   //   if (radio_zb_handle_event(f)) return;
 *   radio_zb_on_scan(my_scan, NULL);
 *   radio_zb_scan_tok(SRP_ZB_SCAN_BEACON, SRP_ZB_CH_ALL, 0, tok);  // the result comes to my_scan(); take it when
 *                                    // srp_zb_scan_ev_match(ev, tok, SRP_ZB_CH_ALL) is SRP_ZB_SCAN_MINE
 *   srp_zb_state_t st;
 *   radio_zb_state(&st);
 *
 * Write side: radio_zb_net() with op FORM or JOIN takes the C5 into a network; radio_zb_permit(), radio_zb_leave(),
 * radio_zb_mgmt_lqi(), radio_zb_discover() and radio_zb_zcl_read() return at once and the answer comes to the callback
 * set with radio_zb_on_*() (or, for a failure, to radio_zb_on_result()), matched by the token, which must not be 0 (0
 * marks results nobody asked for; a call with token 0 answers SRP_ERR_BAD_PAYLOAD without sending). One of these waits
 * on air at a time (SRP_ERR_BUSY). Asked while the C5 is on no network they answer SRP_ERR_NO_NETWORK; PERMIT answers
 * SRP_ERR_DENIED unless the C5 formed the network it is on.
 *
 * The network key is never returned by any of these calls; see "The network key" in srp_msg.h for where it does go.
 *
 * Every call returns SRP_OK (0), an srp_err_t from the C5 (positive: SRP_ERR_MODE when the mode is not
 * running, SRP_ERR_BUSY while another scan or a table read holds the stack, SRP_ERR_UNSUPPORTED for
 * what the image does not do yet), or a failure on this side (negative, SRP_E_*). An argument these
 * calls can see is wrong is answered with SRP_ERR_BAD_PAYLOAD without sending anything (radio_err_text() then says "not sent").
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

/* op: SRP_ZB_NET_*. channel_mask 0: all channels for a join, SRP_ZB_FORM_DEFAULT_MASK for a form. ext_pan: 8 bytes (the
 * u64 little-endian), NULL or all zero for any; a join takes only that network, a form forms with it. Every mode start
 * erases the network the stack stored, so the C5 is on no network, and sends nothing, until this is called with op
 * JOIN or FORM; op STOP cancels a join or form in progress. flags: SRP_ZB_NET_F_FACTORY_NEW forgets a network the
 * stack holds (with op STOP when it holds one); SRP_ZB_NET_F_KEEP is reserved (SRP_ERR_UNSUPPORTED). A join takes
 * only a network that permits joining. Details: srp_zigbee.h. */
int radio_zb_net(uint8_t op, uint32_t channel_mask, uint8_t flags, int8_t tx_dbm, const uint8_t *ext_pan);
int radio_zb_state(srp_zb_state_t *out);
/* A page of the neighbour or route table: first entry, at most max records into rec (0..SRP_ZB_LIST_MAX).
 * *total is the table's size, *n the records returned. */
int radio_zb_nbr(uint16_t first, srp_zb_nbr_t *rec, uint8_t max, uint16_t *total, uint8_t *n);
int radio_zb_route(uint16_t first, srp_zb_route_t *rec, uint8_t max, uint16_t *total, uint8_t *n);
/* Live neighbour samples as events every interval_s (5-60) seconds; on = false stops them. */
int radio_zb_link(bool on, uint16_t interval_s);
/* kind: SRP_ZB_SCAN_ENERGY or SRP_ZB_SCAN_BEACON. dwell_ms 0: the default. Returns at once; the end event comes to
 * the scan callback. radio_zb_scan_tok() sends a token (not 0) that the end event echoes with the channel mask, so
 * srp_zb_scan_ev_match() can tell this scan's end from a late one of a scan given up on; radio_zb_scan() sends none
 * (its end echoes token 0). A C5 image built before the echo (2026-12-08, #103) ignores the token and sends the old
 * event, which srp_zb_scan_ev_match() answers SRP_ZB_SCAN_UNKNOWN. */
int radio_zb_scan(uint8_t kind, uint32_t channel_mask, uint16_t dwell_ms);
int radio_zb_scan_tok(uint8_t kind, uint32_t channel_mask, uint16_t dwell_ms, uint16_t token);
int radio_zb_stats(srp_zb_stats_t *out);

/* Open (seconds 1-254, SRP_ZB_PERMIT_OPEN until closed) or close (0) permit-join on this C5's network (target
 * SRP_ZB_TARGET_SELF) or via another device (a short address, or SRP_ZB_TARGET_ROUTERS). Another target answers by
 * the result callback with the token. */
int radio_zb_permit(uint8_t seconds, uint16_t target, uint16_t token);
/* This C5 leaves its network and forgets it (target SRP_ZB_TARGET_SELF; it works from the error state too). The end
 * comes as a result callback (token) and a state callback. */
int radio_zb_leave(uint16_t token);
/* One page of a remote device's neighbour table (Mgmt_Lqi_req): the answer comes to the lqi callback. */
int radio_zb_mgmt_lqi(uint16_t target, uint8_t start, uint16_t token);
/* A page of the devices the C5 knows (as radio_zb_nbr). */
int radio_zb_devices(uint16_t first, srp_zb_dev_t *rec, uint8_t max, uint16_t *total, uint8_t *n);
/* what: SRP_ZB_DISC_ENDPOINTS (endpoint ignored) or SRP_ZB_DISC_SIMPLE (the endpoint's simple descriptor). */
int radio_zb_discover(uint16_t short_addr, uint8_t what, uint8_t endpoint, uint16_t token);
/* Read 1 to SRP_ZB_READ_MAX attributes of a cluster in one request; manuf 0 for a standard attribute. */
int radio_zb_zcl_read(uint16_t short_addr, uint8_t endpoint, uint16_t cluster, const uint16_t *attr, uint8_t n_attr,
                      uint16_t manuf, uint16_t token);

typedef void (*radio_zb_state_cb_t)(void *ctx, const srp_zb_state_t *st);
typedef void (*radio_zb_scan_cb_t)(void *ctx, const srp_zb_scan_ev_t *ev);
typedef void (*radio_zb_link_cb_t)(void *ctx, const srp_zb_link_ev_t *ev);
typedef void (*radio_zb_result_cb_t)(void *ctx, const srp_zb_result_t *res);
typedef void (*radio_zb_permit_cb_t)(void *ctx, uint8_t seconds_left);
typedef void (*radio_zb_lqi_cb_t)(void *ctx, const srp_zb_lqi_ev_t *ev);       /* records: srp_zb_lqi_rec() */
typedef void (*radio_zb_discover_cb_t)(void *ctx, const srp_zb_disc_ev_t *ev);
typedef void (*radio_zb_read_cb_t)(void *ctx, const srp_zb_read_ev_t *ev);      /* records: srp_zb_read_ev_next() */
/* NULL cb: drop those events. */
void radio_zb_on_state(radio_zb_state_cb_t cb, void *ctx);
void radio_zb_on_scan(radio_zb_scan_cb_t cb, void *ctx);
void radio_zb_on_link(radio_zb_link_cb_t cb, void *ctx);
void radio_zb_on_result(radio_zb_result_cb_t cb, void *ctx);
void radio_zb_on_permit(radio_zb_permit_cb_t cb, void *ctx);
void radio_zb_on_lqi(radio_zb_lqi_cb_t cb, void *ctx);
void radio_zb_on_discover(radio_zb_discover_cb_t cb, void *ctx);
void radio_zb_on_read(radio_zb_read_cb_t cb, void *ctx);

/* For the app's radio_on_event callback: decodes a Zigbee event, calls the callback set for it and
 * returns true. False: not one of these, the app handles it. */
bool radio_zb_handle_event(const srp_frame_t *f);

#ifdef __cplusplus
}
#endif
