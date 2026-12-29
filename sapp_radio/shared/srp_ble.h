/*
 * Sentinel radio protocol: the BLE mode (SRP_MODE_BLE), message types 0x30-0x3F.
 *
 * The C5 is a Bluetooth LE central (NimBLE host on the C5) with two jobs, one at a time:
 *
 *   GATT    scan for advertisers, connect to one peripheral, discover its services,
 *           characteristics and descriptors, read, write, and pass on notifications and
 *           indications (0x30-0x37). Subscribing is writing 0x0001 (notify) or 0x0002
 *           (indicate) to a characteristic's CCCD (descriptor 0x2902) with BLE_WRITE.
 *   mesh    a Bluetooth Mesh provisioner (ESP-BLE-MESH): find unprovisioned devices, provision
 *           them, configure them (keys, bindings, publish and subscribe) and send them test
 *           messages (0x38-0x3F). MESH_START hands the radio to the mesh stack; while it runs,
 *           the GATT requests answer SRP_ERR_BUSY. MESH_STOP gives it back.
 *
 * The mesh network (keys, nodes, the IV index) is kept in the C5's NVS by ESP-BLE-MESH, so it
 * survives restarts and mode changes; MESH_START with SRP_BLE_MESH_FRESH or MESH_STOP with
 * SRP_BLE_MESH_ERASE forgets it. The Tab5 can read the keys (MESH_ADMIN) to keep a copy.
 *
 * Transmit: ordinary BLE as a central, on the advertising and data channels (FCC 15.247, ISED
 * RSS-247). The default power is +9 dBm; in US/Canada the C5 caps BLE_INFO's power at +9 dBm.
 *
 * Addresses are 6 bytes in the order NimBLE stores them (least significant byte first, the
 * reverse of how they are printed). UUIDs travel as on the air: little-endian, 2 or 16 bytes.
 * Every multi-byte number is little-endian. Payloads grow only at the end (srp_msg.h).
 *
 * GATT, 0x30-0x37:
 *
 *   0x30 BLE_SCAN     req, 5 bytes: u8 on (0 stop, 1 start), u8 flags (0x01 active: ask for scan
 *                     responses; 0x02 report every advertisement, not only the first of each
 *                     address and data), u16 duration s (0 until stopped), i8 lowest RSSI to
 *                     report (-127: all). reply: empty. A scan pauses while a connection is being
 *                     made and ends with the mode.
 *                     event, u8 kind first:
 *                       kind 0 report: u8 addr type (0 public, 1 random), addr[6], i8 RSSI,
 *                       u8 PDU (0 ADV_IND, 1 ADV_DIRECT_IND, 2 ADV_SCAN_IND, 3 ADV_NONCONN_IND,
 *                       4 SCAN_RSP), u8 data length (0-31), data (the AD structures as sent).
 *                       kind 1 done: u8 reason (0 duration over, 1 stopped, 2 failed), u32 reports
 *                       sent, u32 reports dropped (the queue to the link was full), both counted
 *                       for this scan only: they start again from zero after the done event.
 *   0x31 BLE_CONNECT  req, 11 bytes: u8 addr type, addr[6], u16 timeout ms (0: 5000), u16 MTU to
 *                     ask for (0: 247; 23-517). reply: empty, or SRP_ERR_BUSY while connected or
 *                     connecting (one connection at a time).
 *                     event BLE_CONN (same type), 13 bytes: u8 state (0 disconnected, 1 connected,
 *                     2 connect failed), u8 reason (HCI reason, or 0), u16 connection handle,
 *                     u16 MTU (once the MTU exchange is done; 23 when it failed), u8 addr type,
 *                     addr[6]. "connected" is sent after the MTU exchange.
 *   0x32 BLE_DISCONNECT req: empty. reply: empty, and a BLE_CONN event (state 0) follows; a
 *                     connection being made is cancelled (BLE_CONN state 2). SRP_ERR_MODE when
 *                     nothing is connected or connecting.
 *   0x33 BLE_DISCOVER req: empty. reply: empty, or SRP_ERR_BUSY while a discovery runs.
 *                     events, one per attribute, 24 bytes: u8 kind (1 service, 2 characteristic,
 *                     3 descriptor; 0 done), u8 status (done: 0 ok, else the ATT error, or 0xFF
 *                     for a timeout or a lost connection), u16 handle (service: first handle;
 *                     characteristic: its declaration; descriptor: its handle), u16 handle2
 *                     (service: last handle; characteristic: its value handle; descriptor: 0),
 *                     u8 properties (characteristic: the property bits; else 0), u8 UUID length
 *                     (2 or 16; 0 for done), uuid[16] (the first `length` bytes used).
 *                     Order: each service, then its characteristics, each followed by its
 *                     descriptors. C5 images up to v0.35.0 send all services first, and then the
 *                     characteristics of each (with their descriptors) in the same order. To work
 *                     with both, find a characteristic's service by handle, not by the service
 *                     that came last: first handle <= declaration <= last handle.
 *                     At most SRP_BLE_DISC_MAX attributes; past that, done with status 0xFE, and
 *                     the services after that point are missing.
 *   0x34 BLE_READ     req: u16 handle. reply: empty, or SRP_ERR_BUSY while another read or write
 *                     waits. event, same type: u16 handle, u8 status (0 ok, else the ATT error,
 *                     0xFF timeout or lost connection), u16 length, data (long reads joined, at
 *                     most SRP_BLE_ATTR_MAX bytes).
 *   0x35 BLE_WRITE    req: u16 handle, u8 flags (0x01 without response), data (1-512 bytes; longer
 *                     than MTU-3 goes as a long write, with response only). reply: empty, or
 *                     SRP_ERR_BUSY while another read or write waits. event, same type: u16 handle,
 *                     u8 status (0 ok, else the ATT error, 0xFF timeout or lost connection); for a
 *                     write without response, once it is queued.
 *   0x36 BLE_NOTIFY   event only: u16 handle, u8 kind (0 notification, 1 indication), u16 length,
 *                     data. A request of this type gets SRP_ERR_UNKNOWN.
 *   0x37 BLE_INFO     req: empty, or i8 transmit dBm (set first; -24 to +20, capped for the
 *                     region). reply, 27 bytes: own addr[6] (public, as NimBLE has it), u8 flags
 *                     (0x01 scanning, 0x02 connected, 0x04 connecting, 0x08 mesh running), i8 tx dBm,
 *                     u16 connection handle (0xFFFF none), u16 MTU, u8 peer addr type, peer
 *                     addr[6], u32 reports sent, u32 reports dropped (scan reports and mesh beacons
 *                     since the last scan's done event, or since the mode started).
 *
 * Mesh, 0x38-0x3F (ESP-BLE-MESH, Mesh Profile 1.0.1). Unicast addresses 0x0001-0x7FFF, groups
 * 0xC000-0xFEFF. The C5 is the provisioner with its own unicast address; it has the
 * Configuration Client, Health Client and Generic OnOff Client models, and one network key
 * (index 0) and one application key (index 0, made at the first start) bound to its clients.
 * Config, health and OnOff messages to nodes are acknowledged with a 4 s timeout and resent by
 * the stack; their answers come as events.
 *
 *   0x38 MESH_START   req, 3 bytes: u16 own unicast address (0: 0x0001; used only when the C5 has
 *                     no stored network), u8 flags (0x01 SRP_BLE_MESH_FRESH: forget the stored
 *                     network first). reply, 8 bytes: u16 own address, u16 nodes provisioned,
 *                     u32 IV index. Starts listening for unprovisioned devices (PB-ADV and PB-GATT)
 *                     at once. Stops a GATT scan or connection first. The reply comes once
 *                     provisioning is enabled, which can take a few seconds (longer with FRESH:
 *                     the stack starts, erases and starts again); wait up to 6 s for it.
 *   0x39 MESH_STOP    req: u8 flags (0x01 SRP_BLE_MESH_ERASE: forget the stored network). reply:
 *                     empty. SRP_ERR_MODE when the mesh is not running.
 *   0x3A MESH_UNPROV  event only, one per unprovisioned-device beacon (each device at most once a
 *                     second), 27 bytes: uuid[16] (the device UUID), addr[6], u8 addr type,
 *                     u16 OOB info, u8 bearer (1 PB-ADV, 2 PB-GATT), i8 RSSI.
 *   0x3B MESH_PROV    req, 28 bytes: uuid[16], addr[6], u8 addr type, u8 bearer (1 PB-ADV, 2
 *                     PB-GATT), u16 unicast address (0: the next free one), u16 OOB info (as the
 *                     beacon had it). No OOB authentication (the device must allow it).
 *                     reply: empty, or SRP_ERR_BUSY while another provisioning runs.
 *                     event, same type, 20 bytes: uuid[16], u8 status (0 provisioned, 1 failed,
 *                     2 link closed early, 3 timeout), u16 unicast address, u8 element count.
 *   0x3C MESH_NODES   req: u16 first (index into the node table). reply: u16 total, u8 count,
 *                     then count records of 24 bytes: u16 unicast address, u8 element count,
 *                     u8 flags (0x01 composition data stored), uuid[16], u16 network key index,
 *                     dev_key_hint (the first 2 bytes of the device key, to tell nodes apart).
 *                     As many records as fit.
 *   0x3D MESH_CFG     Configuration Client. req: u8 op, u16 destination (a node's primary
 *                     unicast address), then the op's parameters. reply: empty (the answer comes
 *                     as an event), or SRP_ERR_BUSY while another config message waits.
 *                     event, same type: u8 op, u16 source, u8 status (0 ok; else the mesh status
 *                     code; 0xFF timeout), u16 length, data.
 *       ops and parameters (all little-endian):
 *         1 COMP_GET       (none). data: composition data page 0 as the node sent it (CID, PID,
 *                          VID, CRPL, features, then the elements); the C5 also stores it.
 *         2 APPKEY_ADD     u16 net key index, u16 app key index (the C5's own key of that index).
 *         3 MODEL_APP_BIND u16 element address, u16 app key index, u16 model ID, u16 company ID
 *                          (0xFFFF: a Bluetooth SIG model).
 *         4 MODEL_PUB_SET  u16 element address, u16 publish address, u16 app key index, u8 TTL,
 *                          u8 period (mesh encoding), u8 retransmit (mesh encoding), u16 model ID,
 *                          u16 company ID.
 *         5 MODEL_SUB_ADD  u16 element address, u16 group address, u16 model ID, u16 company ID.
 *         6 MODEL_SUB_DEL  same as 5.
 *         7 NODE_RESET     (none). On success the C5 also deletes the node from its table.
 *         8 TTL_SET        u8 default TTL.
 *         9 MODEL_PUB_GET  u16 element address, u16 model ID, u16 company ID. data: u16 publish
 *                          address, u16 app key index, u8 TTL, u8 period, u8 retransmit.
 *        10 MODEL_SUB_GET  u16 element address, u16 model ID, u16 company ID (0xFFFF: SIG Model
 *                          Subscription Get, else Vendor Model Subscription Get). data: the
 *                          model's subscription list, u16 addresses (none: empty). Only in images
 *                          whose hello has SRP_CAP_MESH_MODELS.
 *   0x3E MESH_MSG     Health and Generic OnOff clients. req: u8 op, u16 destination (unicast or
 *                     group), u16 app key index, then the op's parameters. reply: empty, or
 *                     SRP_ERR_BUSY while another acknowledged message waits.
 *                     event, same type: u8 op, u16 source, u8 status (0 ok, 0xFF timeout), u8 flags
 *                     (0x01 unsolicited: a publication to the C5 or a group, not an answer), u16
 *                     length, data.
 *       ops:
 *         1 ONOFF_GET            (none). data: u8 present on/off, u8 target, u8 remaining time.
 *         2 ONOFF_SET            u8 on/off. Acknowledged: data as ONOFF_GET.
 *         3 ONOFF_SET_UNACK      u8 on/off. No event (a group answers nothing).
 *         4 HEALTH_FAULT_GET     u16 company ID. data: u8 test ID, u16 company ID, then fault codes.
 *         5 HEALTH_ATTENTION_SET u8 seconds. data: u8 attention left.
 *       Only in images whose hello has SRP_CAP_MESH_MODELS:
 *         6 HEALTH_FAULT_TEST    u8 test ID, u16 company ID. The node runs the test; data as
 *                                HEALTH_FAULT_GET (its registered faults afterwards).
 *         7 HEALTH_FAULT_CLEAR   u16 company ID. The node clears its registered faults; data as
 *                                HEALTH_FAULT_GET.
 *         8 HEALTH_CURRENT       event only, unsolicited: a node's Health Current Status (its
 *                                current faults), which it publishes when its Health Server's
 *                                publication points at the C5 (MESH_CFG MODEL_PUB_SET, model
 *                                0x0002). data as HEALTH_FAULT_GET. Older images report these as
 *                                unsolicited HEALTH_FAULT_GET events.
 *       A Health Fault Status is the node's registered faults (kept until cleared); its current
 *       faults come only as HEALTH_CURRENT publications.
 *   0x3F MESH_ADMIN   req: u8 op, then its parameters. reply: inline, at once:
 *         1 KEYS      reply, 38 bytes: net key[16] (index 0), app key[16] (index 0), u32 IV
 *                     index, u16 own address.
 *         2 NODE_DEL  u16 unicast address: forget a node without telling it (it stays
 *                     provisioned; use MESH_CFG NODE_RESET first when it can still hear). reply:
 *                     empty, or SRP_ERR_BAD_PAYLOAD when no such node.
 *
 * Errors: every request answers SRP_ERR_MODE unless the BLE mode runs; the mesh requests also
 * SRP_ERR_MODE unless MESH_START ran; GATT requests SRP_ERR_BUSY while the mesh runs, and
 * SRP_ERR_MODE when they need a connection and none is up. svc_err_text() adds the reason.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "srp.h"
#include "srp_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SRP_T_BLE_SCAN       = 0x30,
    SRP_T_BLE_CONNECT    = 0x31,    /* its events: BLE_CONN */
    SRP_T_BLE_DISCONNECT = 0x32,
    SRP_T_BLE_DISCOVER   = 0x33,
    SRP_T_BLE_READ       = 0x34,
    SRP_T_BLE_WRITE      = 0x35,
    SRP_T_BLE_NOTIFY     = 0x36,
    SRP_T_BLE_INFO       = 0x37,
    SRP_T_MESH_START     = 0x38,
    SRP_T_MESH_STOP      = 0x39,
    SRP_T_MESH_UNPROV    = 0x3A,
    SRP_T_MESH_PROV      = 0x3B,
    SRP_T_MESH_NODES     = 0x3C,
    SRP_T_MESH_CFG       = 0x3D,
    SRP_T_MESH_MSG       = 0x3E,
    SRP_T_MESH_ADMIN     = 0x3F,
};
#define SRP_T_BLE_CONN SRP_T_BLE_CONNECT

