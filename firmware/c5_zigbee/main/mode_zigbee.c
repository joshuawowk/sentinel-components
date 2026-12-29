/*
 * Zigbee radio mode (SRP_MODE_ZIGBEE): a Zigbee network seen and driven through the stack. Message types
 * 0x90-0x9F and their payloads: srp_msg.h and sapp_radio/shared/srp_zigbee.h.
 *
 * Answered here: NET (join as a router, form as the coordinator), STATE, PERMIT, LEAVE (this C5 only), NBR,
 * ROUTE, MGMT_LQI, LINK, DEVICES, DISCOVER, ZCL_READ, SCAN and STATS (and the RESULT event). ZCL_WRITE and
 * OTA answer SRP_ERR_UNSUPPORTED. Nothing transmits until the Tab5 asks: a beacon scan sends beacon requests,
 * NET takes part in a network, and the rest talk to a device of the network this C5 is on. Starting the mode
 * erases the stack's stored network (zb_storage) and starts the stack with no commissioning, so nothing is sent
 * and no network is resumed until a NET request says so. One request that waits on air (PERMIT to a target
 * other than this C5's SRP_ZB_TARGET_SELF, MGMT_LQI, LEAVE, DISCOVER, ZCL_READ) runs at a time; its slot carries
 * a generation, and the answer callback and the give-up timer each claim it with one compare-and-swap, so only
 * one of them reports. The network key of a network this C5 forms is made here from the hardware random
 * generator, handed to the stack and wiped; nothing here reads it back, logs it or puts it in a message. The
 * stack itself keeps it in zb_storage (plain NVS) and sends it to joining devices under the default trust centre
 * link key: srp_msg.h, "The network key".
 *
 * The stack cannot be stopped and started again in this process (leaks, and the trust centre link key is
 * lost: esp-zigbee-sdk issue 917), so start() works once and stop() restarts the C5 a moment after the
 * reply to SET_MODE has left. Contexts: handlers run on the link task and take the stack's lock for at most
 * LOCK_MS, answering SRP_ERR_BUSY when it is not free; the stack's task runs the signal handler and the
 * scan callbacks; esp_timer runs the link sampler and the restart.
 *
 * Origin: parts adapted from Joshua Wowk's esp32c5-zigbee-router (router.c, main.c, zb_model.c at 7de6ed8),
 * relicensed to this repository's license; see ../NOTICE.
 */
#include "sdkconfig.h"

#if CONFIG_C5R_MODE_ZIGBEE

#include <string.h>
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_zigbee.h"
#include "ezbee/zha.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "modes.h"
#include "nvs_flash.h"
#include "srp_zigbee.h"
#include "svc.h"

static const char *TAG = "c5r_zb";

#define ZB_STORAGE_PARTITION "zb_storage"      /* partitions.csv */
#define STACK_TASK_STACK     5120
#define STACK_TASK_PRIO      5
#define START_WAIT_MS        3000
#define LOCK_MS              50                /* a handler's wait for the stack: it must answer in about 100 ms */
#define MAIN_EP              1
#define RESTART_DELAY_MS     300
#define SCAN_STUCK_MS        30000             /* a scan that never reported its end is forgotten after this */
#define LINK_TRACK_MAX             48                /* neighbours the sampler tracks */
#define ENERGY_MAX           16
#define REQ_STUCK_MS         20000             /* a request that never got its answer is given up after this */
#define DEV_MAX              32                /* devices learnt from announcements */

static svc_t *s_svc;
static SemaphoreHandle_t s_up;              /* given by the stack task once the stack is started or has failed */
static esp_timer_handle_t s_restart_timer, s_link_timer, s_kick_timer, s_retry_timer;
static bool s_started;                      /* the stack has been started in this process: never again */
static bool s_restarting;
static volatile bool s_ready;               /* the stack has run its initialization commissioning */
static volatile uint8_t s_state;            /* SRP_ZB_ST_* */
static volatile uint8_t s_want;             /* SRP_ZB_NET_STOP, _JOIN or _FORM: what the retry timer repeats */
static volatile bool s_undoing;             /* a local reset of ours runs: its LEAVE signal sends no result */
static esp_err_t s_init_err;
static uint32_t s_net_mask;                 /* the channels a NET request named */
static int8_t s_tx_req;                     /* power a NET request asked for; 0: the stack's default */

/* Scan: the callbacks run on the stack's task and fill these; the end of the scan sends the event.
 *
 * Who touches what. h_scan runs on the link task, without the transmit lock (handlers never hold it), and sets up a
 * scan with the stack lock held (zb_lock). The stack runs the scan callbacks on its own task from its main loop;
 * this code assumes that loop holds the same lock while it runs a step (the reason the lock exists: other tasks call
 * the stack under it), so a callback never runs during h_scan's set-up. s_scan_gen is
 * counted up at each scan start (under the lock) and by the 30 s forget path, and each scan passes its number to the
 * stack as the callbacks' user_ctx: a callback whose number is not s_scan_gen belongs to a scan that was forgotten
 * and returns at once, so it cannot add records to, or end, the scan that runs now. s_scan_busy is cleared only after
 * the end event has been handed to svc_event, so a new scan (and its OK reply) cannot overtake the old end event. */
static volatile bool s_scan_busy;
static volatile uint32_t s_scan_gen;
static uint8_t s_scan_kind;
static uint8_t s_scan_n;
static bool s_scan_cut;
static uint16_t s_scan_token;               /* the request's, echoed in the end event (0: it had none) */
static uint32_t s_scan_mask;
static int64_t s_scan_t0_us;
static uint8_t s_scan_rec[SRP_ZB_BEACON_MAX * SRP_ZB_BEACON_LEN];
static uint8_t s_scan_ev[SRP_ZB_SCAN_EV_HDR_LEN + SRP_ZB_BEACON_MAX * SRP_ZB_BEACON_LEN + SRP_ZB_SCAN_EV_TAIL_LEN];

/* The table pages: link task only. */
static srp_zb_nbr_t s_nbr_page[SRP_ZB_LIST_MAX];
static srp_zb_route_t s_route_page[SRP_ZB_LIST_MAX];

/* The link sampler: what each neighbour read at the last sample. */
typedef struct {
    bool used;
    uint16_t short_addr;
    uint8_t lqi;
    int8_t rssi;
    uint8_t fresh;
} link_prev_t;
static link_prev_t s_prev[LINK_TRACK_MAX];
static volatile bool s_link_on;

/* The one request that waits on air. The slot word is generation << 8 | kind. A handler (the link task, the only
 * taker) fills the fields while the kind is REQ_NONE, then publishes the next generation and its kind; whoever ends
 * the request (its answer callback, the give-up timer, the LEAVE signal, the handler when the stack refuses) claims
 * it with one compare-and-swap of that exact word to kind REQ_NONE, and only the winner reports. A callback gets its
 * request's generation as user_ctx, so a late one cannot end a newer request. */
enum { REQ_NONE, REQ_PERMIT, REQ_LEAVE, REQ_LQI, REQ_DISC, REQ_READ };
#define REQ_KIND(w) ((uint8_t)((w) & 0xFFu))
#define REQ_GEN(w)  ((w) >> 8)
#define GEN_CTX(g)  ((void *)(uintptr_t)(g))
#define CTX_GEN(c)  ((uint32_t)(uintptr_t)(c))
static uint32_t s_req;
static uint16_t s_req_token, s_req_short, s_req_cluster;
static uint8_t s_req_ep;
static volatile int s_req_tsn;              /* ZCL_READ: the TSN from the send confirm, -1 until it came */
static volatile int64_t s_req_t0_us;
static esp_timer_handle_t s_req_timer;

/* Devices learnt from device announcements (the neighbour table does not hold a router's children). */
typedef struct {
    bool used;
    uint16_t short_addr;
    uint8_t ieee[SRP_ZB_ADDR_LEN];
    uint8_t node_type;
    uint32_t seen_ms;
} dev_t_;
static dev_t_ s_devs[DEV_MAX];
static srp_zb_dev_t s_dev_all[SRP_ZB_LIST_MAX + DEV_MAX];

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

static bool zb_lock(void)
{
    return esp_zigbee_lock_acquire(pdMS_TO_TICKS(LOCK_MS));
}

