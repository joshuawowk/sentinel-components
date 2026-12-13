/*
 * BLE radio mode (SRP_MODE_BLE): a Bluetooth LE central on the NimBLE host, and on request a
 * Bluetooth Mesh provisioner (ESP-BLE-MESH on NimBLE). Message types 0x30-0x3F and their
 * payloads: sapp_radio/shared/srp_ble.h.
 *
 * Four contexts share the state below:
 *   - handlers, on the link task: one at a time; they check, start a GATT or mesh operation and
 *     answer at once (MESH_START and MESH_STOP wait for the mesh stack, a few hundred ms);
 *   - the NimBLE host task, which runs the GAP and GATT callbacks;
 *   - the mesh stack's task, which runs the mesh callbacks;
 *   - the mode task: the only one that sends this mode's events.
 * The callbacks encode the event payload, put it in a queue and return. Scan reports and
 * unprovisioned-device beacons go to their own queue and are dropped (counted) when it is full;
 * every other event waits up to EV_WAIT_MS for room, then is dropped (counted). The mode task
 * also times out a provisioning that hangs.
 *
 * NimBLE calls are never made while holding s_mx, so a callback that takes s_mx cannot deadlock
 * against the host's own lock.
 *
 * One connection, one discovery, one read or write, one provisioning, one configuration message
 * and one acknowledged Health or OnOff message at a time (SRP_ERR_BUSY otherwise). While the mesh
 * runs it owns the radio: the GATT requests answer SRP_ERR_BUSY.
 */
#include "sdkconfig.h"

#if CONFIG_C5R_MODE_BLE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_bt.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "modes.h"
#include "srp_ble.h"
#include "svc.h"

#if CONFIG_C5R_MODE_BLE_MESH
#include "esp_ble_mesh_common_api.h"
#include "esp_ble_mesh_config_model_api.h"
#include "esp_ble_mesh_defs.h"
#include "esp_ble_mesh_generic_model_api.h"
#include "esp_ble_mesh_health_model_api.h"
#include "esp_ble_mesh_local_data_operation_api.h"
#include "esp_ble_mesh_networking_api.h"
#include "esp_ble_mesh_provisioning_api.h"
#endif

static const char *TAG = "c5r_ble";

#define TASK_STACK      4096
#define TASK_PRIO       6           /* as the other modes' tasks: below the link task (10) */
#define TURN_MS         10          /* how long the task waits for an event before looking at scan reports */
#define SCAN_BATCH      8           /* scan reports sent per turn */
#define SYNC_WAIT_MS    3000        /* host and controller up */
#define STOP_WAIT_MS    3000
#define EV_WAIT_MS      50          /* how long a callback waits for room in the event queue */
#define EV_DEPTH        16
#define SCAN_DEPTH      32
#define EV_MAX          (SRP_BLE_READ_EV_HDR + SRP_BLE_ATTR_MAX)
#define SCAN_ITEM_MAX   (11 + SRP_BLE_ADV_MAX)
#define ATT_MTU_MIN     23
#define ATT_STATUS_MASK 0xFF

typedef struct {
    uint8_t type;
    uint16_t len;
    uint8_t data[EV_MAX];
} ev_item_t;

typedef struct {
    uint8_t type;               /* SRP_T_BLE_SCAN or SRP_T_MESH_UNPROV */
    uint8_t len;
    uint8_t data[SCAN_ITEM_MAX];
} scan_item_t;

typedef struct {
    uint16_t start, end;
    uint8_t uuid_len;
    uint8_t uuid[16];
} svc_rec_t;

typedef struct {
    uint16_t def_handle, val_handle;
    uint8_t props;
    uint8_t uuid_len;
    uint8_t uuid[16];
} chr_rec_t;

/* Everything big that a run needs, taken at start() and given back at stop(). Each producer
 * context has its own item to build events in, so none needs a lock or a big stack. */
typedef struct {
    ev_item_t item_host;        /* NimBLE host task */
    ev_item_t item_link;        /* link task */
    ev_item_t item_task;        /* mode task: what it receives */
#if CONFIG_C5R_MODE_BLE_MESH
    ev_item_t item_mesh;        /* mesh stack's task */
#endif
    svc_rec_t svcs[SRP_BLE_DISC_MAX];
    chr_rec_t chrs[SRP_BLE_DISC_MAX];
    uint8_t read_buf[SRP_BLE_ATTR_MAX];
} big_t;

enum { CONN_IDLE, CONN_CONNECTING, CONN_MTU, CONN_UP };

static svc_t *s_svc;
static SemaphoreHandle_t s_mx;      /* guards the state marked "under s_mx"; made once, kept */
static SemaphoreHandle_t s_sync;    /* given by the host's sync callback; made once, kept */
static SemaphoreHandle_t s_done;    /* given by the mode task as it ends; made once, kept */
static QueueHandle_t s_qev;         /* ev_item_t */
static QueueHandle_t s_qscan;       /* scan_item_t */
static big_t *s_big;
static bool s_nimble_inited, s_host_up, s_task_up;
static bool s_wedged;               /* the task did not end; start refuses until a restart */
static volatile bool s_stop;

static uint8_t s_own_type;
static uint8_t s_own_addr[SRP_BLE_ADDR_LEN];
static int8_t s_tx_dbm;

/* GAP, under s_mx */
static bool s_scanning;
static bool s_scan_paused;          /* stopped for a connection being made; resumes after it */
static srp_ble_scan_t s_scan;
static uint32_t s_scan_end_ms;      /* 0: until stopped */
static int s_conn_state;
static uint16_t s_conn_handle = 0xFFFF;
static uint16_t s_mtu = ATT_MTU_MIN;
static uint8_t s_peer_type;
static uint8_t s_peer[SRP_BLE_ADDR_LEN];
/* GATT operations, under s_mx for the flags; the rest belongs to whoever holds the flag */
static bool s_disc_busy, s_rw_busy;
static int s_n_svcs, s_svc_i, s_n_chrs, s_chr_i, s_disc_count;
static bool s_disc_over;            /* more attributes than the tables hold */
static uint16_t s_rw_handle, s_read_len;

static struct {
    uint32_t sent, dropped, ev_dropped;
} s_stats;

static void count(uint32_t *c)
{
    __atomic_fetch_add(c, 1, __ATOMIC_RELAXED);
}

static uint32_t load(const uint32_t *c)
{
    return __atomic_load_n(c, __ATOMIC_RELAXED);
}

static void take(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
}

static void give(void)
{
    xSemaphoreGive(s_mx);
}

static int bad(svc_t *s, const char *why)
{
    svc_err_text(s, why);
    return SRP_ERR_BAD_PAYLOAD;
}

static int busy(svc_t *s, const char *why)
{
    svc_err_text(s, why);
    return SRP_ERR_BUSY;
}

static int no_mode(svc_t *s, const char *why)
{
    svc_err_text(s, why);
    return SRP_ERR_MODE;
}