#define SRP_BLE_ADDR_LEN   6u
#define SRP_BLE_ADV_MAX    31u      /* legacy advertising data */
#define SRP_BLE_ATTR_MAX   512u     /* the longest attribute value (ATT) */
#define SRP_BLE_DISC_MAX   96u      /* attributes one discovery reports */
#define SRP_BLE_MTU_DEFAULT 247u
#define SRP_BLE_CONNECT_TIMEOUT_DEFAULT 5000u

/* srp_ble_scan_t.flags */
#define SRP_BLE_SCAN_ACTIVE 0x01u
#define SRP_BLE_SCAN_ALL    0x02u   /* no duplicate filter */
/* scan event kinds and done reasons */
#define SRP_BLE_SCAN_EV_REPORT 0u
#define SRP_BLE_SCAN_EV_DONE   1u
#define SRP_BLE_SCAN_END_DURATION 0u
#define SRP_BLE_SCAN_END_STOPPED  1u
#define SRP_BLE_SCAN_END_FAILED   2u
/* BLE_CONN states */
#define SRP_BLE_CONN_DOWN   0u
#define SRP_BLE_CONN_UP     1u
#define SRP_BLE_CONN_FAILED 2u
/* discovery kinds */
#define SRP_BLE_ATTR_DONE    0u
#define SRP_BLE_ATTR_SERVICE 1u
#define SRP_BLE_ATTR_CHR     2u
#define SRP_BLE_ATTR_DSC     3u
#define SRP_BLE_STATUS_TIMEOUT 0xFFu    /* GATT result: timeout or connection lost */
#define SRP_BLE_STATUS_FULL    0xFEu    /* discovery: more than SRP_BLE_DISC_MAX attributes */
/* srp_ble_write_t.flags */
#define SRP_BLE_WRITE_NO_RSP 0x01u
/* BLE_INFO flags */
#define SRP_BLE_INFO_SCANNING   0x01u
#define SRP_BLE_INFO_CONNECTED  0x02u
#define SRP_BLE_INFO_CONNECTING 0x04u
#define SRP_BLE_INFO_MESH       0x08u
#define SRP_BLE_TX_MIN_DBM  (-24)
#define SRP_BLE_TX_MAX_DBM  20
#define SRP_BLE_TX_US_CA_MAX_DBM 9
#define SRP_BLE_TX_DEFAULT_DBM   9