static void zb_unlock(void)
{
    esp_zigbee_lock_release();
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Highest power for the region in force now. */
static int8_t tx_cap(const svc_t *s)
{
    return s->region == SRP_REGION_LAB ? 20 : CONFIG_C5R_ZB_MAX_TX_DBM;
}

/* Before anything that transmits: set the stack's power within the region's cap, whatever it was set to before. */
static void apply_power(const svc_t *s)
{
    int8_t cap = tx_cap(s);
    int8_t want = s_tx_req ? s_tx_req : cap;
    ezb_set_tx_power(want > cap ? cap : want);
}

/* --- the stack's own view, read with the stack's lock held or from its task --- */

static void count_neighbors(uint8_t *children, uint8_t *fresh_routers)
{
    ezb_nwk_info_iterator_t it = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_neighbor_info_t ni;
    unsigned kids = 0, fresh = 0;
    while (ezb_nwk_get_next_neighbor(&it, &ni) == EZB_ERR_NONE) {
        if (ni.relationship == EZB_NWK_RELATIONSHIP_CHILD) {
            kids++;
        }
        if (ni.device_type == EZB_NWK_DEVICE_TYPE_ROUTER && ni.outgoing_cost != 0) {
            fresh++;
        }
    }
    *children = kids > 255 ? 255 : (uint8_t)kids;
    *fresh_routers = fresh > 255 ? 255 : (uint8_t)fresh;
}

static void build_state(srp_zb_state_t *st)
{
    ezb_extpanid_t epid;
    ezb_extaddr_t ieee;
    memset(st, 0, sizeof(*st));
    st->state = s_state;
    st->role = (uint8_t)ezb_nwk_get_device_type();
    if (st->role > SRP_ZB_ROLE_NONE) {
        st->role = SRP_ZB_ROLE_NONE;
    }
    bool on_net = s_state == SRP_ZB_ST_JOINED || s_state == SRP_ZB_ST_FORMED || s_state == SRP_ZB_ST_DETACHED;
    st->channel = on_net ? ezb_nwk_get_current_channel() : 0;
    st->pan_id = ezb_nwk_get_panid();
    st->short_addr = ezb_nwk_get_short_address();
    ezb_nwk_get_extended_panid(&epid);
    ezb_nwk_get_extended_address(&ieee);
    _Static_assert(sizeof(epid) == SRP_ZB_ADDR_LEN && sizeof(ieee) == SRP_ZB_ADDR_LEN, "EUI-64 is 8 bytes");
    memcpy(st->ext_pan, &epid, SRP_ZB_ADDR_LEN);      /* the u64, least significant byte first (srp_zigbee.h) */
    memcpy(st->ieee, &ieee, SRP_ZB_ADDR_LEN);
    st->update_id = ezb_nwk_get_update_id();
    count_neighbors(&st->children, &st->fresh_routers);
}

/* From the stack's task (or with the lock held): tell the Tab5 the state changed. */
static void set_state(uint8_t state)
{
    uint8_t buf[SRP_ZB_STATE_LEN];
    srp_zb_state_t st;
    if (s_state == state) {
        return;
    }
    s_state = state;
    build_state(&st);
    if (s_svc && srp_zb_state_put(buf, sizeof(buf), &st) == SRP_ZB_STATE_LEN) {
        svc_event(s_svc, SRP_T_ZB_STATE, buf, sizeof(buf));
    }
}

static void send_result_tok(uint16_t token, uint8_t cls, uint8_t status, const char *text)
{
    uint8_t buf[SRP_ZB_RESULT_HDR_LEN + SRP_ZB_RESULT_TEXT_MAX];
    srp_zb_result_t r = {.token = token, .cls = cls, .status = status, .text = text, .text_len = text ? (uint8_t)strlen(text) : 0};
    size_t n = srp_zb_result_put(buf, sizeof(buf), &r);
    if (s_svc && n) {
        svc_event(s_svc, SRP_T_ZB_RESULT, buf, n);
    }
}

static void send_result(uint8_t cls, uint8_t status, const char *text)
{
    send_result_tok(0, cls, status, text);
}

/* Link task only. False when a request holds the slot. *gen: the new request's generation, for its callbacks. */
static bool req_take(uint8_t kind, uint16_t token, uint16_t short_addr, uint32_t *gen)
{
    uint32_t cur = __atomic_load_n(&s_req, __ATOMIC_SEQ_CST);
    if (REQ_KIND(cur) != REQ_NONE) {
        return false;
    }
    uint32_t g = (REQ_GEN(cur) + 1u) & 0xFFFFFFu;
    g = g ? g : 1u;
    s_req_token = token;
    s_req_short = short_addr;
    s_req_tsn = -1;
    s_req_t0_us = esp_timer_get_time();
    if (!__atomic_compare_exchange_n(&s_req, &cur, (g << 8) | kind, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        return false;
    }
    esp_timer_stop(s_req_timer);
    esp_timer_start_once(s_req_timer, (uint64_t)REQ_STUCK_MS * 1000);
    *gen = g;
    return true;
}

/* Ends the request of this kind and generation; true for the one caller that wins, which then reports. *token: its
 * token, read before the claim (no request can be taken while the slot is held, so it is this request's). */
static bool req_claim(uint8_t kind, uint32_t gen, uint16_t *token)
{
    uint32_t want = (gen << 8) | kind;
    uint16_t tok = s_req_token;
    if (!__atomic_compare_exchange_n(&s_req, &want, gen << 8, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        return false;
    }
    esp_timer_stop(s_req_timer);
    if (token) {
        *token = tok;
    }
    return true;
}

static void req_timeout(void *arg)
{
    (void)arg;
    uint32_t cur = __atomic_load_n(&s_req, __ATOMIC_SEQ_CST);
    uint16_t tok;
    /* a fire left over from an older request finds a younger one here: not its turn yet */
    if (REQ_KIND(cur) == REQ_NONE || esp_timer_get_time() - s_req_t0_us < (int64_t)(REQ_STUCK_MS - 500) * 1000) {
        return;
    }
    if (req_claim(REQ_KIND(cur), REQ_GEN(cur), &tok)) {
        ESP_LOGW(TAG, "request %u (generation %u) got no answer", (unsigned)REQ_KIND(cur), (unsigned)REQ_GEN(cur));
        send_result_tok(tok, SRP_ZB_RES_STACK, SRP_ZB_STK_NO_ANSWER, "no answer");
    }
}

static bool on_network(void)
{
    return s_state == SRP_ZB_ST_JOINED || s_state == SRP_ZB_ST_FORMED;
}

static int no_net(svc_t *s)
{
    svc_err_text(s, "not on a network");
    return SRP_ERR_NO_NETWORK;
}

/* From the stack's task or with the lock held: undo a join or form that finished after NET STOP. */
static void undo_network(const char *what)
{
    ESP_LOGW(TAG, "%s finished after STOP: leaving it", what);
    s_undoing = true;
    ezb_bdb_reset_via_local_action();
    set_state(SRP_ZB_ST_IDLE);
    send_result(SRP_ZB_RES_STACK, SRP_ZB_STK_UNDONE, what);
}

/* --- commissioning, which only a NET request starts --- */

static void commission(ezb_bdb_comm_mode_mask_t mode)
{
    if (!zb_lock()) {
        esp_timer_start_once(s_retry_timer, 1000000);
        return;
    }
    ezb_err_t err = ezb_bdb_start_top_level_commissioning(mode);
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "commissioning %u: %d", (unsigned)mode, (int)err);
        esp_timer_start_once(s_retry_timer, 1000000);
    }
}

static void retry_cb(void *arg)
{
    (void)arg;
    if (s_want == SRP_ZB_NET_JOIN && s_state == SRP_ZB_ST_SEARCHING) {
        commission(EZB_BDB_MODE_NETWORK_STEERING);
    }
}

static bool app_signal_handler(const ezb_app_signal_t *sig)
{
    ezb_app_signal_type_t type = ezb_app_signal_get_type(sig);
    switch (type) {
    case EZB_ZDO_SIGNAL_SKIP_STARTUP:
        /* Initialization only: it loads a stored network, and joins nothing. */
        ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_INITIALIZATION);
        break;
    case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case EZB_BDB_SIGNAL_DEVICE_REBOOT: {
        ezb_bdb_comm_status_t status = *(const ezb_bdb_comm_status_t *)ezb_app_signal_get_params(sig);
        bool was_ready = s_ready;
        if (status == EZB_BDB_STATUS_SUCCESS && was_ready) {
            /* After a leave with rejoin (not seen on a device yet: two-device bench) */
            ESP_LOGI(TAG, "stack restarted on its network");
            if (s_state == SRP_ZB_ST_DETACHED) {
                set_state(SRP_ZB_ST_JOINED);
            }
        } else if (status == EZB_BDB_STATUS_SUCCESS) {
            s_ready = true;
            bool factory_new = ezb_bdb_is_factory_new();
            ESP_LOGI(TAG, "stack ready, %s", factory_new ? "factory new" : "a network is stored");
            if (!factory_new) {
                /* The storage was erased before the start, so this should not happen; never resume it silently. */
                undo_network("a stored network");
            } else {
                set_state(SRP_ZB_ST_IDLE);
            }
        } else {
            ESP_LOGW(TAG, "initialization failed: %d", (int)status);
            set_state(SRP_ZB_ST_ERROR);
            send_result(SRP_ZB_RES_BDB, (uint8_t)status, "initialization failed");
        }
        break;
    }
    case EZB_BDB_SIGNAL_STEERING: {
        ezb_bdb_comm_status_t status = *(const ezb_bdb_comm_status_t *)ezb_app_signal_get_params(sig);
        if (status == EZB_BDB_STATUS_SUCCESS && s_want == SRP_ZB_NET_JOIN) {
            s_want = SRP_ZB_NET_STOP;
            set_state(SRP_ZB_ST_JOINED);
        } else if (status == EZB_BDB_STATUS_SUCCESS) {
            undo_network("a join");                             /* NET STOP came first */
        } else if (s_want == SRP_ZB_NET_JOIN) {
            ESP_LOGI(TAG, "steering: status %d, looking again", (int)status);
            esp_timer_start_once(s_retry_timer, 1000000);      /* a permit-join window may open later: keep looking */
        } else if (s_state == SRP_ZB_ST_SEARCHING) {
            set_state(SRP_ZB_ST_IDLE);
        }
        break;
    }
    case EZB_BDB_SIGNAL_FORMATION: {
        ezb_bdb_comm_status_t status = *(const ezb_bdb_comm_status_t *)ezb_app_signal_get_params(sig);
        bool wanted = s_want == SRP_ZB_NET_FORM;
        s_want = SRP_ZB_NET_STOP;
        ESP_LOGI(TAG, "formation signal: status %d, channel %u%s", (int)status, (unsigned)ezb_nwk_get_current_channel(),
                 wanted ? "" : " (after STOP)");
        if (status == EZB_BDB_STATUS_SUCCESS && wanted) {
            set_state(SRP_ZB_ST_FORMED);
        } else if (status == EZB_BDB_STATUS_SUCCESS) {
            undo_network("a form");                             /* NET STOP came first */
        } else if (wanted) {
            set_state(SRP_ZB_ST_ERROR);
            send_result(SRP_ZB_RES_BDB, (uint8_t)status, "formation failed");
        } else {
            set_state(SRP_ZB_ST_IDLE);                          /* cancelled by NET STOP */
        }
        break;
    }
    case EZB_NWK_SIGNAL_PERMIT_JOIN_STATUS: {
        uint8_t secs = ((const ezb_nwk_signal_permit_join_status_params_t *)ezb_app_signal_get_params(sig))->duration;
        uint8_t buf[SRP_ZB_PERMIT_EV_LEN];
        ESP_LOGI(TAG, "permit join: %u s", (unsigned)secs);
        if (s_svc && srp_zb_permit_ev_put(buf, sizeof(buf), secs)) {
            svc_event(s_svc, SRP_T_ZB_PERMIT, buf, sizeof(buf));
        }
        break;
    }
    case EZB_ZDO_SIGNAL_DEVICE_ANNCE: {
        const ezb_zdo_signal_device_annce_params_t *p = ezb_app_signal_get_params(sig);
        int slot = -1;
        for (int i = 0; i < DEV_MAX; i++) {
            if (s_devs[i].used && s_devs[i].short_addr == p->short_addr) {
                slot = i;
                break;
            }
            if (slot < 0 && !s_devs[i].used) {
                slot = i;
            }
        }
        if (slot < 0) {         /* full: the one heard from longest ago makes room */
            slot = 0;
            for (int i = 1; i < DEV_MAX; i++) {
                if ((int32_t)(s_devs[slot].seen_ms - s_devs[i].seen_ms) > 0) {
                    slot = i;
                }
            }
        }
        s_devs[slot].used = true;
        s_devs[slot].short_addr = p->short_addr;
        memcpy(s_devs[slot].ieee, &p->device_addr, SRP_ZB_ADDR_LEN);
        s_devs[slot].node_type = (p->capability & 0x02) ? SRP_ZB_ROLE_ROUTER : SRP_ZB_ROLE_END_DEVICE;   /* MAC capability bit 1: full function device */
        s_devs[slot].seen_ms = now_ms();
        break;
    }
    case EZB_ZDO_SIGNAL_LEAVE: {
        uint8_t type = ((const ezb_zdo_signal_leave_params_t *)ezb_app_signal_get_params(sig))->leave_type;
        ESP_LOGI(TAG, "left the network (type %u)", (unsigned)type);
        if (type == EZB_ZDO_LEAVE_TYPE_REJOIN) {
            /* Told to leave and rejoin: the stack rejoins on its own (not seen on a device yet: two-device bench) */
            set_state(SRP_ZB_ST_DETACHED);
            send_result(SRP_ZB_RES_STACK, SRP_ZB_STK_REJOIN, "left to rejoin");
            break;
        }
        memset(s_devs, 0, sizeof(s_devs));
        s_want = SRP_ZB_NET_STOP;
        set_state(SRP_ZB_ST_IDLE);
        uint32_t cur = __atomic_load_n(&s_req, __ATOMIC_SEQ_CST);
        uint16_t tok;
        if (REQ_KIND(cur) == REQ_LEAVE && req_claim(REQ_LEAVE, REQ_GEN(cur), &tok)) {
            send_result_tok(tok, SRP_ZB_RES_OK, 0, "left the network");
        } else if (!s_undoing) {
            send_result(SRP_ZB_RES_STACK, SRP_ZB_STK_LEFT, "left the network");
        }
        s_undoing = false;
        break;
    }
    default:
        break;
    }
    return true;
}