static int fail_rc(svc_t *s, const char *what, int rc)
{
    char why[48];
    snprintf(why, sizeof(why), "%.32s: %d", what, rc);
    svc_err_text(s, why);
    return rc == BLE_HS_EBUSY || rc == BLE_HS_EALREADY ? SRP_ERR_BUSY : SRP_ERR_INTERNAL;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* A NimBLE GATT result as the protocol reports it: 0, the ATT error code, or 0xFF. */
static uint8_t att_status(int status)
{
    if (status == 0) {
        return 0;
    }
    if (status > BLE_HS_ERR_ATT_BASE && status <= BLE_HS_ERR_ATT_BASE + ATT_STATUS_MASK) {
        return (uint8_t)(status - BLE_HS_ERR_ATT_BASE);
    }
    return SRP_BLE_STATUS_TIMEOUT;
}

static uint8_t hci_reason(int status)
{
    if (status > BLE_HS_ERR_HCI_BASE && status <= BLE_HS_ERR_HCI_BASE + ATT_STATUS_MASK) {
        return (uint8_t)(status - BLE_HS_ERR_HCI_BASE);
    }
    return 0;
}

/* Queue an event built in it (len 0: nothing was built). Waits up to EV_WAIT_MS for room. */
static void push(ev_item_t *it, uint8_t type, size_t len)
{
    QueueHandle_t q = s_qev;
    if (len == 0 || !q) {
        return;
    }
    it->type = type;
    it->len = (uint16_t)len;
    if (xQueueSend(q, it, pdMS_TO_TICKS(EV_WAIT_MS)) != pdTRUE) {
        count(&s_stats.ev_dropped);
    }
}

/* Scan reports and beacons: dropped (counted) at once when the queue is full. */
static void push_scan(const scan_item_t *it, TickType_t wait)
{
    QueueHandle_t q = s_qscan;
    if (!q || xQueueSend(q, it, wait) != pdTRUE) {
        count(&s_stats.dropped);
    }
}

/* ---------------------------------------------------------------- GAP: scanning */

static int gap_disc_cb(struct ble_gap_event *ev, void *arg);

/* The scan ended (reason SRP_BLE_SCAN_END_*): queued behind the reports it ends. The mode task
 * fills in the counters as it sends it. */
static void scan_done(uint8_t reason)
{
    scan_item_t it = {.type = SRP_T_BLE_SCAN};
    srp_ble_scan_ev_t e = {.kind = SRP_BLE_SCAN_EV_DONE, .reason = reason};
    it.len = (uint8_t)srp_ble_scan_ev_put(it.data, sizeof(it.data), &e);
    push_scan(&it, pdMS_TO_TICKS(EV_WAIT_MS));
}

/* Start NimBLE's discovery with s_scan for duration_ms (BLE_HS_FOREVER: until stopped). */
static int scan_begin(int32_t duration_ms)
{
    take();
    srp_ble_scan_t sc = s_scan;
    give();
    struct ble_gap_disc_params p;
    memset(&p, 0, sizeof(p));
    p.passive = (sc.flags & SRP_BLE_SCAN_ACTIVE) ? 0 : 1;
    p.filter_duplicates = (sc.flags & SRP_BLE_SCAN_ALL) ? 0 : 1;
    return ble_gap_disc(s_own_type, duration_ms, &p, gap_disc_cb, NULL);
}

/* After a connection attempt: carry on with a scan it paused, for what is left of its time. */
static void scan_resume(void)
{
    take();
    bool paused = s_scan_paused;
    uint32_t end = s_scan_end_ms;
    s_scan_paused = false;
    give();
    if (!paused) {
        return;
    }
    int32_t dur = BLE_HS_FOREVER;
    if (end) {
        int32_t left = (int32_t)(end - now_ms());
        if (left <= 0) {
            take();
            s_scanning = false;
            give();
            scan_done(SRP_BLE_SCAN_END_DURATION);
            return;
        }
        dur = left;
    }
    if (scan_begin(dur) != 0) {
        take();
        s_scanning = false;
        give();
        scan_done(SRP_BLE_SCAN_END_FAILED);
    }
}

static int gap_disc_cb(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    if (ev->type == BLE_GAP_EVENT_DISC) {
        const struct ble_gap_disc_desc *d = &ev->disc;
        take();
        int8_t min_rssi = s_scan.min_rssi;
        give();
        if (d->rssi < min_rssi) {
            return 0;
        }
        srp_ble_scan_ev_t e = {
            .kind = SRP_BLE_SCAN_EV_REPORT,
            .addr_type = (uint8_t)(d->addr.type & 1),
            .rssi = d->rssi,
            .pdu = d->event_type <= 4 ? d->event_type : 0,
            .len = d->length_data <= SRP_BLE_ADV_MAX ? d->length_data : SRP_BLE_ADV_MAX,
        };
        memcpy(e.addr, d->addr.val, SRP_BLE_ADDR_LEN);
        if (e.len && d->data) {
            memcpy(e.data, d->data, e.len);
        }
        scan_item_t it = {.type = SRP_T_BLE_SCAN};
        it.len = (uint8_t)srp_ble_scan_ev_put(it.data, sizeof(it.data), &e);
        push_scan(&it, 0);
    } else if (ev->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        take();
        bool was = s_scanning && !s_scan_paused;
        if (was) {
            s_scanning = false;
        }
        give();
        if (was) {
            scan_done(ev->disc_complete.reason == 0 ? SRP_BLE_SCAN_END_DURATION : SRP_BLE_SCAN_END_FAILED);
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- GAP: the connection */

static void conn_event(ev_item_t *it, uint8_t state, uint8_t reason)
{
    take();
    srp_ble_conn_t c = {.state = state, .reason = reason, .handle = s_conn_handle, .mtu = s_mtu,
                        .addr_type = s_peer_type};
    memcpy(c.addr, s_peer, SRP_BLE_ADDR_LEN);
    give();
    push(it, SRP_T_BLE_CONN, srp_ble_conn_put(it->data, sizeof(it->data), &c));
}

static void connected(uint16_t mtu)
{
    take();
    bool up = s_conn_state == CONN_MTU;
    if (up) {
        s_conn_state = CONN_UP;
        s_mtu = mtu;
    }
    give();
    if (up) {
        conn_event(&s_big->item_host, SRP_BLE_CONN_UP, 0);
    }
    scan_resume();
}

static int mtu_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg)
{
    (void)conn;
    (void)arg;
    connected(err->status == 0 && mtu >= ATT_MTU_MIN ? mtu : ATT_MTU_MIN);
    return 0;
}

static int gap_conn_cb(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    ev_item_t *it = &s_big->item_host;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT: {
        take();
        bool wanted = s_conn_state == CONN_CONNECTING;
        if (wanted) {
            if (ev->connect.status == 0) {
                s_conn_state = CONN_MTU;
                s_conn_handle = ev->connect.conn_handle;
            } else {
                s_conn_state = CONN_IDLE;
            }
        }
        give();
        if (!wanted) {
            /* cancelled by BLE_DISCONNECT, but the link came up anyway: drop it */
            if (ev->connect.status == 0) {
                ble_gap_terminate(ev->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            }
            return 0;
        }
        if (ev->connect.status != 0) {
            conn_event(it, SRP_BLE_CONN_FAILED, hci_reason(ev->connect.status));
            scan_resume();
            return 0;
        }
        if (ble_gattc_exchange_mtu(ev->connect.conn_handle, mtu_cb, NULL) != 0) {
            connected(ATT_MTU_MIN);
        }
        return 0;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
        take();
        bool ours = s_conn_state != CONN_IDLE && ev->disconnect.conn.conn_handle == s_conn_handle;
        give();
        if (ours) {
            conn_event(it, SRP_BLE_CONN_DOWN, hci_reason(ev->disconnect.reason));
            take();
            s_conn_state = CONN_IDLE;
            s_conn_handle = 0xFFFF;
            s_mtu = ATT_MTU_MIN;
            give();
        }
        return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
        uint16_t n = 0;
        uint8_t *buf = it->data + SRP_BLE_NOTIFY_HDR;
        ble_hs_mbuf_to_flat(ev->notify_rx.om, buf, SRP_BLE_ATTR_MAX, &n);
        /* the payload is built in place: header in front of the data copied above */
        srp_put16(it->data, ev->notify_rx.attr_handle);
        it->data[2] = ev->notify_rx.indication ? 1 : 0;
        srp_put16(it->data + 3, n);
        push(it, SRP_T_BLE_NOTIFY, SRP_BLE_NOTIFY_HDR + (size_t)n);
        return 0;
    }
    case BLE_GAP_EVENT_MTU:
        take();
        if (ev->mtu.conn_handle == s_conn_handle && s_conn_state == CONN_UP) {
            s_mtu = ev->mtu.value;
        }
        give();
        return 0;
    default:
        return 0;
    }
}

/* ---------------------------------------------------------------- GATT: discovery */

static void disc_done(uint8_t status)
{
    ev_item_t *it = &s_big->item_host;
    srp_ble_attr_t a = {.kind = SRP_BLE_ATTR_DONE, .status = status};
    push(it, SRP_T_BLE_DISCOVER, srp_ble_attr_put(it->data, sizeof(it->data), &a));
    take();
    s_disc_busy = false;
    give();
}

static void uuid_copy(const ble_uuid_any_t *u, uint8_t *len, uint8_t out[16])
{
    memset(out, 0, 16);
    if (u->u.type == BLE_UUID_TYPE_16) {
        srp_put16(out, u->u16.value);
        *len = 2;
    } else if (u->u.type == BLE_UUID_TYPE_32) {
        /* reported as the 128-bit UUID it stands for: the Bluetooth base with the 32 bits in it */
        static const uint8_t base[16] = {0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80,
                                         0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        memcpy(out, base, 16);
        srp_put32(out + 12, u->u32.value);
        *len = 16;
    } else {
        memcpy(out, u->u128.value, 16);
        *len = 16;
    }
}

/* Send one attribute; false when the discovery is full (the caller ends it with STATUS_FULL). */
static bool emit_attr(uint8_t kind, uint16_t h1, uint16_t h2, uint8_t props, uint8_t uuid_len, const uint8_t *uuid)
{
    if (s_disc_count >= (int)SRP_BLE_DISC_MAX) {
        return false;
    }
    s_disc_count++;
    ev_item_t *it = &s_big->item_host;
    srp_ble_attr_t a = {.kind = kind, .handle = h1, .handle2 = h2, .props = props, .uuid_len = uuid_len};
    memcpy(a.uuid, uuid, uuid_len);
    push(it, SRP_T_BLE_DISCOVER, srp_ble_attr_put(it->data, sizeof(it->data), &a));
    return true;
}

static void next_service(uint16_t conn);
static void next_chr(uint16_t conn);

static int dsc_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)arg;
    if (err->status == 0) {
        if (dsc->handle <= chr_val_handle) {
            return 0;
        }
        uint8_t ul, u[16];
        uuid_copy(&dsc->uuid, &ul, u);
        if (!emit_attr(SRP_BLE_ATTR_DSC, dsc->handle, 0, 0, ul, u)) {
            disc_done(SRP_BLE_STATUS_FULL);
            return BLE_HS_EDONE;            /* ends the procedure */
        }
        return 0;
    }
    if (err->status == BLE_HS_EDONE) {
        s_chr_i++;
        next_chr(conn);
    } else {
        disc_done(att_status(err->status));
    }
    return 0;
}

/* Send the next characteristic of the current service and start on its descriptors, which run
 * from its value handle to the next characteristic's declaration - 1, or the service's end. */
static void next_chr(uint16_t conn)
{
    big_t *b = s_big;
    while (s_chr_i < s_n_chrs) {
        const chr_rec_t *c = &b->chrs[s_chr_i];
        if (!emit_attr(SRP_BLE_ATTR_CHR, c->def_handle, c->val_handle, c->props, c->uuid_len, c->uuid)) {
            disc_done(SRP_BLE_STATUS_FULL);
            return;
        }
        uint16_t end = s_chr_i + 1 < s_n_chrs ? (uint16_t)(b->chrs[s_chr_i + 1].def_handle - 1) : b->svcs[s_svc_i].end;
        if (c->val_handle < end) {
            int rc = ble_gattc_disc_all_dscs(conn, c->val_handle, end, dsc_cb, NULL);
            if (rc != 0) {
                disc_done(att_status(rc));
            }
            return;
        }
        s_chr_i++;
    }
    if (s_disc_over) {
        disc_done(SRP_BLE_STATUS_FULL);
        return;
    }
    s_svc_i++;
    next_service(conn);
}

static int chr_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg)
{
    (void)arg;
    if (err->status == 0) {
        if (s_n_chrs < (int)SRP_BLE_DISC_MAX) {
            chr_rec_t *c = &s_big->chrs[s_n_chrs++];
            c->def_handle = chr->def_handle;
            c->val_handle = chr->val_handle;
            c->props = chr->properties;
            uuid_copy(&chr->uuid, &c->uuid_len, c->uuid);
        } else {
            s_disc_over = true;
        }
        return 0;
    }
    if (err->status == BLE_HS_EDONE) {
        s_chr_i = 0;
        next_chr(conn);
    } else {
        disc_done(att_status(err->status));
    }
    return 0;
}

static void next_service(uint16_t conn)
{
    if (s_svc_i >= s_n_svcs) {
        disc_done(0);
        return;
    }
    const svc_rec_t *sv = &s_big->svcs[s_svc_i];
    s_n_chrs = 0;
    s_chr_i = 0;
    int rc = ble_gattc_disc_all_chrs(conn, sv->start, sv->end, chr_cb, NULL);
    if (rc != 0) {
        disc_done(att_status(rc));
    }
}

static int svc_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    (void)arg;
    if (err->status == 0) {
        if (s_n_svcs < (int)SRP_BLE_DISC_MAX) {
            svc_rec_t *r = &s_big->svcs[s_n_svcs++];
            r->start = svc->start_handle;
            r->end = svc->end_handle;
            uuid_copy(&svc->uuid, &r->uuid_len, r->uuid);
        } else {
            s_disc_over = true;
        }
        return 0;
    }
    if (err->status != BLE_HS_EDONE) {
        disc_done(att_status(err->status));
        return 0;
    }
    /* every service first, then each one's characteristics and descriptors */
    for (int i = 0; i < s_n_svcs; i++) {
        const svc_rec_t *r = &s_big->svcs[i];
        if (!emit_attr(SRP_BLE_ATTR_SERVICE, r->start, r->end, 0, r->uuid_len, r->uuid)) {
            disc_done(SRP_BLE_STATUS_FULL);
            return 0;
        }
    }
    if (s_disc_over) {
        disc_done(SRP_BLE_STATUS_FULL);
        return 0;
    }
    s_svc_i = 0;
    next_service(conn);
    return 0;
}

/* ---------------------------------------------------------------- GATT: read and write */