/* mesh flags, bearers, results */
#define SRP_BLE_MESH_FRESH 0x01u    /* MESH_START */
#define SRP_BLE_MESH_ERASE 0x01u    /* MESH_STOP */
#define SRP_BLE_BEARER_ADV  1u
#define SRP_BLE_BEARER_GATT 2u
#define SRP_BLE_PROV_OK      0u
#define SRP_BLE_PROV_FAILED  1u
#define SRP_BLE_PROV_CLOSED  2u
#define SRP_BLE_PROV_TIMEOUT 3u
#define SRP_BLE_MESH_TIMEOUT 0xFFu  /* MESH_CFG / MESH_MSG status */
#define SRP_BLE_MESH_UNSOLICITED 0x01u
#define SRP_BLE_COMPANY_SIG 0xFFFFu

enum {
    SRP_MESH_CFG_COMP_GET = 1,
    SRP_MESH_CFG_APPKEY_ADD = 2,
    SRP_MESH_CFG_MODEL_APP_BIND = 3,
    SRP_MESH_CFG_MODEL_PUB_SET = 4,
    SRP_MESH_CFG_MODEL_SUB_ADD = 5,
    SRP_MESH_CFG_MODEL_SUB_DEL = 6,
    SRP_MESH_CFG_NODE_RESET = 7,
    SRP_MESH_CFG_TTL_SET = 8,
    SRP_MESH_CFG_MODEL_PUB_GET = 9,
    SRP_MESH_CFG_MODEL_SUB_GET = 10,    /* SRP_CAP_MESH_MODELS */
};
enum {
    SRP_MESH_MSG_ONOFF_GET = 1,
    SRP_MESH_MSG_ONOFF_SET = 2,
    SRP_MESH_MSG_ONOFF_SET_UNACK = 3,
    SRP_MESH_MSG_HEALTH_FAULT_GET = 4,
    SRP_MESH_MSG_HEALTH_ATTENTION_SET = 5,
    SRP_MESH_MSG_HEALTH_FAULT_TEST = 6,     /* SRP_CAP_MESH_MODELS */
    SRP_MESH_MSG_HEALTH_FAULT_CLEAR = 7,    /* SRP_CAP_MESH_MODELS */
    SRP_MESH_MSG_HEALTH_CURRENT = 8,        /* event only (SRP_CAP_MESH_MODELS) */
};
enum {
    SRP_MESH_ADMIN_KEYS = 1,
    SRP_MESH_ADMIN_NODE_DEL = 2,
};