/* Is this ZCL answer the one the ZCL_READ in the slot waits for? From its source short address, source endpoint,
 * cluster and TSN. The TSN is known only once the send confirm came (zcl_cnf); an answer that comes before its
 * confirm (seen with a read to this C5 itself) is matched on the rest. *gen: the request's generation. */
static bool read_match(const ezb_zcl_cmd_hdr_t *h, uint16_t cluster, uint32_t *gen)
{
    uint32_t cur = __atomic_load_n(&s_req, __ATOMIC_SEQ_CST);
    int tsn = s_req_tsn;
    if (REQ_KIND(cur) != REQ_READ || !h) {
        return false;
    }
    bool ok = h->src_addr.addr_mode == EZB_ADDR_MODE_SHORT && h->src_addr.u.short_addr == s_req_short &&
              h->src_ep == s_req_ep && cluster == s_req_cluster && (tsn < 0 || h->tsn == (uint8_t)tsn);
    ESP_LOGI(TAG, "ZCL answer from 0x%04x ep %u cluster 0x%04x tsn %u (confirm tsn %d): %s", (unsigned)h->src_addr.u.short_addr,
             (unsigned)h->src_ep, (unsigned)cluster, (unsigned)h->tsn, tsn, ok ? "ours" : "not ours");
    *gen = REQ_GEN(cur);
    return ok;
}

/* ZCL read responses and default responses arrive here, on the stack's task. */
static void zcl_action(ezb_zcl_core_action_callback_id_t id, void *message)
{
    uint32_t gen;
    uint16_t tok;
    if (!message) {
        return;
    }
    if (id == EZB_ZCL_CORE_DEFAULT_RSP_CB_ID) {
        ezb_zcl_cmd_default_rsp_message_t *d = message;
        d->out.result = EZB_ZCL_STATUS_SUCCESS;
        if (d->in.rsp_to_cmd == 0x00 /* Read Attributes */ && read_match(d->in.header, d->info.cluster_id, &gen) &&
            req_claim(REQ_READ, gen, &tok)) {
            send_result_tok(tok, SRP_ZB_RES_ZCL, d->in.status_code, "default response");
        }
        return;
    }
    if (id != EZB_ZCL_CORE_READ_ATTR_RSP_CB_ID) {
        return;
    }
    ezb_zcl_cmd_read_attr_rsp_message_t *m = message;
    m->out.result = EZB_ZCL_STATUS_SUCCESS;
    if (!read_match(m->in.header, m->info.cluster_id, &gen)) {
        return;
    }
    uint16_t short_addr = s_req_short, cluster = s_req_cluster;
    uint8_t ep = s_req_ep;
    if (!req_claim(REQ_READ, gen, &tok)) {
        return;                 /* the timer gave it up first */
    }
    static uint8_t ev[SRP_ZB_READ_EV_HDR_LEN + SRP_ZB_READ_MAX * (SRP_ZB_READ_REC_HDR_LEN + SRP_ZB_VALUE_MAX)];
    size_t len = 0;
    if (!srp_zb_read_ev_begin(ev, sizeof(ev), &len, tok, short_addr, ep, cluster)) {
        return;
    }
    for (const ezb_zcl_read_attr_rsp_variable_t *v = m->in.variables; v; v = v->next) {
        size_t vl = 0;
        uint8_t fl = 0;
        if (v->status == EZB_ZCL_STATUS_SUCCESS) {
            /* The value's own length, from at most its 2-byte prefix; the codec copies at most SRP_ZB_VALUE_MAX of it.
             * Whether the stack's buffer can be shorter than a string's declared length is not known (two-device
             * bench), so no more than the cut is ever read. */
            vl = v->attr_value ? srp_zb_zcl_value_len(v->attr_type, v->attr_value, SRP_ZB_VALUE_MAX) : 0;
            fl = vl ? 0 : SRP_ZB_ATTR_F_LEFT_OUT;
        }
        if (!srp_zb_read_ev_add(ev, sizeof(ev), &len, v->attr_id, v->status, v->attr_type, fl, v->attr_value, vl)) {
            break;
        }
    }
    if (s_svc) {
        svc_event(s_svc, SRP_T_ZB_ZCL_READ, ev, len);
    }
}

static void zcl_cnf(ezb_af_user_cnf_t *cnf, void *ctx)
{
    uint32_t gen = CTX_GEN(ctx);
    uint16_t tok;
    if (!cnf || __atomic_load_n(&s_req, __ATOMIC_SEQ_CST) != ((gen << 8) | REQ_READ)) {
        return;                 /* a late confirm of a request already ended */
    }
    ESP_LOGI(TAG, "read confirm: status %u, tsn %u", (unsigned)cnf->status, (unsigned)cnf->tsn);
    if (cnf->status == 0) {
        s_req_tsn = cnf->tsn;
    } else if (req_claim(REQ_READ, gen, &tok)) {
        send_result_tok(tok, SRP_ZB_RES_APS, cnf->status, "the read was not delivered");
    }
}

