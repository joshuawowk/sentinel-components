/*
 * Zigbee radio mode (SRP_MODE_ZIGBEE): a Zigbee network seen and driven through the stack. Message types
 * 0x90-0x9F and their payloads: srp_msg.h and sapp_radio/shared/srp_zigbee.h.
 *
 * Answered here: NET (join as a router, form as the coordinator), STATE, PERMIT, LEAVE (this C5 only), NBR,
 * ROUTE, MGMT_LQI, LINK, DEVICES, DISCOVER, ZCL_READ, SCAN and STATS (and the RESULT event). ZCL_WRITE and
 * OTA answer SRP_ERR_UNSUPPORTED. Nothing transmits until the Tab5 asks: a beacon scan sends beacon requests,
 * NET takes part in a network, and the rest talk to a device of the network this C5 is on. Starting the mode
 * starts the stack with no commissioning, so on a factory-new C5 nothing is sent until a request says so.
 * One request that waits on air (PERMIT or MGMT_LQI to another device, LEAVE, DISCOVER, ZCL_READ) runs at a
 * time. The network key of a network this C5 forms is made here from the hardware random generator, handed to
 * the stack, and never read back, logged or sent.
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
static esp_err_t s_init_err;
static uint32_t s_net_mask;                 /* the channels a NET request named */
static int8_t s_tx_req;                     /* power a NET request asked for; 0: the stack's default */

/* Scan: the callbacks run on the stack's task and fill these; the end of the scan sends the event. */
static volatile bool s_scan_busy;
static uint8_t s_scan_kind;
static uint8_t s_scan_n;
static bool s_scan_cut;
static int64_t s_scan_t0_us;
static uint8_t s_scan_rec[SRP_ZB_BEACON_MAX * SRP_ZB_BEACON_LEN];
static uint8_t s_scan_ev[SRP_ZB_SCAN_EV_HDR_LEN + SRP_ZB_BEACON_MAX * SRP_ZB_BEACON_LEN];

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

/* The one request that waits on air. Slot taken by a handler, released by the stack's callback or the timer. */
enum { REQ_NONE, REQ_PERMIT, REQ_LEAVE, REQ_LQI, REQ_DISC, REQ_READ };
static uint8_t s_req;
static uint16_t s_req_token, s_req_short, s_req_cluster;
static uint8_t s_req_what, s_req_ep;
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

static bool req_take(uint8_t kind, uint16_t token)
{
    uint8_t none = REQ_NONE;
    if (!__atomic_compare_exchange_n(&s_req, &none, kind, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        return false;
    }
    s_req_token = token;
    esp_timer_start_once(s_req_timer, (uint64_t)REQ_STUCK_MS * 1000);
    return true;
}

static void req_done(void)
{
    esp_timer_stop(s_req_timer);
    __atomic_store_n(&s_req, REQ_NONE, __ATOMIC_SEQ_CST);
}

static void req_timeout(void *arg)
{
    (void)arg;
    if (s_req != REQ_NONE) {
        ESP_LOGW(TAG, "request %u got no answer", (unsigned)s_req);
        send_result_tok(s_req_token, SRP_ZB_RES_STACK, 1, "no answer");
        __atomic_store_n(&s_req, REQ_NONE, __ATOMIC_SEQ_CST);
    }
}

static bool on_network(void)
{
    return s_state == SRP_ZB_ST_JOINED || s_state == SRP_ZB_ST_FORMED;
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
        if (status == EZB_BDB_STATUS_SUCCESS) {
            s_ready = true;
            bool factory_new = ezb_bdb_is_factory_new();
            ESP_LOGI(TAG, "stack ready, %s", factory_new ? "factory new" : "network stored");
            set_state(factory_new ? SRP_ZB_ST_IDLE
                                  : (ezb_nwk_get_device_type() == EZB_NWK_DEVICE_TYPE_COORDINATOR ? SRP_ZB_ST_FORMED
                                                                                                  : SRP_ZB_ST_JOINED));
        } else {
            ESP_LOGW(TAG, "initialization failed: %d", (int)status);
            set_state(SRP_ZB_ST_ERROR);
            send_result(SRP_ZB_RES_STACK, (uint8_t)status, "initialization failed");
        }
        break;
    }
    case EZB_BDB_SIGNAL_STEERING: {
        ezb_bdb_comm_status_t status = *(const ezb_bdb_comm_status_t *)ezb_app_signal_get_params(sig);
        if (status == EZB_BDB_STATUS_SUCCESS) {
            s_want = SRP_ZB_NET_STOP;
            set_state(SRP_ZB_ST_JOINED);
        } else if (s_want == SRP_ZB_NET_JOIN) {
            esp_timer_start_once(s_retry_timer, 1000000);      /* a permit-join window may open later: keep looking */
        }
        break;
    }
    case EZB_BDB_SIGNAL_FORMATION: {
        ezb_bdb_comm_status_t status = *(const ezb_bdb_comm_status_t *)ezb_app_signal_get_params(sig);
        s_want = SRP_ZB_NET_STOP;
        ESP_LOGI(TAG, "formation signal: status %d, channel %u, PAN 0x%04x", (int)status, (unsigned)ezb_nwk_get_current_channel(),
                 (unsigned)ezb_nwk_get_panid());
        if (status == EZB_BDB_STATUS_SUCCESS) {
            set_state(SRP_ZB_ST_FORMED);
        } else {
            set_state(SRP_ZB_ST_ERROR);
            send_result(SRP_ZB_RES_STACK, (uint8_t)status, "formation failed");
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
        ESP_LOGI(TAG, "left the network (type %u)", (unsigned)((const ezb_zdo_signal_leave_params_t *)ezb_app_signal_get_params(sig))->leave_type);
        memset(s_devs, 0, sizeof(s_devs));
        s_want = SRP_ZB_NET_STOP;
        set_state(SRP_ZB_ST_IDLE);
        if (s_req == REQ_LEAVE) {
            send_result_tok(s_req_token, SRP_ZB_RES_OK, 0, "left the network");
            req_done();
        } else {
            send_result(SRP_ZB_RES_STACK, 2, "left the network");
        }
        break;
    }
    default:
        break;
    }
    return true;
}