/* ---- GATT ---- */

typedef struct {
    uint8_t on;
    uint8_t flags;
    uint16_t duration_s;
    int8_t min_rssi;
} srp_ble_scan_t;
#define SRP_BLE_SCAN_LEN 5u

typedef struct {
    uint8_t kind;               /* SRP_BLE_SCAN_EV_* */
    /* report */
    uint8_t addr_type;
    uint8_t addr[SRP_BLE_ADDR_LEN];
    int8_t rssi;
    uint8_t pdu;
    uint8_t len;
    uint8_t data[SRP_BLE_ADV_MAX];
    /* done */
    uint8_t reason;
    uint32_t sent, dropped;
} srp_ble_scan_ev_t;

typedef struct {
    uint8_t addr_type;
    uint8_t addr[SRP_BLE_ADDR_LEN];
    uint16_t timeout_ms;
    uint16_t mtu;
} srp_ble_connect_t;
#define SRP_BLE_CONNECT_LEN 11u

typedef struct {
    uint8_t state;              /* SRP_BLE_CONN_* */
    uint8_t reason;
    uint16_t handle;
    uint16_t mtu;
    uint8_t addr_type;
    uint8_t addr[SRP_BLE_ADDR_LEN];
} srp_ble_conn_t;
#define SRP_BLE_CONN_LEN 13u