/* A router that answers as a range extender: Basic server only. Adapted from the router's zb_model.c. */
static esp_err_t register_device(void)
{
    ezb_af_device_desc_t dev = ezb_af_create_device_desc();
    ESP_RETURN_ON_FALSE(dev, ESP_ERR_NO_MEM, TAG, "device desc");
    ezb_af_ep_config_t ep_cfg = {
        .ep_id = MAIN_EP,
        .app_profile_id = EZB_AF_HA_PROFILE_ID,
        .app_device_id = EZB_ZHA_RANGE_EXTENDER_DEVICE_ID,
        .app_device_version = 0,
    };
    /* A gateway endpoint: the library's ZCL command send (zcl_cmd_to_packet) otherwise insists the source endpoint
     * holds a client-side cluster of the one being read, and fails with NOT_FOUND before anything goes on air. The
     * gateway flag exempts the endpoint from that check, so ZCL_READ can address any cluster of a remote device. */
    ezb_af_ep_desc_t ep = ezb_af_create_gateway_endpoint(&ep_cfg);
    ESP_RETURN_ON_FALSE(ep, ESP_ERR_NO_MEM, TAG, "endpoint");
    ezb_zcl_basic_cluster_server_config_t basic_cfg = {
        .zcl_version = EZB_ZCL_BASIC_ZCL_VERSION_DEFAULT_VALUE,
        .power_source = EZB_ZCL_BASIC_POWER_SOURCE_SINGLE_PHASE_MAINS,
    };
    ezb_zcl_cluster_desc_t basic = ezb_zcl_basic_create_cluster_desc(&basic_cfg, EZB_ZCL_CLUSTER_SERVER);
    ESP_RETURN_ON_FALSE(basic, ESP_ERR_NO_MEM, TAG, "basic");
    /* ZCL character strings: a length byte, then the characters (the literal's trailing NUL is not sent). The
     * manufacturer name's length byte was 7 for its 8 characters, so reads returned "Sentine"; the asserts keep the
     * length bytes in step with the text. */
    static uint8_t manuf[] = "\x08" "Sentinel";
    static uint8_t model[] = "\x0d" "Zigbee doctor";
    _Static_assert(sizeof(manuf) - 2 == 0x08, "manufacturer name length byte");
    _Static_assert(sizeof(model) - 2 == 0x0d, "model identifier length byte");
    ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, manuf);
    ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, model);
    ESP_RETURN_ON_ERROR(esp_zigbee_err_to_esp(ezb_af_endpoint_add_cluster_desc(ep, basic)), TAG, "add basic");
    ESP_RETURN_ON_ERROR(esp_zigbee_err_to_esp(ezb_af_device_add_endpoint_desc(dev, ep)), TAG, "add endpoint");
    return esp_zigbee_err_to_esp(ezb_af_device_desc_register(dev));
}

static void stack_task(void *arg)
{
    int8_t cap = *(int8_t *)arg;
    esp_zigbee_config_t cfg = {
        .device_config = {
            .device_type = EZB_NWK_DEVICE_TYPE_ROUTER,
            .install_code_policy = false,
            .zczr_config = {.max_children = CONFIG_C5R_ZB_MAX_CHILDREN},
        },
        .platform_config = {
            .storage_partition_name = ZB_STORAGE_PARTITION,
            .radio_config = {.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE},
        },
    };
    esp_err_t err = esp_zigbee_init(&cfg);
    if (err == ESP_OK) {
        ezb_aps_secur_enable_distributed_security(false);   /* a centralized network, like Home Assistant's */
        ezb_nwk_set_max_children(CONFIG_C5R_ZB_MAX_CHILDREN);
        ezb_set_tx_power(cap);
        ezb_app_signal_add_handler(app_signal_handler);
        ezb_zcl_core_action_handler_register(zcl_action);
        err = register_device();
    }
    if (err == ESP_OK) {
        err = esp_zigbee_start(false);
    }
    s_init_err = err;
    xSemaphoreGive(s_up);
    if (err != ESP_OK) {
        vTaskDelete(NULL);
    }
    esp_zigbee_launch_mainloop();
    /* Only reached if the stack stops, which nothing asks for. */
    ESP_LOGE(TAG, "the stack's main loop ended");
    s_ready = false;
    set_state(SRP_ZB_ST_ERROR);
    vTaskDelete(NULL);
}

/* Erases every 4 KB sector of the stack's storage that holds anything: the network it was on is gone, so the stack
 * starts factory new (no silent resume). Sector by sector, because erasing all 256 KB would take seconds and the
 * SET_MODE reply waits on this; a used NVS has written only a few pages. */
static esp_err_t storage_wipe(void)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, ZB_STORAGE_PARTITION);
    static uint32_t buf[64];
    unsigned erased = 0;
    int64_t t0 = esp_timer_get_time();
    if (!p) {
        return ESP_ERR_NOT_FOUND;
    }
    for (uint32_t off = 0; off < p->size; off += 4096) {
        bool blank = true;
        for (uint32_t o = 0; blank && o < 4096; o += sizeof(buf)) {
            esp_err_t err = esp_partition_read(p, off + o, buf, sizeof(buf));
            if (err != ESP_OK) {
                return err;
            }
            for (unsigned i = 0; i < sizeof(buf) / sizeof(buf[0]); i++) {
                blank = blank && buf[i] == 0xFFFFFFFFu;
            }
        }
        if (!blank) {
            esp_err_t err = esp_partition_erase_range(p, off, 4096);
            if (err != ESP_OK) {
                return err;
            }
            erased++;
        }
    }
    ESP_LOGI(TAG, "storage '%s': %u sectors erased in %u ms", ZB_STORAGE_PARTITION, erased,
             (unsigned)((esp_timer_get_time() - t0) / 1000));
    return ESP_OK;
}

/* Storage for the stack: an NVS partition of its own, emptied at every start (storage_wipe). */
static esp_err_t storage_start(void)
{
    esp_err_t err = storage_wipe();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "storage '%s': wipe failed: %s", ZB_STORAGE_PARTITION, esp_err_to_name(err));
        return err;
    }
    err = nvs_flash_init_partition(ZB_STORAGE_PARTITION);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "storage '%s': %s, erasing it", ZB_STORAGE_PARTITION, esp_err_to_name(err));
        err = nvs_flash_erase_partition(ZB_STORAGE_PARTITION);
        if (err == ESP_OK) {
            err = nvs_flash_init_partition(ZB_STORAGE_PARTITION);
        }
    }
    return err;
}

static void restart_cb(void *arg)
{
    (void)arg;
    esp_restart();
}

static void arm_restart(void)
{
    if (!s_restarting) {
        s_restarting = true;
        esp_timer_start_once(s_restart_timer, RESTART_DELAY_MS * 1000);
    }
}

/* --- handlers --- */

static int guard(svc_t *s)
{
    if (!c5r_mode_running(SRP_MODE_ZIGBEE)) {
        return SRP_ERR_MODE;
    }
    if (!s_ready) {
        return busy(s, "the stack is starting");
    }
    return SRP_OK;
}

/* As guard, but lets the error state through when the stack never got ready (its start failed): NET with factory-new
 * and LEAVE must work from there. */
static int guard_err(svc_t *s)
{
    if (c5r_mode_running(SRP_MODE_ZIGBEE) && !s_ready && s_state == SRP_ZB_ST_ERROR) {
        return SRP_OK;
    }
    return guard(s);
}

/* Does the stack hold a network (on one, or anything but factory new)? With the lock held. */
static bool holds_network(void)
{
    return ezb_bdb_dev_joined() || !ezb_bdb_is_factory_new();
}

/* Forget the network the stack holds, from any state: a local reset when it is on one (the LEAVE signal ends it,
 * claiming a LEAVE request's slot if one waits); back to idle when it holds nothing; a restart of the C5 when the
 * stack never got ready or holds a network it will not reset (the next mode start erases the storage). Returns
 * SRP_OK or SRP_ERR_BUSY; *how says which of the three it did. */
enum { FORGOT_NOTHING, FORGOT_RESET, FORGOT_RESTART };
static int forget(svc_t *s, int *how)
{
    if (!s_ready) {
        ESP_LOGW(TAG, "forget: the stack never got ready, restarting");
        *how = FORGOT_RESTART;
        arm_restart();
        return SRP_OK;
    }
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
    bool joined = ezb_bdb_dev_joined(), held = holds_network();
    if (joined) {
        s_undoing = false;      /* this leave reports itself */
        s_want = SRP_ZB_NET_STOP;
        ezb_bdb_reset_via_local_action();
        *how = FORGOT_RESET;
    } else if (!held) {
        set_state(SRP_ZB_ST_IDLE);
        *how = FORGOT_NOTHING;
    } else {
        *how = FORGOT_RESTART;
    }
    zb_unlock();
    if (*how == FORGOT_RESTART) {
        ESP_LOGW(TAG, "forget: the stack holds a network it is not on, restarting");
        arm_restart();
    }
    return SRP_OK;
}