static void rw_free(void)
{
    take();
    s_rw_busy = false;
    give();
}

static int read_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    (void)arg;
    big_t *b = s_big;
    if (err->status == 0 && attr) {
        uint16_t room = (uint16_t)(SRP_BLE_ATTR_MAX - s_read_len), n = 0;
        if (room) {
            ble_hs_mbuf_to_flat(attr->om, b->read_buf + s_read_len, room, &n);
            s_read_len = (uint16_t)(s_read_len + n);
        }
        return 0;
    }
    uint8_t st = err->status == BLE_HS_EDONE ? 0 : att_status(err->status);
    srp_ble_value_t v = {.handle = s_rw_handle, .status = st, .len = st ? 0 : s_read_len, .data = b->read_buf};
    rw_free();
    push(&b->item_host, SRP_T_BLE_READ, srp_ble_read_ev_put(b->item_host.data, sizeof(b->item_host.data), &v));
    return 0;
}

static int write_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    srp_ble_value_t v = {.handle = s_rw_handle, .status = att_status(err->status)};
    rw_free();
    ev_item_t *it = &s_big->item_host;
    push(it, SRP_T_BLE_WRITE, srp_ble_write_ev_put(it->data, sizeof(it->data), &v));
    return 0;
}

/* ---------------------------------------------------------------- mesh */

#if CONFIG_C5R_MODE_BLE_MESH

#define MESH_CID            0x02E5      /* the chip maker's company ID, for the composition data */
#define MESH_MSG_TIMEOUT_MS 4000
#define PROV_TIMEOUT_MS     60000
#define UNPROV_SLOTS        16
#define UNPROV_EVERY_MS     1000
#define NET_IDX             0

static uint8_t s_mesh_uuid[16];
static esp_ble_mesh_cfg_srv_t s_cfg_srv = {
    .net_transmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    .relay = ESP_BLE_MESH_RELAY_DISABLED,
    .relay_retransmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    .beacon = ESP_BLE_MESH_BEACON_ENABLED,
    .gatt_proxy = ESP_BLE_MESH_GATT_PROXY_NOT_SUPPORTED,
    .friend_state = ESP_BLE_MESH_FRIEND_NOT_SUPPORTED,
    .default_ttl = 7,
};
static esp_ble_mesh_client_t s_cfg_cli, s_health_cli, s_onoff_cli;
static esp_ble_mesh_model_t s_models[] = {
    ESP_BLE_MESH_MODEL_CFG_SRV(&s_cfg_srv),
    ESP_BLE_MESH_MODEL_CFG_CLI(&s_cfg_cli),
    ESP_BLE_MESH_MODEL_HEALTH_CLI(&s_health_cli),
    ESP_BLE_MESH_MODEL_GEN_ONOFF_CLI(NULL, &s_onoff_cli),
};
static esp_ble_mesh_elem_t s_elems[] = {
    ESP_BLE_MESH_ELEMENT(0, s_models, ESP_BLE_MESH_MODEL_NONE),
};
static esp_ble_mesh_comp_t s_comp = {
    .cid = MESH_CID,
    .element_count = 1,
    .elements = s_elems,
};
static esp_ble_mesh_prov_t *s_prov;    /* taken at MESH_START, given back after the stack stops */
/* Provisioner enable runs on the stack's own task: MESH_START waits for it (net key 0 and the own
 * address exist only after it), PROV_ENABLE_COMP gives s_mesh_en with the result in s_mesh_en_err. */
#define MESH_ENABLE_WAIT_MS 1500
static SemaphoreHandle_t s_mesh_en;     /* made once, kept */
static volatile int s_mesh_en_err;

/* under s_mx */
static bool s_mesh_on;
static bool s_prov_busy, s_cfg_busy, s_msg_busy;
static uint8_t s_prov_uuid[16];
static uint32_t s_prov_deadline;
static uint8_t s_cfg_op, s_msg_op;
static uint8_t s_tid;               /* link task only */
static struct {
    uint8_t uuid[16];
    uint32_t last_ms;
    bool used;
} s_unprov_seen[UNPROV_SLOTS];      /* mesh task only */

static bool mesh_on(void)
{
    take();
    bool on = s_mesh_on;
    give();
    return on;
}

/* The IV index. ESP-BLE-MESH has no public getter for the provisioner's own value; each node
 * records the IV index it was provisioned with, so the highest of those is the network's (0 for a
 * network without nodes, which is what a new provisioner starts with). */
static uint32_t mesh_iv_index(void)
{
    const esp_ble_mesh_node_t **tab = esp_ble_mesh_provisioner_get_node_table_entry();
    uint32_t iv = 0;
    for (int i = 0; tab && i < CONFIG_BLE_MESH_MAX_PROV_NODES; i++) {
        if (tab[i] && tab[i]->iv_index > iv) {
            iv = tab[i]->iv_index;
        }
    }
    return iv;
}

/* One MESH_UNPROV per device per second: a small table of the devices heard lately. */
static bool unprov_due(const uint8_t uuid[16])
{
    uint32_t t = now_ms();
    int oldest = 0;
    for (int i = 0; i < UNPROV_SLOTS; i++) {
        if (s_unprov_seen[i].used && memcmp(s_unprov_seen[i].uuid, uuid, 16) == 0) {
            if (t - s_unprov_seen[i].last_ms < UNPROV_EVERY_MS) {
                return false;
            }
            s_unprov_seen[i].last_ms = t;
            return true;
        }
        if (!s_unprov_seen[i].used) {
            oldest = i;
            break;
        }
        if ((int32_t)(s_unprov_seen[i].last_ms - s_unprov_seen[oldest].last_ms) < 0) {
            oldest = i;
        }
    }
    memcpy(s_unprov_seen[oldest].uuid, uuid, 16);
    s_unprov_seen[oldest].last_ms = t;
    s_unprov_seen[oldest].used = true;
    return true;
}

static void prov_event(const uint8_t uuid[16], uint8_t status, uint16_t unicast, uint8_t elements)
{
    ev_item_t *it = &s_big->item_mesh;
    srp_mesh_prov_ev_t e = {.status = status, .unicast = unicast, .elements = elements};
    memcpy(e.uuid, uuid, 16);
    push(it, SRP_T_MESH_PROV, srp_mesh_prov_ev_put(it->data, sizeof(it->data), &e));
}

/* End the provisioning that runs, if any, with status (SRP_BLE_PROV_*). */
static void prov_end(uint8_t status)
{
    uint8_t uuid[16];
    take();
    bool was = s_prov_busy;
    s_prov_busy = false;
    memcpy(uuid, s_prov_uuid, 16);
    give();
    if (was) {
        prov_event(uuid, status, 0, 0);
    }
}

static void bind_local(uint16_t app_idx)
{
    uint16_t own = esp_ble_mesh_get_primary_element_address();
    esp_ble_mesh_provisioner_bind_app_key_to_local_model(own, app_idx, ESP_BLE_MESH_MODEL_ID_HEALTH_CLI,
                                                         ESP_BLE_MESH_CID_NVAL);
    esp_ble_mesh_provisioner_bind_app_key_to_local_model(own, app_idx, ESP_BLE_MESH_MODEL_ID_GEN_ONOFF_CLI,
                                                         ESP_BLE_MESH_CID_NVAL);
}

static void mesh_prov_cb(esp_ble_mesh_prov_cb_event_t event, esp_ble_mesh_prov_cb_param_t *p)
{
    switch (event) {
    case ESP_BLE_MESH_PROVISIONER_RECV_UNPROV_ADV_PKT_EVT: {
        const struct ble_mesh_provisioner_recv_unprov_adv_pkt_param *a = &p->provisioner_recv_unprov_adv_pkt;
        if (!unprov_due(a->dev_uuid)) {
            return;
        }
        srp_mesh_unprov_t u = {
            .addr_type = (uint8_t)(a->addr_type & 1),
            .oob = a->oob_info,
            .bearer = (a->bearer & ESP_BLE_MESH_PROV_GATT) ? SRP_BLE_BEARER_GATT : SRP_BLE_BEARER_ADV,
            .rssi = a->rssi,
        };
        memcpy(u.uuid, a->dev_uuid, 16);
        memcpy(u.addr, a->addr, SRP_BLE_ADDR_LEN);
        scan_item_t it = {.type = SRP_T_MESH_UNPROV};
        it.len = (uint8_t)srp_mesh_unprov_put(it.data, sizeof(it.data), &u);
        push_scan(&it, 0);
        break;
    }
    case ESP_BLE_MESH_PROVISIONER_PROV_COMPLETE_EVT: {
        const struct ble_mesh_provisioner_prov_comp_param *c = &p->provisioner_prov_complete;
        take();
        s_prov_busy = false;
        give();
        prov_event(c->device_uuid, SRP_BLE_PROV_OK, c->unicast_addr, c->element_num);
        break;
    }
    case ESP_BLE_MESH_PROVISIONER_PROV_LINK_CLOSE_EVT: {
        /* After a success the busy flag is already clear. Link close reasons: 0 success,
         * 1 timeout, 2 fail. */
        uint8_t r = p->provisioner_prov_link_close.reason;
        prov_end(r == 1 ? SRP_BLE_PROV_TIMEOUT : r == 2 ? SRP_BLE_PROV_FAILED : SRP_BLE_PROV_CLOSED);
        break;
    }
    case ESP_BLE_MESH_PROVISIONER_ADD_UNPROV_DEV_COMP_EVT:
        if (p->provisioner_add_unprov_dev_comp.err_code) {
            prov_end(SRP_BLE_PROV_FAILED);
        }
        break;
    case ESP_BLE_MESH_PROVISIONER_PROV_DEV_WITH_ADDR_COMP_EVT:
        if (p->provisioner_prov_dev_with_addr_comp.err_code) {
            prov_end(SRP_BLE_PROV_FAILED);
        }
        break;
    case ESP_BLE_MESH_PROVISIONER_PROV_ENABLE_COMP_EVT:
        s_mesh_en_err = p->provisioner_prov_enable_comp.err_code;
        if (s_mesh_en) {
            xSemaphoreGive(s_mesh_en);
        }
        break;
    case ESP_BLE_MESH_PROVISIONER_ADD_LOCAL_APP_KEY_COMP_EVT:
        if (p->provisioner_add_app_key_comp.err_code == 0) {
            bind_local(p->provisioner_add_app_key_comp.app_idx);
        } else {
            ESP_LOGE(TAG, "app key 0 not made: %d", p->provisioner_add_app_key_comp.err_code);
        }
        break;
    default:
        break;
    }
}

static void mesh_ev(uint8_t type, uint8_t op, uint16_t src, uint8_t status, uint8_t flags, const uint8_t *data,
                    size_t len)
{
    ev_item_t *it = &s_big->item_mesh;
    bool with_flags = type == SRP_T_MESH_MSG;
    size_t room = EV_MAX - (with_flags ? SRP_MESH_MSG_EV_HDR : SRP_MESH_CFG_EV_HDR);
    srp_mesh_ev_t e = {.op = op, .src = src, .status = status, .flags = flags,
                       .len = (uint16_t)(len < room ? len : room), .data = data};
    push(it, type, srp_mesh_ev_put(it->data, sizeof(it->data), &e, with_flags));
}