typedef struct {
    uint8_t kind;               /* SRP_BLE_ATTR_* */
    uint8_t status;
    uint16_t handle;
    uint16_t handle2;
    uint8_t props;
    uint8_t uuid_len;           /* 0, 2 or 16 */
    uint8_t uuid[16];
} srp_ble_attr_t;
#define SRP_BLE_ATTR_LEN 24u

/* BLE_READ and BLE_WRITE results, BLE_NOTIFY and the BLE_WRITE request share this shape. */
typedef struct {
    uint16_t handle;
    uint8_t status;             /* results: 0 ok, ATT error, SRP_BLE_STATUS_TIMEOUT */
    uint8_t flags;              /* write request: SRP_BLE_WRITE_NO_RSP; notify: 1 indication */
    uint16_t len;
    const uint8_t *data;        /* from get(): points into the payload it was read from */
} srp_ble_value_t;
#define SRP_BLE_READ_REQ_LEN    2u
#define SRP_BLE_READ_EV_HDR     5u      /* handle, status, length */
#define SRP_BLE_WRITE_REQ_HDR   3u      /* handle, flags */
#define SRP_BLE_WRITE_EV_LEN    3u      /* handle, status */
#define SRP_BLE_NOTIFY_HDR      5u      /* handle, kind, length */