static int h_net(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard_err(s);
    srp_zb_net_t n;
    int how;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_net_get(req->payload, req->len, &n)) {
        return bad(s, "NET: op, channel mask, flags or extended PAN ID out of range");
    }
    if (n.flags & SRP_ZB_NET_F_KEEP) {
        svc_err_text(s, "keep is reserved: the stored network is erased at every mode start");
        return SRP_ERR_UNSUPPORTED;
    }
    bool factory_new = n.flags & SRP_ZB_NET_F_FACTORY_NEW;
    if (!s_ready && !(factory_new && n.op == SRP_ZB_NET_STOP)) {
        return busy(s, "the stack did not start: NET STOP with factory-new restarts the C5");
    }
    *rsp_len = 0;
    if (n.op == SRP_ZB_NET_STOP) {
        s_want = SRP_ZB_NET_STOP;
        esp_timer_stop(s_retry_timer);
        if (s_state == SRP_ZB_ST_SEARCHING || s_state == SRP_ZB_ST_FORMING) {
            if (!zb_lock()) {
                return busy(s, "the stack is busy");
            }
            /* Cancel it in the stack too; a success that still comes is undone by the signal handler. */
            ezb_err_t err = s_state == SRP_ZB_ST_SEARCHING ? ezb_bdb_cancel_steering() : ezb_bdb_cancel_formation();
            ESP_LOGI(TAG, "STOP: cancel %s: %d", s_state == SRP_ZB_ST_SEARCHING ? "steering" : "formation", (int)err);
            set_state(SRP_ZB_ST_IDLE);
            zb_unlock();
        }
        return factory_new ? forget(s, &how) : SRP_OK;
    }
    if (factory_new) {
        if (!zb_lock()) {
            return busy(s, "the stack is busy");
        }
        bool held = holds_network();
        if (!held && s_state == SRP_ZB_ST_ERROR) {
            set_state(SRP_ZB_ST_IDLE);      /* a failed form left nothing: start over */
        }
        zb_unlock();
        if (held) {
            return busy(s, "a network is held: send NET STOP with factory-new, then join or form once idle");
        }
    }
    if (s_state != SRP_ZB_ST_IDLE || s_scan_busy) {
        return busy(s, "not idle: a scan runs, or the stack is already on a network");
    }
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
    s_net_mask = n.channel_mask ? n.channel_mask : (n.op == SRP_ZB_NET_FORM ? SRP_ZB_FORM_DEFAULT_MASK : SRP_ZB_CH_ALL);
    s_tx_req = n.tx_dbm;
    apply_power(s);
    ezb_bdb_set_primary_channel_set(s_net_mask);
    ezb_bdb_set_secondary_channel_set(s_net_mask);
    ezb_err_t err = EZB_ERR_NONE;
    const char *what = "the stack refused";
    ezb_extpanid_t epid;
    _Static_assert(sizeof(epid) == SRP_ZB_ADDR_LEN, "an extended PAN ID is 8 bytes");
    memcpy(&epid, n.ext_pan, sizeof(epid));             /* the u64, least significant byte first, as the stack keeps it */
    if (n.op == SRP_ZB_NET_JOIN) {
        err = ezb_nwk_set_device_type(EZB_NWK_DEVICE_TYPE_ROUTER);      /* it may have been the coordinator before a leave */
        /* Every join sets the filter, to zero (any) too: the setting persists from an earlier join or form. */
        ezb_set_use_extended_panid(&epid);
        if (err == EZB_ERR_NONE) {
            s_want = SRP_ZB_NET_JOIN;
            set_state(SRP_ZB_ST_SEARCHING);
            err = ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_STEERING);
        }
    } else {
        err = ezb_nwk_set_device_type(EZB_NWK_DEVICE_TYPE_COORDINATOR);
        if (err != EZB_ERR_NONE) {
            what = "the stack would not become the coordinator";
        } else {
            /* A private network: its own PAN ID, extended PAN ID and network key, none of them from a table. The key
             * is handed to the stack and wiped; nothing reads it back or logs it. */
            uint8_t key[16];
            uint16_t pan;
            while (epid.u64 == 0 || epid.u64 == UINT64_MAX) {  /* none asked for: a random one */
                esp_fill_random(&epid, sizeof(epid));
            }
            do {
                esp_fill_random(&pan, sizeof(pan));
            } while (pan == 0 || pan >= 0xFFF8);
            ezb_set_use_extended_panid(&epid);
            ezb_nwk_set_panid(pan);
            esp_fill_random(key, sizeof(key));
            err = ezb_secur_set_network_key(key);
            memset((void *)key, 0, sizeof(key));
            __asm__ volatile("" : : "r"(key) : "memory");     /* keep the wipe */
            if (err != EZB_ERR_NONE) {
                what = "the stack would not take a network key";
            } else {
                s_want = SRP_ZB_NET_FORM;
                set_state(SRP_ZB_ST_FORMING);
                err = ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_FORMATION);
            }
        }
    }
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "NET op %u: error %d (%s)", (unsigned)n.op, (int)err, what);
        s_want = SRP_ZB_NET_STOP;
        set_state(SRP_ZB_ST_IDLE);
        svc_err_text(s, what);
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}

static int h_state(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    int rc = guard(s);
    srp_zb_state_t st;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
    build_state(&st);
    zb_unlock();
    *rsp_len = srp_zb_state_put(rsp, cap, &st);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static uint8_t page_max(const srp_zb_page_t *p, size_t cap, size_t hdr_len, size_t rec_len)
{
    size_t room = (cap - hdr_len) / rec_len;
    size_t m = p->max ? p->max : SRP_ZB_LIST_MAX;
    m = m > SRP_ZB_LIST_MAX ? SRP_ZB_LIST_MAX : m;
    return (uint8_t)(m > room ? room : m);
}

static void nbr_rec(const ezb_nwk_neighbor_info_t *ni, srp_zb_nbr_t *r)
{
    memset(r, 0, sizeof(*r));
    r->short_addr = ni->short_addr;
    memcpy(r->ieee, &ni->ieee_addr, SRP_ZB_ADDR_LEN);
    r->relationship = ni->relationship <= SRP_ZB_REL_OTHER ? ni->relationship : SRP_ZB_REL_OTHER;
    r->flags = (ni->rx_on_when_idle ? SRP_ZB_NBR_F_RX_ON : 0) | (ni->outgoing_cost != 0 ? SRP_ZB_NBR_F_FRESH : 0);
    r->lqi = ni->lqi;
    r->rssi = ni->rssi;
    r->outgoing_cost = ni->outgoing_cost;
    r->age = ni->age;
    if (ni->relationship == EZB_NWK_RELATIONSHIP_CHILD) {
        uint32_t sec = ni->timeout_counter / 1000;
        r->child_timeout_s = sec > 0xFFFF ? 0xFFFF : (uint16_t)sec;
    }
}

static int h_nbr(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    int rc = guard(s);
    srp_zb_page_t p;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_page_get(req->payload, req->len, &p)) {
        return bad(s, "NBR: first index and max");
    }
    uint8_t max = page_max(&p, cap, SRP_ZB_LIST_HDR_LEN, SRP_ZB_NBR_LEN), n = 0;
    uint32_t total = 0;
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
    ezb_nwk_info_iterator_t it = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_neighbor_info_t ni;
    while (ezb_nwk_get_next_neighbor(&it, &ni) == EZB_ERR_NONE) {
        if (total >= p.first && n < max) {
            nbr_rec(&ni, &s_nbr_page[n++]);
        }
        total++;
    }
    zb_unlock();
    *rsp_len = srp_zb_nbr_list_put(rsp, cap, total > 0xFFFF ? 0xFFFF : (uint16_t)total, s_nbr_page, n);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_route(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    int rc = guard(s);
    srp_zb_page_t p;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_page_get(req->payload, req->len, &p)) {
        return bad(s, "ROUTE: first index and max");
    }
    uint8_t max = page_max(&p, cap, SRP_ZB_LIST_HDR_LEN, SRP_ZB_ROUTE_LEN), n = 0;
    uint32_t total = 0;
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
    ezb_nwk_info_iterator_t it = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_route_info_t ri;
    while (ezb_nwk_get_next_route(&it, &ri) == EZB_ERR_NONE) {
        if (total >= p.first && n < max) {
            srp_zb_route_t *r = &s_route_page[n++];
            r->dest = ri.dest_addr;
            r->next_hop = ri.next_hop_addr;
            r->status = ri.flags.status & 3;
            r->flags = (ri.flags.many_to_one ? SRP_ZB_RT_F_MANY_TO_ONE : 0) |
                       (ri.flags.route_record_required ? SRP_ZB_RT_F_RECORD_REQUIRED : 0) |
                       (ri.flags.no_route_cache ? SRP_ZB_RT_F_NO_CACHE : 0);
        }
        total++;
    }
    zb_unlock();
    *rsp_len = srp_zb_route_list_put(rsp, cap, total > 0xFFFF ? 0xFFFF : (uint16_t)total, s_route_page, n);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_stats(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    if (!c5r_mode_running(SRP_MODE_ZIGBEE)) {
        return SRP_ERR_MODE;
    }
    (void)s;
    /* esp-zigbee-lib 2.1.0 has no packet counters: those fields are SRP_ZB_COUNTER_NA. */
    srp_zb_stats_t st = {.tx = SRP_ZB_COUNTER_NA, .rx = SRP_ZB_COUNTER_NA, .retries = SRP_ZB_COUNTER_NA,
                         .no_ack = SRP_ZB_COUNTER_NA, .route_discoveries = SRP_ZB_COUNTER_NA,
                         .heap_free = (uint32_t)esp_get_free_heap_size(),
                         .heap_min = (uint32_t)esp_get_minimum_free_heap_size()};
    *rsp_len = srp_zb_stats_put(rsp, cap, &st);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

/* --- scans --- */

/* The callbacks' user_ctx carries the scan's number; a callback of a forgotten scan is dropped (see s_scan_gen). */
static bool scan_current(void *ctx)
{
    return (uint32_t)(uintptr_t)ctx == s_scan_gen;
}

static void scan_done(uint8_t status, void *ctx)
{
    uint8_t kind = s_scan_kind, n = s_scan_n;
    size_t len = srp_zb_scan_ev_put(s_scan_ev, sizeof(s_scan_ev), kind, status == SRP_ZB_SCAN_DONE && s_scan_cut ? SRP_ZB_SCAN_TRUNCATED : status, n, s_scan_rec);
    len = srp_zb_scan_ev_tail_put(s_scan_ev, sizeof(s_scan_ev), len, s_scan_token, s_scan_mask, (uint16_t)(uintptr_t)ctx);
    if (s_svc && len) {
        svc_event(s_svc, SRP_T_ZB_SCAN, s_scan_ev, len);
    }
    s_scan_busy = false;        /* after the event: a scan accepted now sends its OK after this end event */
}

static void beacon_cb(ezb_nwk_active_scan_result_t *r, void *ctx)
{
    if (!scan_current(ctx)) {
        return;
    }
    if (!r) {
        scan_done(SRP_ZB_SCAN_DONE, ctx);
        return;
    }
    if (s_scan_n >= SRP_ZB_BEACON_MAX) {
        s_scan_cut = true;
        return;
    }
    srp_zb_beacon_t b = {.channel = r->channel_number, .pan_id = r->panid, .short_addr = r->shortaddr, .lqi = r->lqa,
                         .rssi = r->rssi,
                         .flags = (r->permit_join ? SRP_ZB_BCN_F_PERMIT_JOIN : 0) |
                                  (r->router_capacity ? SRP_ZB_BCN_F_ROUTER_ROOM : 0) |
                                  (r->enddev_capacity ? SRP_ZB_BCN_F_ENDDEV_ROOM : 0)};
    memcpy(b.ext_pan, &r->extpanid, SRP_ZB_ADDR_LEN);
    if (srp_zb_beacon_put(s_scan_rec + (size_t)s_scan_n * SRP_ZB_BEACON_LEN, SRP_ZB_BEACON_LEN, &b)) {
        s_scan_n++;
    }
}

static void energy_cb(ezb_nwk_ed_scan_result_t *r, void *ctx)
{
    if (!scan_current(ctx)) {
        return;
    }
    if (!r) {
        scan_done(SRP_ZB_SCAN_DONE, ctx);
        return;
    }
    if (s_scan_n < ENERGY_MAX &&
        srp_zb_energy_put(s_scan_rec + (size_t)s_scan_n * SRP_ZB_ENERGY_LEN, SRP_ZB_ENERGY_LEN, r->channel_number, r->max_rssi)) {
        s_scan_n++;
    }
}

static int h_scan(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard(s);
    srp_zb_scan_req_t q;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_scan_req_get(req->payload, req->len, &q)) {
        return bad(s, "SCAN: kind, channel mask (11-26) or dwell (0-1000 ms) out of range");
    }
    if (s_scan_busy && (esp_timer_get_time() - s_scan_t0_us) / 1000 > SCAN_STUCK_MS) {
        ESP_LOGW(TAG, "the previous scan never reported its end; forgetting it");
        s_scan_gen++;           /* its callbacks, if they still come, are dropped */
        s_scan_busy = false;
    }
    if (s_scan_busy || (s_state != SRP_ZB_ST_IDLE && s_state != SRP_ZB_ST_JOINED && s_state != SRP_ZB_ST_FORMED)) {
        return busy(s, "a scan or a join is running");
    }
    *rsp_len = 0;
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
    uint32_t gen = ++s_scan_gen;    /* with the stack lock held: no callback runs while the state is reset */
    s_scan_kind = q.kind;
    s_scan_n = 0;
    s_scan_cut = false;
    s_scan_token = q.token;
    s_scan_mask = q.channel_mask;
    ezb_nwk_scan_req_t sr = {
        .scan_type = q.kind == SRP_ZB_SCAN_ENERGY ? EZB_NWK_SCAN_TYPE_ED : EZB_NWK_SCAN_TYPE_ACTIVE,
        .scan_duration = srp_zb_scan_exp(q.dwell_ms),
        .scan_channels = q.channel_mask,
        .user_ctx = (void *)(uintptr_t)gen,
    };
    if (q.kind == SRP_ZB_SCAN_ENERGY) {
        sr.ed_scan_cb = energy_cb;
    } else {
        apply_power(s);         /* beacon requests transmit */
        sr.active_scan_cb = beacon_cb;
    }
    s_scan_busy = true;
    s_scan_t0_us = esp_timer_get_time();
    ezb_err_t err = ezb_nwk_scan(&sr);
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        s_scan_busy = false;
        ESP_LOGW(TAG, "scan refused: %d", (int)err);
        svc_err_text(s, "the stack refused the scan (radio busy?)");
        return SRP_ERR_BUSY;
    }
    return SRP_OK;
}