/* ZCL read responses arrive here, on the stack's task. */
static void zcl_action(ezb_zcl_core_action_callback_id_t id, void *message)
{
    if (id != EZB_ZCL_CORE_READ_ATTR_RSP_CB_ID || !message) {
        return;
    }
    ezb_zcl_cmd_read_attr_rsp_message_t *m = message;
    m->out.result = EZB_ZCL_STATUS_SUCCESS;
    if (s_req != REQ_READ || m->info.cluster_id != s_req_cluster) {
        return;
    }
    static uint8_t ev[SRP_ZB_READ_EV_HDR_LEN + SRP_ZB_READ_MAX * (SRP_ZB_READ_REC_HDR_LEN + SRP_ZB_VALUE_MAX)];
    size_t len = 0;
    if (!srp_zb_read_ev_begin(ev, sizeof(ev), &len, s_req_token, s_req_short, s_req_ep, s_req_cluster)) {
        return;
    }
    for (const ezb_zcl_read_attr_rsp_variable_t *v = m->in.variables; v; v = v->next) {
        size_t vl = 0;
        if (v->status == EZB_ZCL_STATUS_SUCCESS && v->attr_value) {
            vl = srp_zb_zcl_value_len(v->attr_type, v->attr_value, SRP_ZB_VALUE_MAX * 4u);
        }
        if (!srp_zb_read_ev_add(ev, sizeof(ev), &len, v->attr_id, v->status, v->attr_type, v->attr_value, vl)) {
            break;
        }
    }
    req_done();
    if (s_svc) {
        svc_event(s_svc, SRP_T_ZB_ZCL_READ, ev, len);
    }
}