static uint8_t cfg_op_of(uint32_t opcode)
{
    switch (opcode) {
    case ESP_BLE_MESH_MODEL_OP_COMPOSITION_DATA_GET: return SRP_MESH_CFG_COMP_GET;
    case ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD: return SRP_MESH_CFG_APPKEY_ADD;
    case ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND: return SRP_MESH_CFG_MODEL_APP_BIND;
    case ESP_BLE_MESH_MODEL_OP_MODEL_PUB_SET: return SRP_MESH_CFG_MODEL_PUB_SET;
    case ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD: return SRP_MESH_CFG_MODEL_SUB_ADD;
    case ESP_BLE_MESH_MODEL_OP_MODEL_SUB_DELETE: return SRP_MESH_CFG_MODEL_SUB_DEL;
    case ESP_BLE_MESH_MODEL_OP_NODE_RESET: return SRP_MESH_CFG_NODE_RESET;
    case ESP_BLE_MESH_MODEL_OP_DEFAULT_TTL_SET: return SRP_MESH_CFG_TTL_SET;
    case ESP_BLE_MESH_MODEL_OP_MODEL_PUB_GET: return SRP_MESH_CFG_MODEL_PUB_GET;
    case ESP_BLE_MESH_MODEL_OP_SIG_MODEL_SUB_GET:
    case ESP_BLE_MESH_MODEL_OP_VENDOR_MODEL_SUB_GET: return SRP_MESH_CFG_MODEL_SUB_GET;
    default: return 0;
    }
}

static void mesh_cfg_cb(esp_ble_mesh_cfg_client_cb_event_t event, esp_ble_mesh_cfg_client_cb_param_t *p)
{
    if (event == ESP_BLE_MESH_CFG_CLIENT_PUBLISH_EVT || !p->params) {
        return;                         /* a node's unsolicited config status: not reported */
    }
    uint8_t op = cfg_op_of(p->params->opcode);
    uint16_t src = p->params->ctx.addr;
    take();
    bool ours = s_cfg_busy && op == s_cfg_op;
    if (ours) {
        s_cfg_busy = false;
    }
    give();
    if (!ours) {
        return;
    }
    if (event == ESP_BLE_MESH_CFG_CLIENT_TIMEOUT_EVT || p->error_code) {
        mesh_ev(SRP_T_MESH_CFG, op, src, SRP_BLE_MESH_TIMEOUT, 0, NULL, 0);
        return;
    }
    const esp_ble_mesh_cfg_client_common_cb_param_t *st = &p->status_cb;
    uint8_t status = 0;
    uint8_t d[8];
    const uint8_t *data = NULL;
    size_t len = 0;
    switch (op) {
    case SRP_MESH_CFG_COMP_GET: {
        struct net_buf_simple *cd = st->comp_data_status.composition_data;
        if (cd && cd->len) {
            data = cd->data;
            len = cd->len;
            esp_ble_mesh_provisioner_store_node_comp_data(src, cd->data, cd->len);
        }
        break;
    }
    case SRP_MESH_CFG_APPKEY_ADD:
        status = st->appkey_status.status;
        break;
    case SRP_MESH_CFG_MODEL_APP_BIND:
        status = st->model_app_status.status;
        break;
    case SRP_MESH_CFG_MODEL_PUB_SET:
        status = st->model_pub_status.status;
        break;
    case SRP_MESH_CFG_MODEL_PUB_GET:
        status = st->model_pub_status.status;
        srp_put16(d, st->model_pub_status.publish_addr);
        srp_put16(d + 2, st->model_pub_status.app_idx);
        d[4] = st->model_pub_status.ttl;
        d[5] = st->model_pub_status.period;
        d[6] = st->model_pub_status.transmit;
        data = d;
        len = 7;
        break;
    case SRP_MESH_CFG_MODEL_SUB_ADD:
    case SRP_MESH_CFG_MODEL_SUB_DEL:
        status = st->model_sub_status.status;
        break;
    case SRP_MESH_CFG_MODEL_SUB_GET: {
        /* the addresses as the node sent them: u16 each, little-endian */
        struct net_buf_simple *sl = st->model_sub_list.sub_addr;
        status = st->model_sub_list.status;
        if (sl && sl->len) {
            data = sl->data;
            len = sl->len & ~(size_t)1;
        }
        break;
    }
    case SRP_MESH_CFG_NODE_RESET:
        esp_ble_mesh_provisioner_delete_node_with_addr(src);
        break;
    default:
        break;
    }
    mesh_ev(SRP_T_MESH_CFG, op, src, status, 0, data, len);
}

/* The MESH_MSG answer or publication of a Generic OnOff Client callback. */
static void mesh_onoff_cb(esp_ble_mesh_generic_client_cb_event_t event, esp_ble_mesh_generic_client_cb_param_t *p)
{
    if (!p->params) {
        return;
    }
    uint32_t opc = p->params->opcode;
    uint16_t src = p->params->ctx.addr;
    uint8_t op = opc == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET ? SRP_MESH_MSG_ONOFF_SET : SRP_MESH_MSG_ONOFF_GET;
    if (opc != ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_GET && opc != ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET &&
        opc != ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_STATUS) {
        return;
    }
    bool unsolicited = event == ESP_BLE_MESH_GENERIC_CLIENT_PUBLISH_EVT;
    if (!unsolicited) {
        take();
        bool ours = s_msg_busy && s_msg_op == op;
        if (ours) {
            s_msg_busy = false;
        }
        give();
        if (!ours) {
            return;
        }
    }
    if (event == ESP_BLE_MESH_GENERIC_CLIENT_TIMEOUT_EVT || p->error_code) {
        mesh_ev(SRP_T_MESH_MSG, op, src, SRP_BLE_MESH_TIMEOUT, 0, NULL, 0);
        return;
    }
    const esp_ble_mesh_gen_onoff_status_cb_t *s = &p->status_cb.onoff_status;
    uint8_t d[3] = {s->present_onoff, s->op_en ? s->target_onoff : s->present_onoff, s->op_en ? s->remain_time : 0};
    mesh_ev(SRP_T_MESH_MSG, op, src, 0, unsolicited ? SRP_BLE_MESH_UNSOLICITED : 0, d, sizeof(d));
}

/* The MESH_MSG answer or publication of a Health Client callback. */
static void mesh_health_cb(esp_ble_mesh_health_client_cb_event_t event, esp_ble_mesh_health_client_cb_param_t *p)
{
    if (!p->params) {
        return;
    }
    uint32_t opc = p->params->opcode;
    uint16_t src = p->params->ctx.addr;
    /* an answer carries the opcode of the request it answers; a publication its own */
    bool attention = opc == ESP_BLE_MESH_MODEL_OP_ATTENTION_SET || opc == ESP_BLE_MESH_MODEL_OP_ATTENTION_STATUS;
    uint8_t op = attention                                        ? SRP_MESH_MSG_HEALTH_ATTENTION_SET
                 : opc == ESP_BLE_MESH_MODEL_OP_HEALTH_FAULT_TEST  ? SRP_MESH_MSG_HEALTH_FAULT_TEST
                 : opc == ESP_BLE_MESH_MODEL_OP_HEALTH_FAULT_CLEAR ? SRP_MESH_MSG_HEALTH_FAULT_CLEAR
                 : opc == ESP_BLE_MESH_MODEL_OP_HEALTH_CURRENT_STATUS ? SRP_MESH_MSG_HEALTH_CURRENT
                                                                    : SRP_MESH_MSG_HEALTH_FAULT_GET;
    bool unsolicited = event == ESP_BLE_MESH_HEALTH_CLIENT_PUBLISH_EVT;
    if (!unsolicited) {
        take();
        bool ours = s_msg_busy && s_msg_op == op;
        if (ours) {
            s_msg_busy = false;
        }
        give();
        if (!ours) {
            return;
        }
    }
    if (event == ESP_BLE_MESH_HEALTH_CLIENT_TIMEOUT_EVT || p->error_code) {
        mesh_ev(SRP_T_MESH_MSG, op, src, SRP_BLE_MESH_TIMEOUT, 0, NULL, 0);
        return;
    }
    uint8_t d[3 + 32];
    size_t len;
    if (attention) {
        d[0] = p->status_cb.attention_status.attention;
        len = 1;
    } else {
        /* the fault status and the (published) current status have the same shape */
        const esp_ble_mesh_health_fault_status_cb_t *f = opc == ESP_BLE_MESH_MODEL_OP_HEALTH_CURRENT_STATUS
                                                             ? (const esp_ble_mesh_health_fault_status_cb_t *)&p->status_cb.current_status
                                                             : &p->status_cb.fault_status;
        d[0] = f->test_id;
        srp_put16(d + 1, f->company_id);
        len = 3;
        if (f->fault_array) {
            size_t n = f->fault_array->len < sizeof(d) - 3 ? f->fault_array->len : sizeof(d) - 3;
            memcpy(d + 3, f->fault_array->data, n);
            len += n;
        }
    }
    mesh_ev(SRP_T_MESH_MSG, op, src, 0, unsolicited ? SRP_BLE_MESH_UNSOLICITED : 0, d, len);
}

/* Called by the mode task every turn. */
static void mesh_tick(void)
{
    take();
    bool late = s_prov_busy && (int32_t)(now_ms() - s_prov_deadline) >= 0;
    uint8_t uuid[16];
    memcpy(uuid, s_prov_uuid, 16);
    give();
    if (!late) {
        return;
    }
    esp_ble_mesh_device_delete_t del = {.flag = DEL_DEV_UUID_FLAG};
    memcpy(del.uuid, uuid, 16);
    esp_ble_mesh_provisioner_delete_dev(&del);
    prov_end(SRP_BLE_PROV_TIMEOUT);
}

static void mesh_down(bool erase)
{
    esp_ble_mesh_deinit_param_t p = {.erase_flash = erase};
    esp_err_t e = esp_ble_mesh_deinit(&p);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "mesh deinit: %s", esp_err_to_name(e));
    }
    take();
    s_mesh_on = false;
    s_prov_busy = s_cfg_busy = s_msg_busy = false;
    give();
    free(s_prov);
    s_prov = NULL;
}

#endif /* CONFIG_C5R_MODE_BLE_MESH */

/* ---------------------------------------------------------------- handlers */

static bool mesh_holds_radio(void)
{
#if CONFIG_C5R_MODE_BLE_MESH
    return mesh_on();
#else
    return false;
#endif
}

/* The checks every GATT request starts with. */
static int gatt_ready(svc_t *s)
{
    if (!c5r_mode_running(SRP_MODE_BLE)) {
        return SRP_ERR_MODE;
    }
    if (mesh_holds_radio()) {
        return busy(s, "the mesh has the radio (MESH_STOP)");
    }
    return SRP_OK;
}