/* --- live link samples --- */

static void link_sample(void *arg)
{
    (void)arg;
    if (!s_link_on || !s_ready) {
        return;
    }
    link_prev_t cur[LINK_TRACK_MAX];
    uint16_t n = 0;
    if (!zb_lock()) {
        return;                 /* skip this sample */
    }
    ezb_nwk_info_iterator_t it = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_neighbor_info_t ni;
    while (n < LINK_TRACK_MAX && ezb_nwk_get_next_neighbor(&it, &ni) == EZB_ERR_NONE) {
        cur[n++] = (link_prev_t){true, ni.short_addr, ni.lqi, ni.rssi, ni.outgoing_cost != 0};
    }
    zb_unlock();
    uint32_t t = now_ms();
    link_prev_t next[LINK_TRACK_MAX];
    memset(next, 0, sizeof(next));
    for (uint16_t i = 0; i < n; i++) {
        const link_prev_t *old = NULL;
        for (int j = 0; j < LINK_TRACK_MAX; j++) {
            if (s_prev[j].used && s_prev[j].short_addr == cur[i].short_addr) {
                old = &s_prev[j];
                break;
            }
        }
        next[i] = cur[i];
        if (!old || old->lqi != cur[i].lqi || old->rssi != cur[i].rssi || old->fresh != cur[i].fresh) {
            uint8_t buf[SRP_ZB_LINK_EV_LEN];
            srp_zb_link_ev_t e = {.short_addr = cur[i].short_addr, .lqi = cur[i].lqi, .rssi = cur[i].rssi,
                                  .fresh = cur[i].fresh, .uptime_ms = t};
            if (s_svc && srp_zb_link_ev_put(buf, sizeof(buf), &e)) {
                svc_event(s_svc, SRP_T_ZB_LINK, buf, sizeof(buf));
            }
        }
    }
    memcpy(s_prev, next, sizeof(s_prev));
}

static int h_link(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard(s);
    srp_zb_link_req_t q;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_link_req_get(req->payload, req->len, &q)) {
        return bad(s, "LINK: on 0 or 1, interval 5-60 s");
    }
    *rsp_len = 0;
    esp_timer_stop(s_link_timer);
    esp_timer_stop(s_kick_timer);
    s_link_on = q.on;
    if (q.on) {
        memset(s_prev, 0, sizeof(s_prev));      /* the first sample sends every neighbour */
        esp_timer_start_periodic(s_link_timer, (uint64_t)q.interval_s * 1000000u);
        esp_timer_start_once(s_kick_timer, 200000);
    }
    return SRP_OK;
}

/* --- the write side: one request that waits on air at a time --- */

static uint8_t zdo_status_of(ezb_err_t err, uint8_t rsp_status)
{
    return err == EZB_ERR_NONE ? rsp_status : (uint8_t)EZB_ZDP_STATUS_TIMEOUT;
}

static void permit_cb(const ezb_zdo_nwk_mgmt_permit_joining_req_result_t *r, void *ctx)
{
    uint16_t tok;
    if (!req_claim(REQ_PERMIT, CTX_GEN(ctx), &tok)) {
        return;
    }
    if (r && r->error == EZB_ERR_NONE && (!r->rsp || r->rsp->status == EZB_ZDP_STATUS_SUCCESS)) {
        send_result_tok(tok, SRP_ZB_RES_OK, 0, NULL);
    } else {
        send_result_tok(tok, SRP_ZB_RES_ZDO, r ? zdo_status_of(r->error, r->rsp ? r->rsp->status : 0) : (uint8_t)EZB_ZDP_STATUS_TIMEOUT, "permit join failed");
    }
}

static int h_permit(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard(s);
    srp_zb_permit_t p;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_permit_get(req->payload, req->len, &p)) {
        return bad(s, "PERMIT: seconds, target short address and token (not 0)");
    }
    if (s_state != SRP_ZB_ST_FORMED) {
        svc_err_text(s, "PERMIT only on a network this C5 formed");
        return SRP_ERR_DENIED;
    }
    *rsp_len = 0;
    if (p.target == SRP_ZB_TARGET_SELF) {
        if (!zb_lock()) {
            return busy(s, "the stack is busy");
        }
        ezb_err_t err = p.seconds == 0 ? ezb_bdb_close_network() : ezb_bdb_open_network(p.seconds);
        zb_unlock();
        if (err != EZB_ERR_NONE) {
            svc_err_text(s, "the stack refused");
            return SRP_ERR_INTERNAL;
        }
        return SRP_OK;
    }
    uint32_t gen;
    if (!req_take(REQ_PERMIT, p.token, p.target, &gen)) {
        return busy(s, "another request is waiting for its answer");
    }
    ezb_zdo_nwk_mgmt_permit_joining_req_t q = {.dst_nwk_addr = p.target, .field = {.permit_duration = p.seconds, .tc_significance = 1},
                                               .cb = permit_cb, .user_ctx = GEN_CTX(gen)};
    if (!zb_lock()) {
        req_claim(REQ_PERMIT, gen, NULL);
        return busy(s, "the stack is busy");
    }
    ezb_err_t err = ezb_zdo_nwk_mgmt_permit_joining_req(&q);
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        req_claim(REQ_PERMIT, gen, NULL);
        svc_err_text(s, "the stack refused the request");
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}

static int h_leave(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard_err(s);
    srp_zb_leave_t l;
    uint32_t gen;
    int how;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_leave_get(req->payload, req->len, &l)) {
        return bad(s, "LEAVE: target, flags and token (not 0)");
    }
    if (l.target != SRP_ZB_TARGET_SELF || l.flags != 0) {
        svc_err_text(s, "only this C5 (target 0xFFFE, flags 0) can leave; removing other devices is not built");
        return SRP_ERR_DENIED;
    }
    if (!on_network() && s_state != SRP_ZB_ST_DETACHED && s_state != SRP_ZB_ST_ERROR) {
        return no_net(s);
    }
    *rsp_len = 0;
    if (!req_take(REQ_LEAVE, l.token, SRP_ZB_TARGET_SELF, &gen)) {
        return busy(s, "another request is waiting for its answer");
    }
    rc = forget(s, &how);       /* on a network: a local reset, which the LEAVE signal ends with the result */
    if (rc != SRP_OK) {
        req_claim(REQ_LEAVE, gen, NULL);
        return rc;
    }
    if (how != FORGOT_RESET && req_claim(REQ_LEAVE, gen, NULL)) {
        send_result_tok(l.token, SRP_ZB_RES_OK, 0, how == FORGOT_NOTHING ? "on no network: idle" : "the C5 restarts");
    }
    return SRP_OK;
}