typedef struct {
    uint8_t addr[SRP_BLE_ADDR_LEN];
    uint8_t flags;              /* SRP_BLE_INFO_* */
    int8_t tx_dbm;
    uint16_t conn_handle;
    uint16_t mtu;
    uint8_t peer_type;
    uint8_t peer[SRP_BLE_ADDR_LEN];
    uint32_t sent, dropped;
} srp_ble_info_t;
#define SRP_BLE_INFO_LEN 27u

/* ---- mesh ---- */

typedef struct {
    uint16_t own_addr;
    uint8_t flags;
} srp_mesh_start_t;
#define SRP_MESH_START_LEN 3u

typedef struct {
    uint16_t own_addr;
    uint16_t nodes;
    uint32_t iv_index;
} srp_mesh_started_t;
#define SRP_MESH_STARTED_LEN 8u

typedef struct {
    uint8_t uuid[16];
    uint8_t addr[SRP_BLE_ADDR_LEN];
    uint8_t addr_type;
    uint16_t oob;
    uint8_t bearer;
    int8_t rssi;
} srp_mesh_unprov_t;
#define SRP_MESH_UNPROV_LEN 27u

typedef struct {
    uint8_t uuid[16];
    uint8_t addr[SRP_BLE_ADDR_LEN];
    uint8_t addr_type;
    uint8_t bearer;
    uint16_t unicast;
    uint16_t oob;
} srp_mesh_prov_t;
#define SRP_MESH_PROV_LEN 28u

typedef struct {
    uint8_t uuid[16];
    uint8_t status;             /* SRP_BLE_PROV_* */
    uint16_t unicast;
    uint8_t elements;
} srp_mesh_prov_ev_t;
#define SRP_MESH_PROV_EV_LEN 20u

typedef struct {
    uint16_t unicast;
    uint8_t elements;
    uint8_t flags;              /* 0x01 composition data stored */
    uint8_t uuid[16];
    uint16_t net_idx;
    uint8_t dev_key_hint[2];
} srp_mesh_node_t;
#define SRP_MESH_NODE_LEN 24u
#define SRP_MESH_NODES_HDR 3u   /* total, count */

