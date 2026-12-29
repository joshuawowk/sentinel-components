/*
 * sapp_radio_ble: typed calls for the C5's BLE mode, on top of sapp_radio.h. The C5 is a
 * Bluetooth LE central (scan, connect to one peripheral, discover, read, write, notifications)
 * and, on request, a Bluetooth Mesh provisioner. The messages, payloads and structs are in
 * shared/srp_ble.h.
 *
 *   radio_set_mode(SRP_MODE_BLE);
 *   radio_on_event(my_event, NULL);                 // my_event() passes events on:
 *                                                   //   if (radio_ble_handle_event(f)) return;
 *   radio_ble_cbs_t cbs = {.scan = my_scan, .conn = my_conn, .attr = my_attr, .read = my_read};
 *   radio_ble_on_events(&cbs, NULL);
 *   radio_ble_scan(true, SRP_BLE_SCAN_ACTIVE, 10, -90);   // reports come to my_scan()
 *   radio_ble_connect(addr_type, addr, 0, 0);       // 5 s, MTU 247; my_conn() hears the result
 *   radio_ble_discover();                           // my_attr() gets each attribute, then "done"
 *   radio_ble_read(handle);                         // the value comes to my_read()
 *
 *   // Mesh: the C5 keeps the network in its NVS between runs.
 *   srp_mesh_started_t m;
 *   radio_ble_mesh_start(0, 0, &m);                 // unprovisioned devices come to .unprov
 *   radio_ble_mesh_prov(&dev);                      // the result comes to .prov
 *   radio_ble_mesh_cfg(SRP_MESH_CFG_COMP_GET, unicast, NULL, 0);   // the answer to .cfg
 *
 * Every call returns SRP_OK (0), an srp_err_t from the C5 (positive: SRP_ERR_MODE when the mode,
 * the mesh or the connection a call needs is not there, SRP_ERR_BUSY when one of its kind is
 * still waiting or the mesh holds the radio; radio_err_text() has its reason), or a failure on
 * this side (negative, SRP_E_*). An argument these calls can see is wrong is answered with
 * SRP_ERR_BAD_PAYLOAD without sending anything (radio_err_text() then says "not sent").
 * GATT and mesh operations answer at once; their
 * results come later as events.
 *
 * Events arrive through radio_on_event(), which an app already owns for its own purposes: call
 * radio_ble_handle_event() from it, first. Like every event it runs on the link task with the
 * link held: keep the callbacks short (copy what you need and return), and make no radio calls
 * from them (they return SRP_E_BUSY). What a callback gets is valid only during the call; the
 * data pointers point into the link's buffer. Set the callbacks before the C5 can send the
 * events; they are plain pointers, not locked.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sapp_radio.h"
#include "srp_ble.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- GATT ---- */

/* Start (on true) or stop a scan. flags: SRP_BLE_SCAN_ACTIVE asks for scan responses,
 * SRP_BLE_SCAN_ALL reports every advertisement. duration_s 0 scans until stopped; min_rssi -127
 * reports everything. */
int radio_ble_scan(bool on, uint8_t flags, uint16_t duration_s, int8_t min_rssi);
/* Connect to one peripheral (addr in NimBLE order: least significant byte first). timeout_ms 0:
 * 5000; mtu 0: 247, else 23-517. The result comes as a .conn event. */
int radio_ble_connect(uint8_t addr_type, const uint8_t addr[SRP_BLE_ADDR_LEN], uint16_t timeout_ms, uint16_t mtu);
/* Drop the connection, or cancel the one being made. */
int radio_ble_disconnect(void);
/* Discover every service, characteristic and descriptor: one .attr event each, then "done". A
 * characteristic belongs to the service whose handle range holds it. Don't go by the order of the
 * events: older C5 images send all services first (BLE_DISCOVER in srp_ble.h). */