static void lqi_cb(const ezb_zdo_nwk_mgmt_lqi_req_result_t *r, void *ctx)
{
    (void)ctx;
    static uint8_t ev[SRP_ZB_LQI_EV_HDR_LEN + SRP_ZB_LQI_MAX * SRP_ZB_LQI_REC_LEN];
    srp_zb_lqi_rec_t rec[SRP_ZB_LQI_MAX];
    uint16_t tok, target = s_req_short;
    if (!req_claim(REQ_LQI, CTX_GEN(ctx), &tok)) {
        return;
    }
    if (!r || r->error != EZB_ERR_NONE || !r->rsp) {
        send_result_tok(tok, SRP_ZB_RES_ZDO, (uint8_t)EZB_ZDP_STATUS_TIMEOUT, "mgmt_lqi: no answer");
        return;
    }
    const ezb_zdp_nwk_mgmt_lqi_rsp_field_t *f = r->rsp;
    uint8_t n = 0;
    for (; f->status == EZB_ZDP_STATUS_SUCCESS && f->neighbor_table_list && n < f->neighbor_table_list_count && n < SRP_ZB_LQI_MAX; n++) {
        const ezb_zdp_nwk_mgmt_lqi_neighbor_table_entry_t *e = &f->neighbor_table_list[n];
        memset(&rec[n], 0, sizeof(rec[n]));
        rec[n].short_addr = e->nwk_addr;
        memcpy(rec[n].ieee, &e->extended_addr, SRP_ZB_ADDR_LEN);
        rec[n].dev_type = e->device_type;            /* the raw Zigbee values, as they came */
        rec[n].rx_on = e->rx_on_when_idle;
        rec[n].relationship = e->affinity;
        rec[n].permit = e->permit_joining;
        rec[n].depth = e->device_depth;
        rec[n].lqi = e->lqa;
    }
    size_t len = srp_zb_lqi_ev_put(ev, sizeof(ev), tok, f->status, target, f->neighbor_table_entries, f->start_index, rec, n);
    if (s_svc && len) {
        svc_event(s_svc, SRP_T_ZB_MGMT_LQI, ev, len);
    }
}

static int h_mgmt_lqi(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard(s);
    srp_zb_lqi_req_t q;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_lqi_req_get(req->payload, req->len, &q)) {
        return bad(s, "MGMT_LQI: target short address, start index and token (not 0)");
    }
    if (!on_network()) {
        return no_net(s);
    }
    *rsp_len = 0;
    uint32_t gen;
    if (!req_take(REQ_LQI, q.token, q.target, &gen)) {
        return busy(s, "another request is waiting for its answer");
    }
    ezb_zdo_nwk_mgmt_lqi_req_t z = {.dst_nwk_addr = q.target, .field = {.start_index = q.start}, .cb = lqi_cb, .user_ctx = GEN_CTX(gen)};
    if (!zb_lock()) {
        req_claim(REQ_LQI, gen, NULL);
        return busy(s, "the stack is busy");
    }
    ezb_err_t err = ezb_zdo_nwk_mgmt_lqi_req(&z);
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        req_claim(REQ_LQI, gen, NULL);
        svc_err_text(s, "the stack refused the request");
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}

static void disc_send(const srp_zb_disc_ev_t *e)
{
    static uint8_t ev[SRP_ZB_DISC_EV_HDR_LEN + SRP_ZB_DISC_SIMPLE_LEN + 4 * SRP_ZB_CLUSTER_MAX];
    size_t len = srp_zb_disc_ev_put(ev, sizeof(ev), e);
    if (s_svc && len) {
        svc_event(s_svc, SRP_T_ZB_DISCOVER, ev, len);
    }
}

static void active_ep_cb(const ezb_zdo_active_ep_req_result_t *r, void *ctx)
{
    uint16_t tok, short_addr = s_req_short;
    if (!req_claim(REQ_DISC, CTX_GEN(ctx), &tok)) {
        return;
    }
    static srp_zb_disc_ev_t e;
    memset(&e, 0, sizeof(e));
    e.token = tok;
    e.what = SRP_ZB_DISC_ENDPOINTS;
    e.short_addr = short_addr;
    if (!r || r->error != EZB_ERR_NONE || !r->rsp) {
        e.status = (uint8_t)EZB_ZDP_STATUS_TIMEOUT;
    } else {
        e.status = r->rsp->status;
        if (e.status == EZB_ZDP_STATUS_SUCCESS && r->rsp->active_ep_list) {
            e.ep_count = r->rsp->active_ep_count > SRP_ZB_EP_MAX ? SRP_ZB_EP_MAX : r->rsp->active_ep_count;
            memcpy(e.eps, r->rsp->active_ep_list, e.ep_count);
        }
    }
    disc_send(&e);
}

static void simple_desc_cb(const ezb_zdo_simple_desc_req_result_t *r, void *ctx)
{
    uint16_t tok, short_addr = s_req_short;
    if (!req_claim(REQ_DISC, CTX_GEN(ctx), &tok)) {
        return;
    }
    static srp_zb_disc_ev_t e;
    memset(&e, 0, sizeof(e));
    e.token = tok;
    e.what = SRP_ZB_DISC_SIMPLE;
    e.short_addr = short_addr;
    if (!r || r->error != EZB_ERR_NONE || !r->rsp) {
        e.status = (uint8_t)EZB_ZDP_STATUS_TIMEOUT;
    } else {
        e.status = r->rsp->status;
        if (e.status == EZB_ZDP_STATUS_SUCCESS) {
            const ezb_af_simple_desc_t *d = &r->rsp->desc;
            e.endpoint = d->ep_id;
            e.profile = d->app_profile_id;
            e.device_id = d->app_device_id;
            e.device_version = d->app_device_version;
            e.n_in = d->app_input_cluster_count > SRP_ZB_CLUSTER_MAX ? SRP_ZB_CLUSTER_MAX : d->app_input_cluster_count;
            e.n_out = d->app_output_cluster_count > SRP_ZB_CLUSTER_MAX ? SRP_ZB_CLUSTER_MAX : d->app_output_cluster_count;
            e.cut = (d->app_input_cluster_count > SRP_ZB_CLUSTER_MAX ? SRP_ZB_DISC_F_IN_CUT : 0) |
                    (d->app_output_cluster_count > SRP_ZB_CLUSTER_MAX ? SRP_ZB_DISC_F_OUT_CUT : 0);
            for (unsigned i = 0; d->app_cluster_list && i < e.n_in; i++) {
                e.clusters[i] = d->app_cluster_list[i];
            }
            for (unsigned i = 0; d->app_cluster_list && i < e.n_out; i++) {
                e.clusters[e.n_in + i] = d->app_cluster_list[d->app_input_cluster_count + i];
            }
        }
    }
    disc_send(&e);
}

static int h_discover(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard(s);
    srp_zb_discover_t d;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_discover_get(req->payload, req->len, &d)) {
        return bad(s, "DISCOVER: short address, what (1 or 2), endpoint 1-240 and token (not 0)");
    }
    if (d.what == SRP_ZB_DISC_ATTRIBUTES) {
        svc_err_text(s, "attribute discovery is not built into this image yet");
        return SRP_ERR_UNSUPPORTED;
    }
    if (!on_network()) {
        return no_net(s);
    }
    *rsp_len = 0;
    uint32_t gen;
    if (!req_take(REQ_DISC, d.token, d.short_addr, &gen)) {
        return busy(s, "another request is waiting for its answer");
    }
    if (!zb_lock()) {
        req_claim(REQ_DISC, gen, NULL);
        return busy(s, "the stack is busy");
    }
    ezb_err_t err;
    if (d.what == SRP_ZB_DISC_ENDPOINTS) {
        ezb_zdo_active_ep_req_t z = {.dst_nwk_addr = d.short_addr, .field = {.nwk_addr_of_interest = d.short_addr},
                                     .cb = active_ep_cb, .user_ctx = GEN_CTX(gen)};
        err = ezb_zdo_active_ep_req(&z);
    } else {
        ezb_zdo_simple_desc_req_t z = {.dst_nwk_addr = d.short_addr,
                                       .field = {.nwk_addr_of_interest = d.short_addr, .endpoint = d.endpoint},
                                       .cb = simple_desc_cb, .user_ctx = GEN_CTX(gen)};
        err = ezb_zdo_simple_desc_req(&z);
    }
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        req_claim(REQ_DISC, gen, NULL);
        svc_err_text(s, "the stack refused the request");
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}