/* MESH_CFG and MESH_MSG requests: op, destination, (MSG: app key index), then params. */
#define SRP_MESH_PARAMS_MAX 32u
typedef struct {
    uint8_t op;
    uint16_t dst;
    uint16_t app_idx;           /* MESH_MSG only */
    uint8_t plen;
    uint8_t params[SRP_MESH_PARAMS_MAX];
} srp_mesh_req_t;
#define SRP_MESH_CFG_REQ_HDR 3u
#define SRP_MESH_MSG_REQ_HDR 5u

/* MESH_CFG and MESH_MSG events. */
typedef struct {
    uint8_t op;
    uint16_t src;
    uint8_t status;
    uint8_t flags;              /* MESH_MSG only */
    uint16_t len;
    const uint8_t *data;        /* from get(): points into the payload */
} srp_mesh_ev_t;
#define SRP_MESH_CFG_EV_HDR 6u  /* op, src, status, length */
#define SRP_MESH_MSG_EV_HDR 7u  /* op, src, status, flags, length */

typedef struct {
    uint8_t net_key[16];
    uint8_t app_key[16];
    uint32_t iv_index;
    uint16_t own_addr;
} srp_mesh_keys_t;
#define SRP_MESH_KEYS_LEN 38u

/* Every put returns the bytes written, or 0 when a field is out of range or cap is too small.
 * Every get returns false for a payload that is too short or has a field out of range; a longer
 * payload than the layout needs is read the same, except where the payload carries its own
 * length (reports, values, events with data), which must stay within the payload. */
size_t srp_ble_scan_put(uint8_t *out, size_t cap, const srp_ble_scan_t *s);
bool srp_ble_scan_get(const uint8_t *in, size_t len, srp_ble_scan_t *s);
size_t srp_ble_scan_ev_put(uint8_t *out, size_t cap, const srp_ble_scan_ev_t *e);
bool srp_ble_scan_ev_get(const uint8_t *in, size_t len, srp_ble_scan_ev_t *e);
size_t srp_ble_connect_put(uint8_t *out, size_t cap, const srp_ble_connect_t *c);
bool srp_ble_connect_get(const uint8_t *in, size_t len, srp_ble_connect_t *c);
size_t srp_ble_conn_put(uint8_t *out, size_t cap, const srp_ble_conn_t *c);
bool srp_ble_conn_get(const uint8_t *in, size_t len, srp_ble_conn_t *c);
size_t srp_ble_attr_put(uint8_t *out, size_t cap, const srp_ble_attr_t *a);
bool srp_ble_attr_get(const uint8_t *in, size_t len, srp_ble_attr_t *a);
/* BLE_READ request: the handle. */
size_t srp_ble_handle_put(uint8_t *out, size_t cap, uint16_t handle);
bool srp_ble_handle_get(const uint8_t *in, size_t len, uint16_t *handle);
/* BLE_READ event: handle, status, len, data. */
size_t srp_ble_read_ev_put(uint8_t *out, size_t cap, const srp_ble_value_t *v);
bool srp_ble_read_ev_get(const uint8_t *in, size_t len, srp_ble_value_t *v);
/* BLE_WRITE request: handle, flags, data (1-512). */
size_t srp_ble_write_put(uint8_t *out, size_t cap, const srp_ble_value_t *v);
bool srp_ble_write_get(const uint8_t *in, size_t len, srp_ble_value_t *v);
/* BLE_WRITE event: handle, status. */
size_t srp_ble_write_ev_put(uint8_t *out, size_t cap, const srp_ble_value_t *v);
bool srp_ble_write_ev_get(const uint8_t *in, size_t len, srp_ble_value_t *v);
/* BLE_NOTIFY event: handle, kind (flags), len, data. */
size_t srp_ble_notify_put(uint8_t *out, size_t cap, const srp_ble_value_t *v);
bool srp_ble_notify_get(const uint8_t *in, size_t len, srp_ble_value_t *v);
size_t srp_ble_info_put(uint8_t *out, size_t cap, const srp_ble_info_t *i);
bool srp_ble_info_get(const uint8_t *in, size_t len, srp_ble_info_t *i);