static int h_scan(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = gatt_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_ble_scan_t sc;
    if (!srp_ble_scan_get(req->payload, req->len, &sc)) {
        return bad(s, "scan: on 0/1, flags 0-3, seconds, min RSSI");
    }
    take();
    bool was = s_scanning;
    bool paused = s_scan_paused;
    bool connecting = s_conn_state == CONN_CONNECTING;
    s_scanning = false;
    s_scan_paused = false;
    give();
    if (was && !paused) {
        ble_gap_disc_cancel();
    }
    if (was) {
        scan_done(SRP_BLE_SCAN_END_STOPPED);
    }
    *rsp_len = 0;
    if (!sc.on) {
        return SRP_OK;
    }
    take();
    s_scan = sc;
    s_scan_end_ms = sc.duration_s ? now_ms() + (uint32_t)sc.duration_s * 1000u : 0;
    s_scanning = true;
    s_scan_paused = connecting;     /* starts once the connection is made */
    give();
    if (connecting) {
        return SRP_OK;
    }
    int e = scan_begin(sc.duration_s ? (int32_t)sc.duration_s * 1000 : BLE_HS_FOREVER);
    if (e != 0) {
        take();
        s_scanning = false;
        give();
        return fail_rc(s, "scan refused", e);
    }
    return SRP_OK;
}

static int h_connect(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = gatt_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_ble_connect_t c;
    if (!srp_ble_connect_get(req->payload, req->len, &c)) {
        return bad(s, "connect: addr type 0/1, addr, timeout, MTU 0 or 23-517");
    }
    uint16_t timeout = c.timeout_ms ? c.timeout_ms : SRP_BLE_CONNECT_TIMEOUT_DEFAULT;
    uint16_t mtu = c.mtu ? c.mtu : SRP_BLE_MTU_DEFAULT;
    take();
    if (s_conn_state != CONN_IDLE) {
        give();
        return busy(s, "one connection at a time");
    }
    s_conn_state = CONN_CONNECTING;
    s_peer_type = c.addr_type;
    memcpy(s_peer, c.addr, SRP_BLE_ADDR_LEN);
    s_mtu = ATT_MTU_MIN;
    bool pause = s_scanning && !s_scan_paused;
    if (pause) {
        s_scan_paused = true;
    }
    give();
    if (pause) {
        ble_gap_disc_cancel();
    }
    ble_att_set_preferred_mtu(mtu);
    ble_addr_t peer = {.type = c.addr_type};
    memcpy(peer.val, c.addr, SRP_BLE_ADDR_LEN);
    int e = ble_gap_connect(s_own_type, &peer, timeout, NULL, gap_conn_cb, NULL);
    if (e != 0) {
        take();
        s_conn_state = CONN_IDLE;
        give();
        scan_resume();
        return fail_rc(s, "connect refused", e);
    }
    *rsp_len = 0;
    return SRP_OK;
}

static int h_disconnect(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    (void)rsp;
    (void)cap;
    int rc = gatt_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    take();
    int st = s_conn_state;
    uint16_t h = s_conn_handle;
    if (st == CONN_CONNECTING) {
        s_conn_state = CONN_IDLE;   /* gap_conn_cb ignores what the cancelled attempt reports */
    }
    give();
    *rsp_len = 0;
    if (st == CONN_IDLE) {
        return no_mode(s, "not connected");
    }
    if (st == CONN_CONNECTING) {
        ble_gap_conn_cancel();
        conn_event(&s_big->item_link, SRP_BLE_CONN_FAILED, 0);
        scan_resume();
        return SRP_OK;
    }
    int e = ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);
    return e == 0 || e == BLE_HS_ENOTCONN ? SRP_OK : fail_rc(s, "disconnect refused", e);
}

/* The connection handle when connected (MTU exchanged), else answers SRP_ERR_MODE. */
static int need_conn(svc_t *s, uint16_t *h, uint16_t *mtu)
{
    take();
    bool up = s_conn_state == CONN_UP;
    *h = s_conn_handle;
    if (mtu) {
        *mtu = s_mtu;
    }
    give();
    return up ? SRP_OK : no_mode(s, "not connected");
}

static int h_discover(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    (void)rsp;
    (void)cap;
    uint16_t h;
    int rc = gatt_ready(s);
    if (rc == SRP_OK) {
        rc = need_conn(s, &h, NULL);
    }
    if (rc != SRP_OK) {
        return rc;
    }
    take();
    if (s_disc_busy) {
        give();
        return busy(s, "a discovery runs");
    }
    s_disc_busy = true;
    give();
    s_n_svcs = s_svc_i = s_n_chrs = s_chr_i = s_disc_count = 0;
    s_disc_over = false;
    int e = ble_gattc_disc_all_svcs(h, svc_cb, NULL);
    if (e != 0) {
        take();
        s_disc_busy = false;
        give();
        return fail_rc(s, "discovery refused", e);
    }
    *rsp_len = 0;
    return SRP_OK;
}

/* Take the one read-or-write slot. */
static bool rw_take(uint16_t handle)
{
    take();
    bool free_ = !s_rw_busy;
    if (free_) {
        s_rw_busy = true;
        s_rw_handle = handle;
        s_read_len = 0;
    }
    give();
    return free_;
}

static int h_read(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    uint16_t conn, handle;
    int rc = gatt_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_ble_handle_get(req->payload, req->len, &handle) || handle == 0) {
        return bad(s, "read: an attribute handle");
    }
    rc = need_conn(s, &conn, NULL);
    if (rc != SRP_OK) {
        return rc;
    }
    if (!rw_take(handle)) {
        return busy(s, "a read or write waits");
    }
    int e = ble_gattc_read_long(conn, handle, 0, read_cb, NULL);
    if (e != 0) {
        rw_free();
        return fail_rc(s, "read refused", e);
    }
    *rsp_len = 0;
    return SRP_OK;
}

static int h_write(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    uint16_t conn, mtu;
    srp_ble_value_t v;
    int rc = gatt_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_ble_write_get(req->payload, req->len, &v) || v.handle == 0) {
        return bad(s, "write: handle, flags 0/1, 1-512 bytes");
    }
    rc = need_conn(s, &conn, &mtu);
    if (rc != SRP_OK) {
        return rc;
    }
    *rsp_len = 0;
    if (v.flags & SRP_BLE_WRITE_NO_RSP) {
        if (v.len > mtu - 3) {
            return bad(s, "without response: at most MTU - 3 bytes");
        }
        int e = ble_gattc_write_no_rsp_flat(conn, v.handle, v.data, v.len);
        if (e != 0) {
            return fail_rc(s, "write refused", e);
        }
        ev_item_t *it = &s_big->item_link;
        srp_ble_value_t r = {.handle = v.handle, .status = 0};
        push(it, SRP_T_BLE_WRITE, srp_ble_write_ev_put(it->data, sizeof(it->data), &r));
        return SRP_OK;
    }
    if (!rw_take(v.handle)) {
        return busy(s, "a read or write waits");
    }
    int e;
    if (v.len <= mtu - 3) {
        e = ble_gattc_write_flat(conn, v.handle, v.data, v.len, write_cb, NULL);
    } else {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(v.data, v.len);
        e = om ? ble_gattc_write_long(conn, v.handle, 0, om, write_cb, NULL) : BLE_HS_ENOMEM;   /* consumes om */
    }
    if (e != 0) {
        rw_free();
        return fail_rc(s, "write refused", e);
    }
    return SRP_OK;
}

/* The controller's level nearest to dbm and not above it: -24 to +18 dBm in 3 dB steps, then
 * +20 (esp_power_level_t counts them from ESP_PWR_LVL_N24). */
static esp_power_level_t tx_level(int dbm, int8_t *applied)
{
    if (dbm >= 20) {
        *applied = 20;
        return ESP_PWR_LVL_P20;
    }
    if (dbm < SRP_BLE_TX_MIN_DBM) {
        dbm = SRP_BLE_TX_MIN_DBM;
    }
    int idx = (dbm - SRP_BLE_TX_MIN_DBM) / 3;
    if (idx > ESP_PWR_LVL_P18) {
        idx = ESP_PWR_LVL_P18;
    }
    *applied = (int8_t)(SRP_BLE_TX_MIN_DBM + 3 * idx);
    return (esp_power_level_t)idx;
}

static esp_err_t set_tx(int dbm)
{
    int8_t applied;
    esp_power_level_t lvl = tx_level(dbm, &applied);
    esp_err_t e = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, lvl);
    if (e == ESP_OK) {
        esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, lvl);
        esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_SCAN, lvl);
        s_tx_dbm = applied;
    }
    return e;
}