int radio_ble_discover(void);
int radio_ble_read(uint16_t handle);
/* 1-512 bytes. flags SRP_BLE_WRITE_NO_RSP: write without response (up to the MTU - 3 bytes). */
int radio_ble_write(uint16_t handle, uint8_t flags, const uint8_t *data, size_t len);
/* The C5's address, state and counters. */
int radio_ble_info(srp_ble_info_t *out);
/* Set the transmit power (-24 to +20 dBm; the C5 takes the nearest level not above it, capped for
 * the region: +9 dBm in US/Canada), then read the info back (out may be NULL). */
int radio_ble_set_tx(int8_t dbm, srp_ble_info_t *out);

/* ---- mesh ---- */

/* Start the provisioner. own_addr (0: 0x0001) is used only for a new network; flags
 * SRP_BLE_MESH_FRESH forgets the stored network first. out (may be NULL) gets the own address,
 * the node count and the IV index. Waits up to 3 s: the C5 reads the network from its NVS. */
int radio_ble_mesh_start(uint16_t own_addr, uint8_t flags, srp_mesh_started_t *out);
/* flags SRP_BLE_MESH_ERASE forgets the stored network. */
int radio_ble_mesh_stop(uint8_t flags);
/* Provision one device as its beacon described it (.unprov); unicast 0 takes the next free one. */
int radio_ble_mesh_prov(const srp_mesh_prov_t *dev);
/* Up to max node records from index first; *total (may be NULL) gets the table's size and *count
 * the records written. */
int radio_ble_mesh_nodes(uint16_t first, srp_mesh_node_t *out, size_t max, uint16_t *total, size_t *count);
/* A Configuration Client message (SRP_MESH_CFG_*) to a node; params as srp_ble.h lists them for
 * op, exactly srp_mesh_cfg_params_len(op) bytes. The answer comes as a .cfg event. */
int radio_ble_mesh_cfg(uint8_t op, uint16_t dst, const uint8_t *params, size_t plen);
/* A Health or Generic OnOff message (SRP_MESH_MSG_*), exactly srp_mesh_msg_params_len(op) bytes of
 * params. The answer comes as a .msg event (none for ONOFF_SET_UNACK). */
int radio_ble_mesh_msg(uint8_t op, uint16_t dst, uint16_t app_idx, const uint8_t *params, size_t plen);
/* The network key, application key, IV index and own address, to keep a copy. */
int radio_ble_mesh_keys(srp_mesh_keys_t *out);
/* Forget a node without telling it. */
int radio_ble_mesh_node_del(uint16_t unicast);

/* ---- events ---- */

typedef struct {
    void (*scan)(void *ctx, const srp_ble_scan_ev_t *e);        /* BLE_SCAN: reports and done */
    void (*conn)(void *ctx, const srp_ble_conn_t *c);           /* BLE_CONN */
    void (*attr)(void *ctx, const srp_ble_attr_t *a);           /* BLE_DISCOVER */
    void (*read)(void *ctx, const srp_ble_value_t *v);          /* BLE_READ results */
    void (*write)(void *ctx, const srp_ble_value_t *v);         /* BLE_WRITE results */
    void (*notify)(void *ctx, const srp_ble_value_t *v);        /* BLE_NOTIFY; flags 1: indication */
    void (*unprov)(void *ctx, const srp_mesh_unprov_t *u);      /* MESH_UNPROV */
    void (*prov)(void *ctx, const srp_mesh_prov_ev_t *p);       /* MESH_PROV results */
    void (*cfg)(void *ctx, const srp_mesh_ev_t *e);             /* MESH_CFG answers */
    void (*msg)(void *ctx, const srp_mesh_ev_t *e);             /* MESH_MSG answers and publications */
} radio_ble_cbs_t;

/* Copies cbs (NULL, or a NULL member: drop those events). */
void radio_ble_on_events(const radio_ble_cbs_t *cbs, void *ctx);

/* For the app's radio_on_event callback: decodes an event of the BLE mode, calls the callback set
 * for it, and returns true. False: not one of these, the app handles it. */
bool radio_ble_handle_event(const srp_frame_t *f);

#ifdef __cplusplus
}
#endif