size_t srp_mesh_start_put(uint8_t *out, size_t cap, const srp_mesh_start_t *s);
bool srp_mesh_start_get(const uint8_t *in, size_t len, srp_mesh_start_t *s);
size_t srp_mesh_started_put(uint8_t *out, size_t cap, const srp_mesh_started_t *s);
bool srp_mesh_started_get(const uint8_t *in, size_t len, srp_mesh_started_t *s);
size_t srp_mesh_unprov_put(uint8_t *out, size_t cap, const srp_mesh_unprov_t *u);
bool srp_mesh_unprov_get(const uint8_t *in, size_t len, srp_mesh_unprov_t *u);
size_t srp_mesh_prov_put(uint8_t *out, size_t cap, const srp_mesh_prov_t *p);
bool srp_mesh_prov_get(const uint8_t *in, size_t len, srp_mesh_prov_t *p);
size_t srp_mesh_prov_ev_put(uint8_t *out, size_t cap, const srp_mesh_prov_ev_t *e);
bool srp_mesh_prov_ev_get(const uint8_t *in, size_t len, srp_mesh_prov_ev_t *e);
size_t srp_mesh_node_put(uint8_t *out, size_t cap, const srp_mesh_node_t *n);
bool srp_mesh_node_get(const uint8_t *in, size_t len, srp_mesh_node_t *n);
/* MESH_CFG (with_app false) and MESH_MSG (with_app true) requests. */
size_t srp_mesh_req_put(uint8_t *out, size_t cap, const srp_mesh_req_t *r, bool with_app);
bool srp_mesh_req_get(const uint8_t *in, size_t len, srp_mesh_req_t *r, bool with_app);
/* MESH_CFG (with_flags false) and MESH_MSG (with_flags true) events. */
size_t srp_mesh_ev_put(uint8_t *out, size_t cap, const srp_mesh_ev_t *e, bool with_flags);
bool srp_mesh_ev_get(const uint8_t *in, size_t len, srp_mesh_ev_t *e, bool with_flags);
size_t srp_mesh_keys_put(uint8_t *out, size_t cap, const srp_mesh_keys_t *k);
bool srp_mesh_keys_get(const uint8_t *in, size_t len, srp_mesh_keys_t *k);

/* The params each MESH_CFG / MESH_MSG op takes: its exact length, or -1 for an unknown op.
 * (MESH_CFG ops 1, 7: 0; 2: 4; 3: 8; 4: 13; 5, 6: 8; 8: 1; 9, 10: 6. MESH_MSG 1: 0; 2, 3: 1;
 * 4: 2; 5: 1; 6: 3; 7: 2. MESH_MSG 8 is an event only: -1.) */
int srp_mesh_cfg_params_len(uint8_t op);
int srp_mesh_msg_params_len(uint8_t op);

/* Advertising data: the first AD structure of `type` in data (len bytes), as a pointer into it
 * and its length (without the type byte). NULL when absent or malformed. Types: 0x01 flags,
 * 0x02/0x03 16-bit UUIDs (incomplete/complete), 0x06/0x07 128-bit UUIDs, 0x08/0x09 name
 * (short/complete), 0x16 service data, 0xFF manufacturer data. */
const uint8_t *srp_ble_ad_find(const uint8_t *data, size_t len, uint8_t type, size_t *out_len);
/* The name (complete, else short) as a C string, cut to fit; "" when none. */
void srp_ble_ad_name(const uint8_t *data, size_t len, char *out, size_t cap);
/* True when the data lists `uuid` (2 or 16 bytes, little-endian) among its service UUIDs. */
bool srp_ble_ad_has_uuid(const uint8_t *data, size_t len, const uint8_t *uuid, size_t uuid_len);

/* "aa:bb:cc:dd:ee:ff" (printed most significant byte first) from an address in NimBLE order. */
void srp_ble_addr_str(const uint8_t addr[SRP_BLE_ADDR_LEN], char out[18]);
/* Parse "aa:bb:cc:dd:ee:ff" (or 12 hex digits) into NimBLE order. */
bool srp_ble_addr_parse(const char *s, uint8_t addr[SRP_BLE_ADDR_LEN]);

#ifdef __cplusplus
}
#endif