static int h_zcl_read(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard(s);
    srp_zb_read_t r;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_read_get(req->payload, req->len, &r)) {
        return bad(s, "ZCL_READ: short address, endpoint 1-240, cluster, 1-16 attributes, manufacturer code, token (not 0)");
    }
    if (!on_network()) {
        return no_net(s);
    }
    *rsp_len = 0;
    uint32_t gen;
    if (REQ_KIND(__atomic_load_n(&s_req, __ATOMIC_SEQ_CST)) != REQ_NONE) {
        return busy(s, "another request is waiting for its answer");
    }
    s_req_ep = r.endpoint;          /* the slot is free and this task is its only taker: its fields are ours */
    s_req_cluster = r.cluster;
    if (!req_take(REQ_READ, r.token, r.short_addr, &gen)) {
        return busy(s, "another request is waiting for its answer");
    }
    static uint16_t attrs[SRP_ZB_READ_MAX];
    memcpy(attrs, r.attr, (size_t)r.n * sizeof(uint16_t));
    ezb_zcl_read_attr_cmd_t c = {
        .cmd_ctrl = {.dst_addr = EZB_ADDRESS_SHORT(r.short_addr), .dst_ep = r.endpoint, .src_ep = MAIN_EP,
                     .cluster_id = r.cluster, .manuf_code = r.manuf,
                     .fc = {.manuf_specific = r.manuf != 0, .direction = 0, .dis_default_rsp = 0},
                     .cnf_ctx = {.cb = zcl_cnf, .user_ctx = GEN_CTX(gen)}},
        .payload = {.attr_number = r.n, .attr_field = attrs},
    };
    if (!zb_lock()) {
        req_claim(REQ_READ, gen, NULL);
        return busy(s, "the stack is busy");
    }
    ezb_err_t err = ezb_zcl_read_attr_cmd_req(&c);
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        req_claim(REQ_READ, gen, NULL);
        svc_err_text(s, "the stack refused the request");
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}

static uint16_t secs_sat(uint32_t sec)
{
    return sec > 0xFFFE ? 0xFFFE : (uint16_t)sec;
}

static int h_devices(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    int rc = guard(s);
    srp_zb_page_t p;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_page_get(req->payload, req->len, &p)) {
        return bad(s, "DEVICES: first index and max");
    }
    uint8_t max = page_max(&p, cap, SRP_ZB_DEV_HDR_LEN, SRP_ZB_DEV_LEN);
    uint32_t total = 0, t = now_ms();
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
    uint16_t self = ezb_nwk_get_short_address();
    /* The neighbour table first, then the announced devices it does not hold. */
    ezb_nwk_info_iterator_t it = EZB_NWK_INFO_ITERATOR_INIT;
    ezb_nwk_neighbor_info_t ni;
    uint32_t period = ezb_nwk_get_link_status_period();
    while (total < SRP_ZB_LIST_MAX + DEV_MAX && ezb_nwk_get_next_neighbor(&it, &ni) == EZB_ERR_NONE) {
        srp_zb_dev_t *d = &s_dev_all[total++];
        memset(d, 0, sizeof(*d));
        d->short_addr = ni.short_addr;
        memcpy(d->ieee, &ni.ieee_addr, SRP_ZB_ADDR_LEN);
        d->node_type = ni.device_type <= SRP_ZB_ROLE_END_DEVICE ? ni.device_type : SRP_ZB_ROLE_NONE;
        d->lqi = ni.lqi;
        d->parent = ni.relationship == EZB_NWK_RELATIONSHIP_CHILD ? self : SRP_ZB_PARENT_NA;
        d->last_seen_s = SRP_ZB_LAST_SEEN_NA;
        if (ni.device_type == EZB_NWK_DEVICE_TYPE_ROUTER && ni.relationship != EZB_NWK_RELATIONSHIP_CHILD) {
            d->last_seen_s = secs_sat((uint32_t)ni.age * period);       /* link status periods since its last link status */
        }
        for (int i = 0; i < DEV_MAX; i++) {
            if (s_devs[i].used && s_devs[i].short_addr == ni.short_addr) {
                uint16_t a = secs_sat((t - s_devs[i].seen_ms) / 1000);
                d->last_seen_s = d->last_seen_s == SRP_ZB_LAST_SEEN_NA || a < d->last_seen_s ? a : d->last_seen_s;
            }
        }
    }
    uint32_t from_nbr = total;
    for (int i = 0; i < DEV_MAX && total < SRP_ZB_LIST_MAX + DEV_MAX; i++) {
        bool dup = false;
        if (!s_devs[i].used) {
            continue;
        }
        for (uint32_t j = 0; j < from_nbr; j++) {
            dup = dup || s_dev_all[j].short_addr == s_devs[i].short_addr;
        }
        if (!dup) {
            srp_zb_dev_t *d = &s_dev_all[total++];
            d->short_addr = s_devs[i].short_addr;
            memcpy(d->ieee, s_devs[i].ieee, SRP_ZB_ADDR_LEN);
            d->node_type = s_devs[i].node_type;
            d->flags = SRP_ZB_DEV_F_NOT_NBR;
            d->lqi = 0;
            d->parent = SRP_ZB_PARENT_NA;
            d->last_seen_s = secs_sat((t - s_devs[i].seen_ms) / 1000);
        }
    }
    zb_unlock();
    uint8_t n = 0;
    if (p.first < total) {
        n = (uint8_t)(total - p.first > max ? max : total - p.first);
    }
    *rsp_len = srp_zb_dev_list_put(rsp, cap, (uint16_t)total, s_dev_all + (n ? p.first : 0), n);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_unsupported(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    if (!c5r_mode_running(SRP_MODE_ZIGBEE)) {
        return SRP_ERR_MODE;
    }
    svc_err_text(s, "not built into this image yet");
    return SRP_ERR_UNSUPPORTED;
}

/* --- the mode --- */

static void init(svc_t *s)
{
    s_svc = s;
    static const struct {
        uint8_t type;
        svc_handler_t h;
    } table[] = {
        {SRP_T_ZB_NET, h_net}, {SRP_T_ZB_STATE, h_state}, {SRP_T_ZB_PERMIT, h_permit},
        {SRP_T_ZB_LEAVE, h_leave}, {SRP_T_ZB_NBR, h_nbr}, {SRP_T_ZB_ROUTE, h_route},
        {SRP_T_ZB_MGMT_LQI, h_mgmt_lqi}, {SRP_T_ZB_LINK, h_link}, {SRP_T_ZB_DEVICES, h_devices},
        {SRP_T_ZB_DISCOVER, h_discover}, {SRP_T_ZB_ZCL_READ, h_zcl_read}, {SRP_T_ZB_ZCL_WRITE, h_unsupported},
        {SRP_T_ZB_SCAN, h_scan}, {SRP_T_ZB_OTA, h_unsupported}, {SRP_T_ZB_STATS, h_stats},
        /* 0x9F ZB_RESULT is an event only: a request of that type gets SRP_ERR_UNKNOWN */
    };
    for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        svc_register(s, table[i].type, table[i].h);
    }
    s_up = xSemaphoreCreateBinary();
    const esp_timer_create_args_t a_restart = {.callback = restart_cb, .name = "zb_restart"};
    const esp_timer_create_args_t a_link = {.callback = link_sample, .name = "zb_link"};
    const esp_timer_create_args_t a_kick = {.callback = link_sample, .name = "zb_kick"};
    const esp_timer_create_args_t a_retry = {.callback = retry_cb, .name = "zb_retry"};
    esp_timer_create(&a_restart, &s_restart_timer);
    esp_timer_create(&a_link, &s_link_timer);
    esp_timer_create(&a_kick, &s_kick_timer);
    esp_timer_create(&a_retry, &s_retry_timer);
    const esp_timer_create_args_t a_req = {.callback = req_timeout, .name = "zb_req"};
    esp_timer_create(&a_req, &s_req_timer);
}

static int start(svc_t *s)
{
    static int8_t cap;
    if (s_started || s_restarting) {
        svc_err_text(s, "the Zigbee stack runs once per start: the C5 is restarting");
        return SRP_ERR_BUSY;
    }
    s_started = true;               /* even a failed start cannot be undone: the stack may hold memory */
    s_ready = false;
    s_state = SRP_ZB_ST_IDLE;
    s_want = SRP_ZB_NET_STOP;
    s_scan_busy = false;
    s_tx_req = 0;
    cap = tx_cap(s);
    esp_err_t err = storage_start();
    if (err != ESP_OK) {
        svc_err_text(s, "the stack's storage partition does not start");
        arm_restart();
        return SRP_ERR_INTERNAL;
    }
    if (xTaskCreate(stack_task, "zb_main", STACK_TASK_STACK, &cap, STACK_TASK_PRIO, NULL) != pdPASS) {
        svc_err_text(s, "no memory for the stack's task");
        arm_restart();
        return SRP_ERR_INTERNAL;
    }
    if (xSemaphoreTake(s_up, pdMS_TO_TICKS(START_WAIT_MS)) != pdTRUE || s_init_err != ESP_OK) {
        ESP_LOGE(TAG, "the stack did not start: %s", s_init_err ? esp_err_to_name(s_init_err) : "timeout");
        svc_err_text(s, "the Zigbee stack did not start");
        arm_restart();
        return SRP_ERR_INTERNAL;
    }
    ESP_LOGI(TAG, "Zigbee stack %s started as a router (it forms as the coordinator on request), free heap %u", esp_zigbee_get_version_string(),
             (unsigned)esp_get_free_heap_size());
    return SRP_OK;
}

static void stop(svc_t *s)
{
    (void)s;
    s_link_on = false;
    esp_timer_stop(s_link_timer);
    esp_timer_stop(s_kick_timer);
    esp_timer_stop(s_retry_timer);
    esp_timer_stop(s_req_timer);
    __atomic_store_n(&s_req, REQ_GEN(__atomic_load_n(&s_req, __ATOMIC_SEQ_CST)) << 8, __ATOMIC_SEQ_CST);
    s_want = SRP_ZB_NET_STOP;
    if (s_started) {
        arm_restart();      /* the stack cannot be unloaded: a fresh start is the only clean one */
    }
}

const c5r_mode_t c5r_mode_zigbee = {SRP_MODE_ZIGBEE, SRP_CAP_ZIGBEE, init, start, stop};

#endif /* CONFIG_C5R_MODE_ZIGBEE */