static int h_info(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (!c5r_mode_running(SRP_MODE_BLE)) {
        return SRP_ERR_MODE;
    }
    if (req->len >= 1) {
        int dbm = (int8_t)req->payload[0];
        if (dbm < SRP_BLE_TX_MIN_DBM || dbm > SRP_BLE_TX_MAX_DBM) {
            return bad(s, "transmit power: -24 to +20 dBm");
        }
        if (s->region != SRP_REGION_LAB && dbm > SRP_BLE_TX_US_CA_MAX_DBM) {
            dbm = SRP_BLE_TX_US_CA_MAX_DBM;
        }
        if (set_tx(dbm) != ESP_OK) {
            svc_err_text(s, "the controller refused the power");
            return SRP_ERR_INTERNAL;
        }
    }
    srp_ble_info_t i = {.tx_dbm = s_tx_dbm, .sent = load(&s_stats.sent), .dropped = load(&s_stats.dropped)};
    memcpy(i.addr, s_own_addr, SRP_BLE_ADDR_LEN);
    take();
    if (s_scanning) {
        i.flags |= SRP_BLE_INFO_SCANNING;
    }
    if (s_conn_state == CONN_UP || s_conn_state == CONN_MTU) {
        i.flags |= SRP_BLE_INFO_CONNECTED;
    } else if (s_conn_state == CONN_CONNECTING) {
        i.flags |= SRP_BLE_INFO_CONNECTING;
    }
#if CONFIG_C5R_MODE_BLE_MESH
    if (s_mesh_on) {
        i.flags |= SRP_BLE_INFO_MESH;
    }
#endif
    i.conn_handle = s_conn_state == CONN_IDLE ? 0xFFFF : s_conn_handle;
    i.mtu = s_mtu;
    if (s_conn_state != CONN_IDLE) {
        i.peer_type = s_peer_type;
        memcpy(i.peer, s_peer, SRP_BLE_ADDR_LEN);
    }
    give();
    *rsp_len = srp_ble_info_put(rsp, cap, &i);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

#if CONFIG_C5R_MODE_BLE_MESH

/* The checks every mesh request but MESH_START starts with. */
static int mesh_ready(svc_t *s)
{
    if (!c5r_mode_running(SRP_MODE_BLE)) {
        return SRP_ERR_MODE;
    }
    return mesh_on() ? SRP_OK : no_mode(s, "mesh not started (MESH_START)");
}

/* MESH_START hands the radio to the mesh: end the scan, the connection and whatever runs on it. */
static void gatt_quiet(void)
{
    take();
    bool scanning = s_scanning, paused = s_scan_paused;
    int st = s_conn_state;
    uint16_t h = s_conn_handle;
    s_scanning = s_scan_paused = false;
    if (st == CONN_CONNECTING) {
        s_conn_state = CONN_IDLE;
    }
    give();
    if (scanning) {
        if (!paused) {
            ble_gap_disc_cancel();
        }
        scan_done(SRP_BLE_SCAN_END_STOPPED);
    }
    if (st == CONN_CONNECTING) {
        ble_gap_conn_cancel();
        conn_event(&s_big->item_link, SRP_BLE_CONN_FAILED, 0);
    } else if (st != CONN_IDLE) {
        ble_gap_terminate(h, BLE_ERR_REM_USER_CONN_TERM);   /* BLE_CONN state 0 follows */
    }
}

static int started_reply(uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    srp_mesh_started_t m = {
        .own_addr = esp_ble_mesh_get_primary_element_address(),
        .nodes = esp_ble_mesh_provisioner_get_prov_node_count(),
        .iv_index = mesh_iv_index(),
    };
    *rsp_len = srp_mesh_started_put(rsp, cap, &m);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

/* Register the mesh callbacks and start the stack with s_prov. SRP_OK, or the error with its text. */
static int mesh_up(svc_t *s)
{
    if (esp_ble_mesh_register_prov_callback(mesh_prov_cb) != ESP_OK ||
        esp_ble_mesh_register_config_client_callback(mesh_cfg_cb) != ESP_OK ||
        esp_ble_mesh_register_health_client_callback(mesh_health_cb) != ESP_OK ||
        esp_ble_mesh_register_generic_client_callback(mesh_onoff_cb) != ESP_OK) {
        svc_err_text(s, "mesh callbacks refused");
        return SRP_ERR_INTERNAL;
    }
    esp_err_t e = esp_ble_mesh_init(s_prov, &s_comp);
    if (e != ESP_OK) {
        char why[48];
        snprintf(why, sizeof(why), "mesh init failed: %.28s", esp_err_to_name(e));
        svc_err_text(s, why);
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}

static int h_mesh_start(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (!c5r_mode_running(SRP_MODE_BLE)) {
        return SRP_ERR_MODE;
    }
    srp_mesh_start_t m;
    if (!srp_mesh_start_get(req->payload, req->len, &m)) {
        return bad(s, "mesh start: own unicast address, flags 0/1");
    }
    if (mesh_on()) {
        if (m.flags & SRP_BLE_MESH_FRESH) {
            return busy(s, "the mesh runs: MESH_STOP first");
        }
        return started_reply(rsp, cap, rsp_len);
    }
    gatt_quiet();
    if (!s_mesh_en) {
        s_mesh_en = xSemaphoreCreateBinary();
        if (!s_mesh_en) {
            svc_err_text(s, "no memory");
            return SRP_ERR_INTERNAL;
        }
    }
    uint16_t own = m.own_addr ? m.own_addr : 0x0001;
    /* The provisioner's own device UUID: a fixed prefix and the Bluetooth address. */
    memset(s_mesh_uuid, 0, sizeof(s_mesh_uuid));
    memcpy(s_mesh_uuid, "SNTL", 4);
    memcpy(s_mesh_uuid + 4, s_own_addr, SRP_BLE_ADDR_LEN);
    /* prov_unicast_addr is const in esp_ble_mesh_prov_t: build it in fresh memory */
    free(s_prov);
    s_prov = malloc(sizeof(*s_prov));
    if (!s_prov) {
        svc_err_text(s, "no memory");
        return SRP_ERR_INTERNAL;
    }
    memcpy(s_prov, &(esp_ble_mesh_prov_t){.prov_uuid = s_mesh_uuid, .prov_unicast_addr = own,
                                           .prov_start_address = (uint16_t)(own + 1)},
           sizeof(*s_prov));
    memset(s_unprov_seen, 0, sizeof(s_unprov_seen));
    int rc = mesh_up(s);
    if (rc == SRP_OK && (m.flags & SRP_BLE_MESH_FRESH)) {
        /* Forget the stored network. esp_ble_mesh_provisioner_direct_erase_settings() cannot run
         * before esp_ble_mesh_init() on NimBLE (the stack's task does not exist yet: it asserts),
         * so erase the way MESH_STOP does, through deinit, and start again. */
        esp_ble_mesh_deinit_param_t dp = {.erase_flash = true};
        esp_err_t e = esp_ble_mesh_deinit(&dp);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "mesh deinit to erase: %s", esp_err_to_name(e));
            mesh_down(false);
            svc_err_text(s, "could not erase the stored network");
            return SRP_ERR_INTERNAL;
        }
        rc = mesh_up(s);
    }
    if (rc != SRP_OK) {
        free(s_prov);
        s_prov = NULL;
        return rc;
    }
    take();
    s_mesh_on = true;
    s_prov_busy = s_cfg_busy = s_msg_busy = false;
    give();
    xSemaphoreTake(s_mesh_en, 0);           /* forget a stale completion */
    esp_err_t e = esp_ble_mesh_provisioner_prov_enable(ESP_BLE_MESH_PROV_ADV | ESP_BLE_MESH_PROV_GATT);
    if (e == ESP_OK && (xSemaphoreTake(s_mesh_en, pdMS_TO_TICKS(MESH_ENABLE_WAIT_MS)) != pdTRUE || s_mesh_en_err)) {
        e = ESP_FAIL;
    }
    if (e != ESP_OK) {
        mesh_down(false);
        svc_err_text(s, "provisioning would not start");
        return SRP_ERR_INTERNAL;
    }
    /* Net key 0 exists now (a new network makes it in provisioner enable). App key 0 is made once,
     * the first time, and bound to the Health and OnOff clients when made; a stored network
     * brings its key back, and binding again is harmless. */
    if (esp_ble_mesh_provisioner_get_local_app_key(NET_IDX, 0) == NULL) {
        esp_ble_mesh_provisioner_add_local_app_key(NULL, NET_IDX, 0);   /* random */
    } else {
        bind_local(0);
    }
    ESP_LOGI(TAG, "mesh on, own address 0x%04x, %u nodes", esp_ble_mesh_get_primary_element_address(),
             (unsigned)esp_ble_mesh_provisioner_get_prov_node_count());
    return started_reply(rsp, cap, rsp_len);
}

static int h_mesh_stop(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = mesh_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    uint8_t flags = req->len >= 1 ? req->payload[0] : 0;
    if (flags & ~SRP_BLE_MESH_ERASE) {
        return bad(s, "mesh stop: flags 0/1");
    }
    mesh_down((flags & SRP_BLE_MESH_ERASE) != 0);
    *rsp_len = 0;
    return SRP_OK;
}

static int h_mesh_prov(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = mesh_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_mesh_prov_t p;
    if (!srp_mesh_prov_get(req->payload, req->len, &p)) {
        return bad(s, "prov: uuid, addr, type 0/1, bearer 1/2, unicast, OOB");
    }
    if (p.unicast && esp_ble_mesh_provisioner_get_node_with_addr(p.unicast)) {
        return bad(s, "that unicast address is taken");
    }
    take();
    if (s_prov_busy) {
        give();
        return busy(s, "a provisioning runs");
    }
    s_prov_busy = true;
    memcpy(s_prov_uuid, p.uuid, 16);
    s_prov_deadline = now_ms() + PROV_TIMEOUT_MS;
    give();
    esp_ble_mesh_prov_bearer_t bearer = p.bearer == SRP_BLE_BEARER_GATT ? ESP_BLE_MESH_PROV_GATT : ESP_BLE_MESH_PROV_ADV;
    esp_err_t e;
    if (p.unicast) {
        e = esp_ble_mesh_provisioner_prov_device_with_addr(p.uuid, p.addr, (esp_ble_mesh_addr_type_t)p.addr_type, bearer,
                                                           p.oob, p.unicast);
    } else {
        /* The stack picks the next free address. Only with START_PROV_NOW, so no device waits in
         * the stack's queue, where its beacons would no longer be reported. */
        esp_ble_mesh_unprov_dev_add_t add = {.addr_type = (esp_ble_mesh_addr_type_t)p.addr_type, .oob_info = p.oob,
                                             .bearer = bearer};
        memcpy(add.addr, p.addr, SRP_BLE_ADDR_LEN);
        memcpy(add.uuid, p.uuid, 16);
        e = esp_ble_mesh_provisioner_add_unprov_dev(
            &add, ADD_DEV_RM_AFTER_PROV_FLAG | ADD_DEV_START_PROV_NOW_FLAG | ADD_DEV_FLUSHABLE_DEV_FLAG);
    }
    if (e != ESP_OK) {
        take();
        s_prov_busy = false;
        give();
        svc_err_text(s, "provisioning refused");
        return SRP_ERR_INTERNAL;
    }
    *rsp_len = 0;
    return SRP_OK;
}

static int h_mesh_nodes(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    int rc = mesh_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    if (req->len < 2 || cap < SRP_MESH_NODES_HDR) {
        return bad(s, "nodes: u16 first index");
    }
    uint16_t first = srp_get16(req->payload);
    const esp_ble_mesh_node_t **tab = esp_ble_mesh_provisioner_get_node_table_entry();
    size_t room = (cap - SRP_MESH_NODES_HDR) / SRP_MESH_NODE_LEN;
    if (room > 255) {
        room = 255;
    }
    uint16_t total = 0;
    size_t n = 0;
    for (int i = 0; tab && i < CONFIG_BLE_MESH_MAX_PROV_NODES; i++) {
        const esp_ble_mesh_node_t *nd = tab[i];
        if (!nd) {
            continue;
        }
        if (total >= first && n < room) {
            srp_mesh_node_t r = {.unicast = nd->unicast_addr, .elements = nd->element_num,
                                 .flags = nd->comp_data && nd->comp_length ? 1 : 0, .net_idx = nd->net_idx};
            memcpy(r.uuid, nd->dev_uuid, 16);
            memcpy(r.dev_key_hint, nd->dev_key, 2);
            srp_mesh_node_put(rsp + SRP_MESH_NODES_HDR + n * SRP_MESH_NODE_LEN, SRP_MESH_NODE_LEN, &r);
            n++;
        }
        total++;
    }
    srp_put16(rsp, total);
    rsp[2] = (uint8_t)n;
    *rsp_len = SRP_MESH_NODES_HDR + n * SRP_MESH_NODE_LEN;
    return SRP_OK;
}

static void common_param(esp_ble_mesh_client_common_param_t *c, esp_ble_mesh_model_t *model, uint32_t opcode,
                         uint16_t net_idx, uint16_t app_idx, uint16_t dst)
{
    memset(c, 0, sizeof(*c));
    c->opcode = opcode;
    c->model = model;
    c->ctx.net_idx = net_idx;
    c->ctx.app_idx = app_idx;
    c->ctx.addr = dst;
    c->ctx.send_ttl = ESP_BLE_MESH_TTL_DEFAULT;
    c->msg_timeout = MESH_MSG_TIMEOUT_MS;
}

static int h_mesh_cfg(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = mesh_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_mesh_req_t r;
    if (!srp_mesh_req_get(req->payload, req->len, &r, false)) {
        return bad(s, "cfg: op 1-10, node address, its parameters");
    }
    esp_ble_mesh_node_t *node = esp_ble_mesh_provisioner_get_node_with_addr(r.dst);
    if (!node || node->unicast_addr != r.dst) {
        return bad(s, "no node with that primary address");
    }
    const uint8_t *q = r.params;
    esp_ble_mesh_cfg_client_get_state_t get;
    esp_ble_mesh_cfg_client_set_state_t set;
    memset(&get, 0, sizeof(get));
    memset(&set, 0, sizeof(set));
    uint32_t opcode = 0;
    bool is_get = false;
    switch (r.op) {
    case SRP_MESH_CFG_COMP_GET:
        opcode = ESP_BLE_MESH_MODEL_OP_COMPOSITION_DATA_GET;
        get.comp_data_get.page = 0;
        is_get = true;
        break;
    case SRP_MESH_CFG_APPKEY_ADD: {
        uint16_t net_idx = srp_get16(q), app_idx = srp_get16(q + 2);
        const uint8_t *key = esp_ble_mesh_provisioner_get_local_app_key(net_idx, app_idx);
        if (!key) {
            return bad(s, "the C5 has no app key of that index");
        }
        opcode = ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD;
        set.app_key_add.net_idx = net_idx;
        set.app_key_add.app_idx = app_idx;
        memcpy(set.app_key_add.app_key, key, 16);
        break;
    }
    case SRP_MESH_CFG_MODEL_APP_BIND:
        opcode = ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND;
        set.model_app_bind.element_addr = srp_get16(q);
        set.model_app_bind.model_app_idx = srp_get16(q + 2);
        set.model_app_bind.model_id = srp_get16(q + 4);
        set.model_app_bind.company_id = srp_get16(q + 6);
        break;
    case SRP_MESH_CFG_MODEL_PUB_SET:
        opcode = ESP_BLE_MESH_MODEL_OP_MODEL_PUB_SET;
        set.model_pub_set.element_addr = srp_get16(q);
        set.model_pub_set.publish_addr = srp_get16(q + 2);
        set.model_pub_set.publish_app_idx = srp_get16(q + 4);
        set.model_pub_set.cred_flag = false;
        set.model_pub_set.publish_ttl = q[6];
        set.model_pub_set.publish_period = q[7];
        set.model_pub_set.publish_retransmit = q[8];
        set.model_pub_set.model_id = srp_get16(q + 9);
        set.model_pub_set.company_id = srp_get16(q + 11);
        break;
    case SRP_MESH_CFG_MODEL_SUB_ADD:
        opcode = ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD;
        set.model_sub_add.element_addr = srp_get16(q);
        set.model_sub_add.sub_addr = srp_get16(q + 2);
        set.model_sub_add.model_id = srp_get16(q + 4);
        set.model_sub_add.company_id = srp_get16(q + 6);
        break;
    case SRP_MESH_CFG_MODEL_SUB_DEL:
        opcode = ESP_BLE_MESH_MODEL_OP_MODEL_SUB_DELETE;
        set.model_sub_delete.element_addr = srp_get16(q);
        set.model_sub_delete.sub_addr = srp_get16(q + 2);
        set.model_sub_delete.model_id = srp_get16(q + 4);
        set.model_sub_delete.company_id = srp_get16(q + 6);
        break;
    case SRP_MESH_CFG_NODE_RESET:
        opcode = ESP_BLE_MESH_MODEL_OP_NODE_RESET;
        break;
    case SRP_MESH_CFG_TTL_SET:
        opcode = ESP_BLE_MESH_MODEL_OP_DEFAULT_TTL_SET;
        set.default_ttl_set.ttl = q[0];
        break;
    case SRP_MESH_CFG_MODEL_PUB_GET:
        opcode = ESP_BLE_MESH_MODEL_OP_MODEL_PUB_GET;
        get.model_pub_get.element_addr = srp_get16(q);
        get.model_pub_get.model_id = srp_get16(q + 2);
        get.model_pub_get.company_id = srp_get16(q + 4);
        is_get = true;
        break;
    case SRP_MESH_CFG_MODEL_SUB_GET:
        if (srp_get16(q + 4) == SRP_BLE_COMPANY_SIG) {
            opcode = ESP_BLE_MESH_MODEL_OP_SIG_MODEL_SUB_GET;
            get.sig_model_sub_get.element_addr = srp_get16(q);
            get.sig_model_sub_get.model_id = srp_get16(q + 2);
        } else {
            opcode = ESP_BLE_MESH_MODEL_OP_VENDOR_MODEL_SUB_GET;
            get.vnd_model_sub_get.element_addr = srp_get16(q);
            get.vnd_model_sub_get.model_id = srp_get16(q + 2);
            get.vnd_model_sub_get.company_id = srp_get16(q + 4);
        }
        is_get = true;
        break;
    default:
        return bad(s, "unknown cfg op");
    }
    take();
    if (s_cfg_busy) {
        give();
        return busy(s, "a config message waits");
    }
    s_cfg_busy = true;
    s_cfg_op = r.op;
    give();
    esp_ble_mesh_client_common_param_t c;
    common_param(&c, s_cfg_cli.model, opcode, node->net_idx, ESP_BLE_MESH_KEY_DEV, r.dst);
    esp_err_t e = is_get ? esp_ble_mesh_config_client_get_state(&c, &get) : esp_ble_mesh_config_client_set_state(&c, &set);
    if (e != ESP_OK) {
        take();
        s_cfg_busy = false;
        give();
        svc_err_text(s, "config message refused");
        return SRP_ERR_INTERNAL;
    }
    *rsp_len = 0;
    return SRP_OK;
}

static int h_mesh_msg(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = mesh_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_mesh_req_t r;
    if (!srp_mesh_req_get(req->payload, req->len, &r, true)) {
        return bad(s, "msg: op 1-7, address, app key index, parameters");
    }
    if (!esp_ble_mesh_provisioner_get_local_app_key(NET_IDX, r.app_idx)) {
        return bad(s, "the C5 has no app key of that index");
    }
    bool acked = r.op != SRP_MESH_MSG_ONOFF_SET_UNACK;
    if (acked) {
        take();
        if (s_msg_busy) {
            give();
            return busy(s, "an acknowledged message waits");
        }
        s_msg_busy = true;
        s_msg_op = r.op;
        give();
    }
    esp_ble_mesh_client_common_param_t c;
    esp_err_t e = ESP_FAIL;
    switch (r.op) {
    case SRP_MESH_MSG_ONOFF_GET: {
        esp_ble_mesh_generic_client_get_state_t g;
        memset(&g, 0, sizeof(g));
        common_param(&c, s_onoff_cli.model, ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_GET, NET_IDX, r.app_idx, r.dst);
        e = esp_ble_mesh_generic_client_get_state(&c, &g);
        break;
    }
    case SRP_MESH_MSG_ONOFF_SET:
    case SRP_MESH_MSG_ONOFF_SET_UNACK: {
        esp_ble_mesh_generic_client_set_state_t st;
        memset(&st, 0, sizeof(st));
        st.onoff_set.op_en = false;
        st.onoff_set.onoff = r.params[0] ? 1 : 0;
        st.onoff_set.tid = ++s_tid;
        common_param(&c, s_onoff_cli.model,
                     acked ? ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET : ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET_UNACK, NET_IDX,
                     r.app_idx, r.dst);
        e = esp_ble_mesh_generic_client_set_state(&c, &st);
        break;
    }
    case SRP_MESH_MSG_HEALTH_FAULT_GET: {
        esp_ble_mesh_health_client_get_state_t g;
        memset(&g, 0, sizeof(g));
        g.fault_get.company_id = srp_get16(r.params);
        common_param(&c, s_health_cli.model, ESP_BLE_MESH_MODEL_OP_HEALTH_FAULT_GET, NET_IDX, r.app_idx, r.dst);
        e = esp_ble_mesh_health_client_get_state(&c, &g);
        break;
    }
    case SRP_MESH_MSG_HEALTH_ATTENTION_SET: {
        esp_ble_mesh_health_client_set_state_t st;
        memset(&st, 0, sizeof(st));
        st.attention_set.attention = r.params[0];
        common_param(&c, s_health_cli.model, ESP_BLE_MESH_MODEL_OP_ATTENTION_SET, NET_IDX, r.app_idx, r.dst);
        e = esp_ble_mesh_health_client_set_state(&c, &st);
        break;
    }
    case SRP_MESH_MSG_HEALTH_FAULT_TEST: {
        esp_ble_mesh_health_client_set_state_t st;
        memset(&st, 0, sizeof(st));
        st.fault_test.test_id = r.params[0];
        st.fault_test.company_id = srp_get16(r.params + 1);
        common_param(&c, s_health_cli.model, ESP_BLE_MESH_MODEL_OP_HEALTH_FAULT_TEST, NET_IDX, r.app_idx, r.dst);
        e = esp_ble_mesh_health_client_set_state(&c, &st);
        break;
    }
    case SRP_MESH_MSG_HEALTH_FAULT_CLEAR: {
        esp_ble_mesh_health_client_set_state_t st;
        memset(&st, 0, sizeof(st));
        st.fault_clear.company_id = srp_get16(r.params);
        common_param(&c, s_health_cli.model, ESP_BLE_MESH_MODEL_OP_HEALTH_FAULT_CLEAR, NET_IDX, r.app_idx, r.dst);
        e = esp_ble_mesh_health_client_set_state(&c, &st);
        break;
    }
    default:
        break;
    }
    if (e != ESP_OK) {
        if (acked) {
            take();
            s_msg_busy = false;
            give();
        }
        svc_err_text(s, "mesh message refused");
        return SRP_ERR_INTERNAL;
    }
    *rsp_len = 0;
    return SRP_OK;
}

static int h_mesh_admin(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    int rc = mesh_ready(s);
    if (rc != SRP_OK) {
        return rc;
    }
    if (req->len < 1) {
        return bad(s, "admin: op 1 keys or 2 node delete");
    }
    if (req->payload[0] == SRP_MESH_ADMIN_KEYS) {
        srp_mesh_keys_t k = {.iv_index = mesh_iv_index(), .own_addr = esp_ble_mesh_get_primary_element_address()};
        const uint8_t *nk = esp_ble_mesh_provisioner_get_local_net_key(NET_IDX);
        const uint8_t *ak = esp_ble_mesh_provisioner_get_local_app_key(NET_IDX, 0);
        if (nk) {
            memcpy(k.net_key, nk, 16);
        }
        if (ak) {
            memcpy(k.app_key, ak, 16);
        }
        *rsp_len = srp_mesh_keys_put(rsp, cap, &k);
        return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
    }
    if (req->payload[0] == SRP_MESH_ADMIN_NODE_DEL) {
        if (req->len < 3) {
            return bad(s, "node delete: u16 unicast address");
        }
        uint16_t a = srp_get16(req->payload + 1);
        if (!ESP_BLE_MESH_ADDR_IS_UNICAST(a) || !esp_ble_mesh_provisioner_get_node_with_addr(a)) {
            return bad(s, "no such node");
        }
        if (esp_ble_mesh_provisioner_delete_node_with_addr(a) != ESP_OK) {
            svc_err_text(s, "node delete refused");
            return SRP_ERR_INTERNAL;
        }
        *rsp_len = 0;
        return SRP_OK;
    }
    return bad(s, "admin: op 1 keys or 2 node delete");
}

#else /* !CONFIG_C5R_MODE_BLE_MESH */

static int h_mesh_absent(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    if (!c5r_mode_running(SRP_MODE_BLE)) {
        return SRP_ERR_MODE;
    }
    svc_err_text(s, "mesh not built into this firmware");
    return SRP_ERR_UNSUPPORTED;
}

#endif /* CONFIG_C5R_MODE_BLE_MESH */

/* ---------------------------------------------------------------- the mode task */

static void emit_scan(const scan_item_t *it)
{
    if (it->type == SRP_T_BLE_SCAN && it->data[0] == SRP_BLE_SCAN_EV_DONE) {
        /* the counters as they stand now, after every report queued before it */
        uint8_t buf[16];
        srp_ble_scan_ev_t e;
        if (srp_ble_scan_ev_get(it->data, it->len, &e)) {
            e.sent = load(&s_stats.sent);
            e.dropped = load(&s_stats.dropped);
            size_t n = srp_ble_scan_ev_put(buf, sizeof(buf), &e);
            svc_event(s_svc, SRP_T_BLE_SCAN, buf, n);
        }
        /* the counters are per scan: the next one starts from zero */
        __atomic_store_n(&s_stats.sent, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&s_stats.dropped, 0, __ATOMIC_RELAXED);
        return;
    }
    if (svc_event(s_svc, it->type, it->data, it->len) == 0) {
        count(&s_stats.sent);
    } else {
        count(&s_stats.dropped);
    }
}

static void mode_task(void *arg)
{
    (void)arg;
    ev_item_t *ev = &s_big->item_task;
    scan_item_t sc;
    while (!s_stop) {
        if (xQueueReceive(s_qev, ev, pdMS_TO_TICKS(TURN_MS)) == pdTRUE) {
            if (svc_event(s_svc, ev->type, ev->data, ev->len) != 0) {
                count(&s_stats.ev_dropped);
            }
        }
        for (int i = 0; i < SCAN_BATCH && !s_stop && xQueueReceive(s_qscan, &sc, 0) == pdTRUE; i++) {
            emit_scan(&sc);
        }
#if CONFIG_C5R_MODE_BLE_MESH
        if (!s_stop) {
            mesh_tick();
        }
#endif
    }
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);                  /* holds nothing now: stop() frees the rest */
}