static void zcl_cnf(ezb_af_user_cnf_t *cnf, void *ctx)
{
    (void)ctx;
    if (cnf && cnf->status != 0 && s_req == REQ_READ) {
        send_result_tok(s_req_token, SRP_ZB_RES_APS, cnf->status, "the read was not delivered");
        req_done();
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
    ezb_af_ep_desc_t ep = ezb_af_create_endpoint_desc(&ep_cfg);
    ESP_RETURN_ON_FALSE(ep, ESP_ERR_NO_MEM, TAG, "endpoint");
    ezb_zcl_basic_cluster_server_config_t basic_cfg = {
        .zcl_version = EZB_ZCL_BASIC_ZCL_VERSION_DEFAULT_VALUE,
        .power_source = EZB_ZCL_BASIC_POWER_SOURCE_SINGLE_PHASE_MAINS,
    };
    ezb_zcl_cluster_desc_t basic = ezb_zcl_basic_create_cluster_desc(&basic_cfg, EZB_ZCL_CLUSTER_SERVER);
    ESP_RETURN_ON_FALSE(basic, ESP_ERR_NO_MEM, TAG, "basic");
    static uint8_t manuf[] = {7, 'S', 'e', 'n', 't', 'i', 'n', 'e', 'l'};
    static uint8_t model[] = {13, 'Z', 'i', 'g', 'b', 'e', 'e', ' ', 'd', 'o', 'c', 't', 'o', 'r'};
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

/* Storage for the stack: an NVS partition of its own. A table change leaves the previous image's bytes there. */
static esp_err_t storage_start(void)
{
    esp_err_t err = nvs_flash_init_partition(ZB_STORAGE_PARTITION);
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

static int h_net(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard(s);
    srp_zb_net_t n;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_net_get(req->payload, req->len, &n)) {
        return bad(s, "NET: op, channel mask or flags out of range");
    }
    if (n.flags & SRP_ZB_NET_F_FACTORY_NEW) {
        svc_err_text(s, "factory-new first is not built into this image");
        return SRP_ERR_UNSUPPORTED;
    }
    *rsp_len = 0;
    if (n.op == SRP_ZB_NET_STOP) {
        s_want = SRP_ZB_NET_STOP;
        if (s_state == SRP_ZB_ST_SEARCHING || s_state == SRP_ZB_ST_FORMING) {
            if (!zb_lock()) {
                return busy(s, "the stack is busy");
            }
            set_state(SRP_ZB_ST_IDLE);
            zb_unlock();
        }
        return SRP_OK;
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
    if (n.op == SRP_ZB_NET_JOIN) {
        err = ezb_nwk_set_device_type(EZB_NWK_DEVICE_TYPE_ROUTER);      /* it may have been the coordinator before a leave */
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
            ezb_extpanid_t epid;
            uint16_t pan;
            do {
                esp_fill_random(&epid, sizeof(epid));
            } while (epid.u64 == 0);
            do {
                esp_fill_random(&pan, sizeof(pan));
            } while (pan == 0 || pan >= 0xFFF8);
            ezb_nwk_set_extended_panid(&epid);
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

static uint8_t page_max(const srp_zb_page_t *p, size_t cap, size_t rec_len)
{
    size_t room = (cap - SRP_ZB_LIST_HDR_LEN) / rec_len;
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
    uint8_t max = page_max(&p, cap, SRP_ZB_NBR_LEN), n = 0;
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
    uint8_t max = page_max(&p, cap, SRP_ZB_ROUTE_LEN), n = 0;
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

static void scan_done(uint8_t status)
{
    uint8_t kind = s_scan_kind, n = s_scan_n;
    size_t len = srp_zb_scan_ev_put(s_scan_ev, sizeof(s_scan_ev), kind, status == SRP_ZB_SCAN_DONE && s_scan_cut ? SRP_ZB_SCAN_TRUNCATED : status, n, s_scan_rec);
    s_scan_busy = false;        /* before the event, so the Tab5 can ask for the next scan from it */
    if (s_svc && len) {
        svc_event(s_svc, SRP_T_ZB_SCAN, s_scan_ev, len);
    }
}

static void beacon_cb(ezb_nwk_active_scan_result_t *r, void *ctx)
{
    (void)ctx;
    if (!r) {
        scan_done(SRP_ZB_SCAN_DONE);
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
    (void)ctx;
    if (!r) {
        scan_done(SRP_ZB_SCAN_DONE);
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
        s_scan_busy = false;
    }
    if (s_scan_busy || (s_state != SRP_ZB_ST_IDLE && s_state != SRP_ZB_ST_JOINED && s_state != SRP_ZB_ST_FORMED)) {
        return busy(s, "a scan or a join is running");
    }
    *rsp_len = 0;
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
    s_scan_kind = q.kind;
    s_scan_n = 0;
    s_scan_cut = false;
    ezb_nwk_scan_req_t sr = {
        .scan_type = q.kind == SRP_ZB_SCAN_ENERGY ? EZB_NWK_SCAN_TYPE_ED : EZB_NWK_SCAN_TYPE_ACTIVE,
        .scan_duration = srp_zb_scan_exp(q.dwell_ms),
        .scan_channels = q.channel_mask,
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
    (void)ctx;
    if (s_req != REQ_PERMIT) {
        return;
    }
    if (r && r->error == EZB_ERR_NONE && (!r->rsp || r->rsp->status == EZB_ZDP_STATUS_SUCCESS)) {
        send_result_tok(s_req_token, SRP_ZB_RES_OK, 0, NULL);
    } else {
        send_result_tok(s_req_token, SRP_ZB_RES_ZDO, r ? zdo_status_of(r->error, r->rsp ? r->rsp->status : 0) : (uint8_t)EZB_ZDP_STATUS_TIMEOUT, "permit join failed");
    }
    req_done();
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
        return bad(s, "PERMIT: seconds, target short address and token");
    }
    if (!on_network()) {
        return busy(s, "not on a network");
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
    if (!req_take(REQ_PERMIT, p.token)) {
        return busy(s, "another request is waiting for its answer");
    }
    ezb_zdo_nwk_mgmt_permit_joining_req_t q = {.dst_nwk_addr = p.target, .field = {.permit_duration = p.seconds, .tc_significance = 1},
                                               .cb = permit_cb, .user_ctx = NULL};
    if (!zb_lock()) {
        req_done();
        return busy(s, "the stack is busy");
    }
    ezb_err_t err = ezb_zdo_nwk_mgmt_permit_joining_req(&q);
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        req_done();
        svc_err_text(s, "the stack refused the request");
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}

static int h_leave(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    int rc = guard(s);
    srp_zb_leave_t l;
    if (rc != SRP_OK) {
        return rc;
    }
    if (!srp_zb_leave_get(req->payload, req->len, &l)) {
        return bad(s, "LEAVE: target, flags and token");
    }
    if (l.target != SRP_ZB_TARGET_SELF || l.flags != 0) {
        svc_err_text(s, "only this C5 can leave; removing other devices is not built");
        return SRP_ERR_DENIED;
    }
    if (!on_network()) {
        return busy(s, "not on a network");
    }
    *rsp_len = 0;
    if (!req_take(REQ_LEAVE, l.token)) {
        return busy(s, "another request is waiting for its answer");
    }
    if (!zb_lock()) {
        req_done();
        return busy(s, "the stack is busy");
    }
    ezb_bdb_reset_via_local_action();           /* leaves and forgets the network; the LEAVE signal ends it */
    zb_unlock();
    return SRP_OK;
}

static void lqi_cb(const ezb_zdo_nwk_mgmt_lqi_req_result_t *r, void *ctx)
{
    (void)ctx;
    static uint8_t ev[SRP_ZB_LQI_EV_HDR_LEN + SRP_ZB_LQI_MAX * SRP_ZB_LQI_REC_LEN];
    srp_zb_lqi_rec_t rec[SRP_ZB_LQI_MAX];
    if (s_req != REQ_LQI) {
        return;
    }
    if (!r || r->error != EZB_ERR_NONE || !r->rsp) {
        send_result_tok(s_req_token, SRP_ZB_RES_ZDO, (uint8_t)EZB_ZDP_STATUS_TIMEOUT, "mgmt_lqi: no answer");
        req_done();
        return;
    }
    const ezb_zdp_nwk_mgmt_lqi_rsp_field_t *f = r->rsp;
    uint8_t n = 0;
    for (; f->status == EZB_ZDP_STATUS_SUCCESS && f->neighbor_table_list && n < f->neighbor_table_list_count && n < SRP_ZB_LQI_MAX; n++) {
        const ezb_zdp_nwk_mgmt_lqi_neighbor_table_entry_t *e = &f->neighbor_table_list[n];
        memset(&rec[n], 0, sizeof(rec[n]));
        rec[n].short_addr = e->nwk_addr;
        memcpy(rec[n].ieee, &e->extended_addr, SRP_ZB_ADDR_LEN);
        rec[n].dev_type = e->device_type;
        rec[n].relationship = e->affinity <= 3 ? e->affinity : 3;
        rec[n].flags = (e->rx_on_when_idle == 1 ? SRP_ZB_LQI_F_RX_ON : 0) | (e->permit_joining == 1 ? SRP_ZB_LQI_F_PERMIT : 0);
        rec[n].depth = e->device_depth;
        rec[n].lqi = e->lqa;
    }
    size_t len = srp_zb_lqi_ev_put(ev, sizeof(ev), s_req_token, f->status, s_req_short, f->neighbor_table_entries, f->start_index, rec, n);
    req_done();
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
        return bad(s, "MGMT_LQI: target short address, start index and token");
    }
    if (!on_network()) {
        return busy(s, "not on a network");
    }
    *rsp_len = 0;
    if (!req_take(REQ_LQI, q.token)) {
        return busy(s, "another request is waiting for its answer");
    }
    s_req_short = q.target;
    ezb_zdo_nwk_mgmt_lqi_req_t z = {.dst_nwk_addr = q.target, .field = {.start_index = q.start}, .cb = lqi_cb, .user_ctx = NULL};
    if (!zb_lock()) {
        req_done();
        return busy(s, "the stack is busy");
    }
    ezb_err_t err = ezb_zdo_nwk_mgmt_lqi_req(&z);
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        req_done();
        svc_err_text(s, "the stack refused the request");
        return SRP_ERR_INTERNAL;
    }
    return SRP_OK;
}

static void disc_send(const srp_zb_disc_ev_t *e)
{
    static uint8_t ev[SRP_ZB_DISC_EV_HDR_LEN + 8 + 4 * SRP_ZB_CLUSTER_MAX];
    size_t len = srp_zb_disc_ev_put(ev, sizeof(ev), e);
    req_done();
    if (s_svc && len) {
        svc_event(s_svc, SRP_T_ZB_DISCOVER, ev, len);
    }
}

static void active_ep_cb(const ezb_zdo_active_ep_req_result_t *r, void *ctx)
{
    (void)ctx;
    if (s_req != REQ_DISC) {
        return;
    }
    static srp_zb_disc_ev_t e;
    memset(&e, 0, sizeof(e));
    e.token = s_req_token;
    e.what = SRP_ZB_DISC_ENDPOINTS;
    e.short_addr = s_req_short;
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
    (void)ctx;
    if (s_req != REQ_DISC) {
        return;
    }
    static srp_zb_disc_ev_t e;
    memset(&e, 0, sizeof(e));
    e.token = s_req_token;
    e.what = SRP_ZB_DISC_SIMPLE;
    e.short_addr = s_req_short;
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
        return bad(s, "DISCOVER: short address, what (1 or 2), endpoint 1-240 and token");
    }
    if (d.what == SRP_ZB_DISC_ATTRIBUTES) {
        svc_err_text(s, "attribute discovery is not built into this image yet");
        return SRP_ERR_UNSUPPORTED;
    }
    if (!on_network()) {
        return busy(s, "not on a network");
    }
    *rsp_len = 0;
    if (!req_take(REQ_DISC, d.token)) {
        return busy(s, "another request is waiting for its answer");
    }
    s_req_short = d.short_addr;
    if (!zb_lock()) {
        req_done();
        return busy(s, "the stack is busy");
    }
    ezb_err_t err;
    if (d.what == SRP_ZB_DISC_ENDPOINTS) {
        ezb_zdo_active_ep_req_t z = {.dst_nwk_addr = d.short_addr, .field = {.nwk_addr_of_interest = d.short_addr},
                                     .cb = active_ep_cb, .user_ctx = NULL};
        err = ezb_zdo_active_ep_req(&z);
    } else {
        ezb_zdo_simple_desc_req_t z = {.dst_nwk_addr = d.short_addr,
                                       .field = {.nwk_addr_of_interest = d.short_addr, .endpoint = d.endpoint},
                                       .cb = simple_desc_cb, .user_ctx = NULL};
        err = ezb_zdo_simple_desc_req(&z);
    }
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        req_done();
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
        return bad(s, "ZCL_READ: short address, endpoint 1-240, cluster, 1-16 attributes, manufacturer code, token");
    }
    if (!on_network()) {
        return busy(s, "not on a network");
    }
    *rsp_len = 0;
    if (!req_take(REQ_READ, r.token)) {
        return busy(s, "another request is waiting for its answer");
    }
    s_req_short = r.short_addr;
    s_req_ep = r.endpoint;
    s_req_cluster = r.cluster;
    static uint16_t attrs[SRP_ZB_READ_MAX];
    memcpy(attrs, r.attr, (size_t)r.n * sizeof(uint16_t));
    ezb_zcl_read_attr_cmd_t c = {
        .cmd_ctrl = {.dst_addr = EZB_ADDRESS_SHORT(r.short_addr), .dst_ep = r.endpoint, .src_ep = MAIN_EP,
                     .cluster_id = r.cluster, .manuf_code = r.manuf,
                     .fc = {.manuf_specific = r.manuf != 0, .direction = 0, .dis_default_rsp = 0},
                     .cnf_ctx = {.cb = zcl_cnf, .user_ctx = NULL}},
        .payload = {.attr_number = r.n, .attr_field = attrs},
    };
    if (!zb_lock()) {
        req_done();
        return busy(s, "the stack is busy");
    }
    ezb_err_t err = ezb_zcl_read_attr_cmd_req(&c);
    zb_unlock();
    if (err != EZB_ERR_NONE) {
        req_done();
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
    uint8_t max = page_max(&p, cap, SRP_ZB_DEV_LEN);
    uint32_t total = 0, t = now_ms();
    if (!zb_lock()) {
        return busy(s, "the stack is busy");
    }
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
            d->lqi = 0;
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
    s_req = REQ_NONE;
    s_want = SRP_ZB_NET_STOP;
    if (s_started) {
        arm_restart();      /* the stack cannot be unloaded: a fresh start is the only clean one */
    }
}

const c5r_mode_t c5r_mode_zigbee = {SRP_MODE_ZIGBEE, SRP_CAP_ZIGBEE, init, start, stop};

#endif /* CONFIG_C5R_MODE_ZIGBEE */