/* ---------------------------------------------------------------- lifecycle */

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    if (ble_hs_id_infer_auto(0, &s_own_type) != 0) {
        s_own_type = BLE_OWN_ADDR_PUBLIC;
    }
    if (ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, s_own_addr, NULL) != 0) {
        ble_hs_id_copy_addr(BLE_ADDR_RANDOM, s_own_addr, NULL);
    }
    xSemaphoreGive(s_sync);
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "host reset, reason %d", reason);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();                  /* returns once nimble_port_stop() runs */
    nimble_port_freertos_deinit();
}

static void reset_state(void)
{
    s_scanning = s_scan_paused = false;
    s_scan_end_ms = 0;
    memset(&s_scan, 0, sizeof(s_scan));
    s_conn_state = CONN_IDLE;
    s_conn_handle = 0xFFFF;
    s_mtu = ATT_MTU_MIN;
    s_disc_busy = s_rw_busy = false;
    memset(&s_stats, 0, sizeof(s_stats));
#if CONFIG_C5R_MODE_BLE_MESH
    s_mesh_on = s_prov_busy = s_cfg_busy = s_msg_busy = false;
#endif
}

/* Undo whatever start() got as far as, in reverse; also what stop() does. Safe at any stage. */
static void teardown(void)
{
#if CONFIG_C5R_MODE_BLE_MESH
    if (mesh_on()) {
        mesh_down(false);               /* the network stays in NVS */
    }
#endif
    if (s_host_up) {
        ble_gap_disc_cancel();
        ble_gap_conn_cancel();
        nimble_port_stop();             /* ends every connection, then the host task */
        s_host_up = false;
    }
    if (s_nimble_inited) {
        nimble_port_deinit();           /* also the controller */
        s_nimble_inited = false;
    }
    bool task_gone = true;
    if (s_task_up) {
        s_stop = true;
        task_gone = xSemaphoreTake(s_done, pdMS_TO_TICKS(STOP_WAIT_MS)) == pdTRUE;
        s_task_up = false;
    }
    if (task_gone) {
        if (s_qev) {
            vQueueDelete(s_qev);
            s_qev = NULL;
        }
        if (s_qscan) {
            vQueueDelete(s_qscan);
            s_qscan = NULL;
        }
        free(s_big);
        s_big = NULL;
    } else {
        /* The task may still use the queues and the buffers: leave them, and refuse a new start. */
        ESP_LOGE(TAG, "BLE task did not end");
        s_wedged = true;
    }
    take();
    reset_state();
    give();
}

static int start(svc_t *s)
{
    s_svc = s;
    ESP_LOGI(TAG, "free heap before start: %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
    if (s_wedged) {
        svc_err_text(s, "BLE task stuck; restart the C5");
        return SRP_ERR_INTERNAL;
    }
    if (!s_mx) {
        s_mx = xSemaphoreCreateMutex();
        s_sync = xSemaphoreCreateBinary();
        s_done = xSemaphoreCreateBinary();
        if (!s_mx || !s_sync || !s_done) {
            svc_err_text(s, "no memory");
            return SRP_ERR_INTERNAL;
        }
    }
    take();
    reset_state();
    give();
    s_stop = false;
    xSemaphoreTake(s_done, 0);
    xSemaphoreTake(s_sync, 0);

    /* Buffers, queues and task first: the callbacks may start the moment the host does. */
    s_big = calloc(1, sizeof(big_t));
    s_qev = xQueueCreate(EV_DEPTH, sizeof(ev_item_t));
    s_qscan = xQueueCreate(SCAN_DEPTH, sizeof(scan_item_t));
    if (!s_big || !s_qev || !s_qscan || xTaskCreate(mode_task, "c5r_ble", TASK_STACK, NULL, TASK_PRIO, NULL) != pdPASS) {
        teardown();
        svc_err_text(s, "no memory for the BLE task");
        return SRP_ERR_INTERNAL;
    }
    s_task_up = true;

    esp_err_t e = nimble_port_init();
    if (e != ESP_OK) {
        char why[48];
        snprintf(why, sizeof(why), "NimBLE init failed: %.24s", esp_err_to_name(e));
        ESP_LOGE(TAG, "%s", why);
        teardown();
        svc_err_text(s, why);
        return SRP_ERR_INTERNAL;
    }
    s_nimble_inited = true;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    nimble_port_freertos_init(host_task);
    s_host_up = true;
    if (xSemaphoreTake(s_sync, pdMS_TO_TICKS(SYNC_WAIT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "host did not sync");
        teardown();
        svc_err_text(s, "the Bluetooth controller did not start");
        return SRP_ERR_INTERNAL;
    }
    if (set_tx(SRP_BLE_TX_DEFAULT_DBM) != ESP_OK) {
        ESP_LOGW(TAG, "default power not taken");
    }
    char a[18];
    srp_ble_addr_str(s_own_addr, a);
    ESP_LOGI(TAG, "BLE on, %s, %d dBm", a, s_tx_dbm);
    return SRP_OK;
}

static void stop(svc_t *s)
{
    (void)s;
    teardown();
    ESP_LOGI(TAG, "BLE off, free heap: %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
}

static void init(svc_t *s)
{
    s_svc = s;
    svc_register(s, SRP_T_BLE_SCAN, h_scan);
    svc_register(s, SRP_T_BLE_CONNECT, h_connect);
    svc_register(s, SRP_T_BLE_DISCONNECT, h_disconnect);
    svc_register(s, SRP_T_BLE_DISCOVER, h_discover);
    svc_register(s, SRP_T_BLE_READ, h_read);
    svc_register(s, SRP_T_BLE_WRITE, h_write);
    svc_register(s, SRP_T_BLE_INFO, h_info);
    /* SRP_T_BLE_NOTIFY and SRP_T_MESH_UNPROV are events only: no handler, so SRP_ERR_UNKNOWN. */
#if CONFIG_C5R_MODE_BLE_MESH
    svc_register(s, SRP_T_MESH_START, h_mesh_start);
    svc_register(s, SRP_T_MESH_STOP, h_mesh_stop);
    svc_register(s, SRP_T_MESH_PROV, h_mesh_prov);
    svc_register(s, SRP_T_MESH_NODES, h_mesh_nodes);
    svc_register(s, SRP_T_MESH_CFG, h_mesh_cfg);
    svc_register(s, SRP_T_MESH_MSG, h_mesh_msg);
    svc_register(s, SRP_T_MESH_ADMIN, h_mesh_admin);
#else
    static const uint8_t mesh_types[] = {SRP_T_MESH_START, SRP_T_MESH_STOP, SRP_T_MESH_PROV, SRP_T_MESH_NODES,
                                         SRP_T_MESH_CFG, SRP_T_MESH_MSG, SRP_T_MESH_ADMIN};
    for (size_t i = 0; i < sizeof(mesh_types); i++) {
        svc_register(s, mesh_types[i], h_mesh_absent);
    }
#endif
}

/* hello reports the mesh bit only when the provisioner is built in (sdkconfig.mesh), so an app can
 * tell a mesh image from a stock one without trying MESH_START. */
#if CONFIG_C5R_MODE_BLE_MESH
#define BLE_CAPS (SRP_CAP_BLE | SRP_CAP_BLE_MESH | SRP_CAP_MESH_MODELS)
#else
#define BLE_CAPS SRP_CAP_BLE
#endif

const c5r_mode_t c5r_mode_ble = {SRP_MODE_BLE, BLE_CAPS, init, start, stop};

#endif /* CONFIG_C5R_MODE_BLE */
