/*
 * The Wi-Fi radio mode of the C5 radio service (modes.h, message types in srp_msg.h and
 * srp_wifi.h).
 *
 * Who does what:
 *   - The handlers run on the link task. They check, answer and return at once; anything slow
 *     (a join, a path change, a scan's results) is handed to the mode task.
 *   - The mode task is the only one that sends this mode's events. The Wi-Fi task, the event
 *     loop and the ping tasks only put small items in two queues, and drop them (counted) when
 *     a queue is full, so none of them ever waits on the link. The control queue carries state,
 *     scan, FTM and ping events, which are few and must not be lost behind a burst of frames;
 *     the data queue carries bridged frames and CSI records, which may be dropped.
 *   - Commands that change the connection (CONNECT, DISCONNECT) and the "scan finished" signal
 *     are never queued behind frames: they wait in a mailbox the mode task looks at every turn.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_private/wifi.h"
#include "esp_rrm.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "esp_wnm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ping/ping_sock.h"
#include "modes.h"
#include "srp_wifi.h"

static const char *TAG = "c5r_wifi";

#define TASK_STACK       5120
#define TASK_PRIO        6
#define TURN_MS          20         /* how long the mode task waits for a frame before looking around */
#define CTL_DEPTH        16
#define LOW_HEAP_BYTES   (24 * 1024)
#define RECONNECT_MS     1000u
#define CSI_MAX_BYTES    600
#define PING_STACK       3072
#define FTM_MIN_WAIT_MS  10000u
#define DOWN_WAIT_MS     500

enum { PATH_NONE, PATH_LOCAL, PATH_BRIDGE };
enum { CMD_NONE, CMD_CONNECT, CMD_DISCONNECT };
enum { PING_USER, PING_CSI, PING_SLOTS };

/* A frame or CSI record waiting for the link: the payload is already in its wire form. */
typedef struct {
    uint8_t type;
    uint16_t len;
    uint8_t *buf;               /* malloc'd; whoever takes the item frees it */
} ditem_t;

/* A small event, copied in whole. */
typedef struct {
    uint8_t type;
    uint8_t len;
    uint8_t data[SRP_WIFI_STATUS_LEN];
} citem_t;

typedef struct {
    esp_ping_handle_t h;
    uint32_t gen;               /* a callback with another generation belongs to a session that ended */
    uint32_t tx_seen;           /* requests sent so far, to tell a send failure from a timeout */
} ping_slot_t;

static svc_t *s_svc;
static SemaphoreHandle_t s_mx;          /* guards the state, the queue handles, the mailbox, the scan list */
static SemaphoreHandle_t s_done;        /* the mode task gives it when it has finished */
static QueueHandle_t s_dq, s_cq;
static TaskHandle_t s_task;
static volatile bool s_quit;
static bool s_once;                     /* what cannot be undone is set up */
static bool s_wifi_inited, s_wifi_started;
static esp_event_handler_instance_t s_h_wifi, s_h_ip;
static esp_netif_t *s_netif;
static uint8_t s_path;
static uint32_t s_dropped;

static srp_wifi_status_t s_st;          /* under s_mx */
static uint8_t s_conn_flags;            /* SRP_WIFI_CONN_* of the request now in force */
static volatile bool s_want;            /* the Tab5 wants to be connected: reconnect after a loss */
static volatile bool s_busy;            /* a join is under way or done */
static volatile bool s_retry_on;
static uint32_t s_retry_at;
static uint8_t s_bssid[6];              /* the joined AP, for the CSI filter */
static volatile bool s_bssid_ok;

static struct {                         /* under s_mx */
    uint8_t kind;
    srp_wifi_connect_t conn;
} s_cmd;

static srp_wifi_ap_t *s_scan;           /* under s_mx */
static uint16_t s_scan_n;
static volatile bool s_scanning;
static volatile bool s_scan_pend;
static volatile uint8_t s_scan_status;

static volatile bool s_ftm_busy;
static uint32_t s_ftm_deadline;
static uint8_t s_ftm_bssid[6];

static volatile bool s_csi_on;
static ping_slot_t s_ping[PING_SLOTS];

static int8_t s_tx_req;                 /* what the Tab5 asked for; 0: the cap */
static bool s_ps;
static uint8_t s_region_seen;

/* The Wi-Fi driver knows this; its public headers do not say it. */
extern uint16_t esp_wifi_sta_pmf_enabled(void);

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void take(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
}

static void give(void)
{
    xSemaphoreGive(s_mx);
}

static int bad(svc_t *s, const char *text)
{
    svc_err_text(s, text);
    return SRP_ERR_BAD_PAYLOAD;
}

static int fail(svc_t *s, const char *text)
{
    svc_err_text(s, text);
    return SRP_ERR_INTERNAL;
}

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) {
        *v++ = 0;
    }
}

static bool low_heap(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < LOW_HEAP_BYTES;
}

static void count_drop(void)
{
    __atomic_add_fetch(&s_dropped, 1, __ATOMIC_RELAXED);
}

/* --- queues: any task may post, nobody waits --- */

/* Takes the buffer: it is freed here when the item cannot be queued. */
static void post_data(uint8_t type, uint8_t *buf, uint16_t len)
{
    ditem_t it = {.type = type, .len = len, .buf = buf};
    bool ok = false;
    take();
    if (s_dq) {
        ok = xQueueSend(s_dq, &it, 0) == pdTRUE;
    }
    give();
    if (!ok) {
        free(buf);
        count_drop();
    }
}

static void post_ctl(uint8_t type, const void *payload, size_t len)
{
    citem_t it = {.type = type, .len = (uint8_t)len};
    memcpy(it.data, payload, len);
    bool ok = false;
    take();
    if (s_cq) {
        ok = xQueueSend(s_cq, &it, 0) == pdTRUE;
    }
    give();
    if (!ok) {
        count_drop();
    }
}

static void drain(QueueHandle_t q, bool data)
{
    if (!q) {
        return;
    }
    if (data) {
        ditem_t it;
        while (xQueueReceive(q, &it, 0) == pdTRUE) {
            free(it.buf);
        }
    } else {
        citem_t it;
        while (xQueueReceive(q, &it, 0) == pdTRUE) {
        }
    }
}

/* --- the state the Tab5 sees (call with s_mx held unless said) --- */

static const char *const state_names[] = {"idle", "connecting", "connected", "got IP", "disconnected"};

static void st_clear_link(void)
{
    s_st.reason = 0;
    s_st.channel = 0;
    s_st.second = 0;
    s_st.rssi = 0;
    s_st.phy = 0;
    s_st.bandwidth = 0;
    s_st.authmode = 0;
    s_st.ssid_len = 0;
    memset(s_st.bssid, 0, sizeof(s_st.bssid));
    memset(s_st.ssid, 0, sizeof(s_st.ssid));
}

static void st_clear_ip(void)
{
    memset(s_st.ip, 0, sizeof(s_st.ip));
    memset(s_st.netmask, 0, sizeof(s_st.netmask));
    memset(s_st.gateway, 0, sizeof(s_st.gateway));
    memset(s_st.dns, 0, sizeof(s_st.dns));
}

/* Sends the state as an event. Call without the lock. */
static void st_publish(void)
{
    uint8_t b[SRP_WIFI_STATUS_LEN];
    take();
    size_t n = srp_wifi_status_put(b, sizeof(b), &s_st);
    uint8_t st = s_st.state, ch = s_st.channel, why = s_st.reason;
    give();
    ESP_LOGI(TAG, "state: %s, channel %u, reason %u", st < 5 ? state_names[st] : "?", ch, why);
    post_ctl(SRP_T_WIFI_STATE, b, n);
}

/* Back to idle (nothing joined, nothing wanted). Quiet when it already is. */
static void st_idle(uint8_t reason)
{
    take();
    bool same = s_st.state == SRP_WIFI_ST_IDLE && s_st.reason == reason;
    if (!same) {
        s_st.state = SRP_WIFI_ST_IDLE;
        st_clear_link();
        st_clear_ip();
        s_st.reason = reason;
        s_st.since_ms = now_ms();
    }
    give();
    s_bssid_ok = false;
    if (!same) {
        st_publish();
    }
}

static uint8_t phy_bits(const wifi_ap_record_t *r)
{
    return (uint8_t)((r->phy_11b ? SRP_WIFI_PHY_11B : 0) | (r->phy_11g ? SRP_WIFI_PHY_11G : 0) |
                     (r->phy_11n ? SRP_WIFI_PHY_11N : 0) | (r->phy_11a ? SRP_WIFI_PHY_11A : 0) |
                     (r->phy_11ac ? SRP_WIFI_PHY_11AC : 0) | (r->phy_11ax ? SRP_WIFI_PHY_11AX : 0) |
                     (r->phy_lr ? SRP_WIFI_PHY_LR : 0));
}

/* The PHY the association settled on, as one SRP_WIFI_PHY_* bit. 0 when the driver does not say. */
static uint8_t negotiated_phy(void)
{
    wifi_phy_mode_t m;
    if (esp_wifi_sta_get_negotiated_phymode(&m) != ESP_OK) {
        return 0;
    }
    switch (m) {
    case WIFI_PHY_MODE_LR:    return SRP_WIFI_PHY_LR;
    case WIFI_PHY_MODE_11B:   return SRP_WIFI_PHY_11B;
    case WIFI_PHY_MODE_11G:   return SRP_WIFI_PHY_11G;
    case WIFI_PHY_MODE_11A:   return SRP_WIFI_PHY_11A;
    case WIFI_PHY_MODE_HT20:
    case WIFI_PHY_MODE_HT40:  return SRP_WIFI_PHY_11N;
    case WIFI_PHY_MODE_VHT20: return SRP_WIFI_PHY_11AC;
    case WIFI_PHY_MODE_HE20:  return SRP_WIFI_PHY_11AX;
    default:                  return 0;
    }
}

/* --- Wi-Fi and IP events: they run on the event loop task, so they only record and post --- */

/* The bridge's receive path: the driver hands over each frame for the station. We copy it, give
 * the driver's buffer (eb, not buffer) back at once, and let the mode task send it. */
static esp_err_t bridge_rx(void *buffer, uint16_t len, void *eb)
{
    if (len >= SRP_WIFI_ETH_MIN && len <= SRP_WIFI_ETH_MAX && s_path == PATH_BRIDGE && !low_heap()) {
        uint8_t *b = malloc(len);
        if (b) {
            memcpy(b, buffer, len);
            post_data(SRP_T_WIFI_DATA, b, len);
        } else {
            count_drop();
        }
    } else {
        count_drop();
    }
    esp_wifi_internal_free_rx_buffer(eb);
    return ESP_OK;
}

static void on_connected(const wifi_event_sta_connected_t *e)
{
    static wifi_ap_record_t ap;         /* this handler is the only user, and runs on one task */
    bool have = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    uint8_t flags = 0;
    if (s_path == PATH_BRIDGE) {
        flags |= SRP_WIFI_STF_BRIDGE;
        esp_wifi_internal_reg_rxcb(WIFI_IF_STA, bridge_rx);
    }
    if (esp_rrm_is_rrm_supported_connection()) {
        flags |= SRP_WIFI_STF_RRM;
    }
    if (esp_wnm_is_btm_supported_connection()) {
        flags |= SRP_WIFI_STF_BTM;
    }
    if (s_conn_flags & SRP_WIFI_CONN_FT) {
        flags |= SRP_WIFI_STF_FT;
    }
    if (esp_wifi_sta_pmf_enabled() || (s_conn_flags & SRP_WIFI_CONN_PMF_REQ)) {
        flags |= SRP_WIFI_STF_PMF;
    }
    uint8_t phy = negotiated_phy();
    if (have && !phy) {
        phy = phy_bits(&ap);
    }

    memcpy(s_bssid, e->bssid, 6);
    s_bssid_ok = true;
    s_busy = true;
    take();
    /* a new BSSID while joined is a roam; the local IP lease usually survives it */
    bool joined = s_st.state == SRP_WIFI_ST_CONNECTED || s_st.state == SRP_WIFI_ST_GOT_IP;
    bool roam = joined && memcmp(s_st.bssid, e->bssid, 6) != 0;
    bool keep_ip = roam && s_st.state == SRP_WIFI_ST_GOT_IP;
    s_st.state = keep_ip ? SRP_WIFI_ST_GOT_IP : SRP_WIFI_ST_CONNECTED;
    s_st.reason = 0;
    s_st.flags = flags;
    s_st.channel = e->channel;
    s_st.second = have ? (uint8_t)ap.second : 0;
    s_st.rssi = have ? ap.rssi : 0;
    s_st.phy = phy;
    s_st.bandwidth = have ? (uint8_t)ap.bandwidth : 0;     /* the AP's operating width */
    s_st.authmode = (uint8_t)e->authmode;
    memcpy(s_st.bssid, e->bssid, 6);
    s_st.ssid_len = e->ssid_len > SRP_WIFI_SSID_MAX ? (uint8_t)SRP_WIFI_SSID_MAX : e->ssid_len;
    memset(s_st.ssid, 0, sizeof(s_st.ssid));
    memcpy(s_st.ssid, e->ssid, s_st.ssid_len);
    if (!keep_ip) {
        st_clear_ip();
    }
    s_st.since_ms = now_ms();
    give();
    if (roam) {
        ESP_LOGI(TAG, "roamed to channel %u", e->channel);
    }
    st_publish();
}

static void on_disconnected(const wifi_event_sta_disconnected_t *e)
{
    s_busy = false;
    s_bssid_ok = false;
    if (!s_want) {
        st_idle(0);
        return;
    }
    /* lost or refused: say why once, and try again in a second */
    take();
    bool same = s_st.state == SRP_WIFI_ST_DISCONNECTED && s_st.reason == e->reason;
    if (!same) {
        s_st.state = SRP_WIFI_ST_DISCONNECTED;
        s_st.reason = e->reason;
        s_st.since_ms = now_ms();
        st_clear_ip();
    }
    give();
    s_retry_at = now_ms() + RECONNECT_MS;
    s_retry_on = true;
    if (!same) {
        st_publish();
    }
}

static void on_ftm_report(const wifi_event_ftm_report_t *e)
{
    uint8_t entries = e->ftm_report_num_entries;
    esp_wifi_ftm_get_report(NULL, 0);   /* frees the driver's copy of the per-frame report; we send the summary */
    if (!s_ftm_busy) {
        return;                         /* the end of a session we already gave up on */
    }
    s_ftm_busy = false;
    srp_wifi_ftm_t f = {.entries = entries, .rtt_raw_ns = e->rtt_raw, .rtt_est_ns = e->rtt_est,
                        .dist_cm = e->dist_est};
    memcpy(f.bssid, e->peer_mac, 6);
    switch (e->status) {
    case FTM_STATUS_SUCCESS:       f.status = SRP_WIFI_FTM_OK; break;
    case FTM_STATUS_UNSUPPORTED:   f.status = SRP_WIFI_FTM_UNSUPPORTED; break;
    case FTM_STATUS_CONF_REJECTED: f.status = SRP_WIFI_FTM_REJECTED; break;
    case FTM_STATUS_NO_RESPONSE:   f.status = SRP_WIFI_FTM_NO_RESPONSE; break;
    default:                       f.status = SRP_WIFI_FTM_FAILED; break;
    }
    uint8_t b[SRP_WIFI_FTM_LEN];
    post_ctl(SRP_T_WIFI_FTM, b, srp_wifi_ftm_put(b, sizeof(b), &f));
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    switch (id) {
    case WIFI_EVENT_SCAN_DONE:
        if (s_scanning) {               /* the join's own scan also ends here; that one is not ours */
            s_scan_status = (uint8_t)((const wifi_event_sta_scan_done_t *)data)->status;
            s_scan_pend = true;
        }
        break;
    case WIFI_EVENT_STA_CONNECTED:
        on_connected(data);
        break;
    case WIFI_EVENT_STA_DISCONNECTED:
        on_disconnected(data);
        break;
    case WIFI_EVENT_FTM_REPORT:
        on_ftm_report(data);
        break;
    default:
        break;
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (s_path != PATH_LOCAL) {
        return;
    }
    if (id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        esp_netif_dns_info_t dns;
        memset(&dns, 0, sizeof(dns));
        esp_netif_get_dns_info(e->esp_netif, ESP_NETIF_DNS_MAIN, &dns);
        take();
        s_st.state = SRP_WIFI_ST_GOT_IP;
        s_st.since_ms = now_ms();
        memcpy(s_st.ip, &e->ip_info.ip.addr, 4);
        memcpy(s_st.netmask, &e->ip_info.netmask.addr, 4);
        memcpy(s_st.gateway, &e->ip_info.gw.addr, 4);
        memcpy(s_st.dns, &dns.ip.u_addr.ip4.addr, 4);
        give();
        st_publish();
    } else if (id == IP_EVENT_STA_LOST_IP) {
        take();
        bool was = s_st.state == SRP_WIFI_ST_GOT_IP;
        if (was) {
            s_st.state = SRP_WIFI_ST_CONNECTED;
            s_st.since_ms = now_ms();
            st_clear_ip();
        }
        give();
        if (was) {
            st_publish();
        }
    }
}

/* --- the radio's settings --- */

static int tx_cap(const svc_t *s)
{
    return s->region == SRP_REGION_LAB ? 20 : CONFIG_C5R_WIFI_MAX_TX_DBM;
}

static int tx_applied(const svc_t *s)
{
    int cap = tx_cap(s);
    return (s_tx_req <= 0 || s_tx_req > cap) ? cap : s_tx_req;
}

static esp_err_t radio_apply(void)
{
    s_region_seen = s_svc->region;
    esp_err_t e = esp_wifi_set_max_tx_power((int8_t)(tx_applied(s_svc) * 4));   /* the driver counts quarter dB */
    esp_wifi_set_ps(s_ps ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
    return e;
}

/* --- ping --- */

static void ping_stop(int slot)
{
    take();
    s_ping[slot].gen++;                 /* from now on this session's callbacks are ignored */
    esp_ping_handle_t h = s_ping[slot].h;
    s_ping[slot].h = NULL;
    give();
    if (h) {
        esp_ping_stop(h);
        esp_ping_delete_session(h);     /* its task ends by itself within a second or so */
    }
}

static void ping_event(esp_ping_handle_t h, void *args, bool reply)
{
    uintptr_t a = (uintptr_t)args;
    int slot = (int)(a & 1);
    if (s_ping[slot].gen != (uint32_t)(a >> 1) || slot != PING_USER) {
        return;
    }
    uint16_t seq = 0;
    uint8_t ttl = 0;
    uint32_t gap = 0, sent = 0;
    esp_ping_get_profile(h, ESP_PING_PROF_SEQNO, &seq, sizeof(seq));
    esp_ping_get_profile(h, ESP_PING_PROF_REQUEST, &sent, sizeof(sent));
    srp_wifi_ping_t p = {.seq = seq, .channel = s_st.channel};
    if (reply) {
        esp_ping_get_profile(h, ESP_PING_PROF_TTL, &ttl, sizeof(ttl));
        esp_ping_get_profile(h, ESP_PING_PROF_TIMEGAP, &gap, sizeof(gap));
        p.status = 0;
        p.ttl = ttl;
        p.rtt_us = gap * 1000u;         /* the ping library counts whole milliseconds */
    } else {
        /* the library counts a request only when it was sent: no new one means it could not be */
        p.status = sent == s_ping[slot].tx_seen ? 2 : 1;
    }
    s_ping[slot].tx_seen = sent;
    int rssi = 0;
    if (esp_wifi_sta_get_rssi(&rssi) == ESP_OK) {
        p.rssi = (int8_t)rssi;
    }
    uint8_t b[SRP_WIFI_PING_LEN];
    post_ctl(SRP_T_WIFI_PING, b, srp_wifi_ping_put(b, sizeof(b), &p));
}

static void ping_on_success(esp_ping_handle_t h, void *args)
{
    ping_event(h, args, true);
}

static void ping_on_timeout(esp_ping_handle_t h, void *args)
{
    ping_event(h, args, false);
}

/* A session that ran its count ends here; one we stopped has another generation and is left. */
static void ping_on_end(esp_ping_handle_t h, void *args)
{
    uintptr_t a = (uintptr_t)args;
    int slot = (int)(a & 1);
    take();
    if (s_ping[slot].gen == (uint32_t)(a >> 1) && s_ping[slot].h == h) {
        s_ping[slot].h = NULL;
        esp_ping_delete_session(h);
    }
    give();
}

/* Replaces whatever the slot ran. target is 4 bytes in network order. */
static esp_err_t ping_start(int slot, const uint8_t *target, uint32_t interval_ms, uint32_t size, uint32_t count,
                            uint32_t timeout_ms)
{
    ping_stop(slot);
    take();
    uint32_t gen = ++s_ping[slot].gen;
    s_ping[slot].tx_seen = 0;
    give();
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    cfg.count = count;
    cfg.interval_ms = interval_ms;
    cfg.timeout_ms = timeout_ms;
    cfg.data_size = size;
    cfg.task_stack_size = PING_STACK;
    IP_ADDR4(&cfg.target_addr, target[0], target[1], target[2], target[3]);
    esp_ping_callbacks_t cbs = {
        .cb_args = (void *)(uintptr_t)((gen << 1) | (uint32_t)slot),
        .on_ping_success = ping_on_success,
        .on_ping_timeout = ping_on_timeout,
        .on_ping_end = ping_on_end,
    };
    esp_ping_handle_t h = NULL;
    esp_err_t e = esp_ping_new_session(&cfg, &cbs, &h);
    if (e != ESP_OK) {
        return e;
    }
    take();
    bool mine = s_ping[slot].gen == gen;
    if (mine) {
        s_ping[slot].h = h;
    }
    give();
    if (!mine) {                        /* stopped while it was being made */
        esp_ping_delete_session(h);
        return ESP_OK;
    }
    return esp_ping_start(h);
}

/* --- CSI --- */

static void csi_cb(void *ctx, wifi_csi_info_t *d)
{
    (void)ctx;
    if (!s_csi_on || !s_bssid_ok || !d || !d->buf || d->len == 0 || memcmp(d->mac, s_bssid, 6) != 0) {
        return;
    }
    if (low_heap()) {
        count_drop();
        return;
    }
    uint16_t n = d->len > CSI_MAX_BYTES ? CSI_MAX_BYTES : d->len;
    n &= (uint16_t)~1u;                 /* whole imaginary/real pairs */
    uint8_t *b = malloc(SRP_WIFI_CSI_HDR_LEN + n);
    if (!b) {
        count_drop();
        return;
    }
    srp_wifi_csi_t c = {
        .timestamp_us = d->rx_ctrl.timestamp,
        .rssi = (int8_t)d->rx_ctrl.rssi,
        .noise_floor = (int8_t)d->rx_ctrl.noise_floor,
        .channel = (uint8_t)d->rx_ctrl.channel,
        .second = (uint8_t)d->rx_ctrl.second,
        .rate = (uint8_t)d->rx_ctrl.rate,
        .flags = d->first_word_invalid ? 1 : 0,
        .len = n,
        .data = d->buf,
    };
    size_t len = srp_wifi_csi_put(b, SRP_WIFI_CSI_HDR_LEN + n, &c);
    post_data(SRP_T_WIFI_CSI, b, (uint16_t)len);
}

static void csi_off(void)
{
    if (!s_csi_on) {
        return;
    }
    s_csi_on = false;
    ping_stop(PING_CSI);
    esp_wifi_set_csi(false);
    esp_wifi_set_csi_rx_cb(NULL, NULL);
}

/* --- the connection, on the mode task --- */

static void st_idle_fail(const char *why)
{
    ESP_LOGW(TAG, "connect: %s", why);
    s_want = false;
    st_idle(WIFI_REASON_CONNECTION_FAIL);
}

/* Drop the link and stop trying again. Waits (briefly) for the driver to say it is down. */
static void link_down(void)
{
    s_want = false;
    s_retry_on = false;
    if (s_busy) {
        esp_wifi_disconnect();
        for (int i = 0; i < DOWN_WAIT_MS / 10 && s_busy; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        s_busy = false;
    }
}

static void path_remove(void)
{
    if (s_path == PATH_BRIDGE) {
        esp_wifi_internal_reg_rxcb(WIFI_IF_STA, NULL);
    }
    if (s_netif) {
        esp_netif_destroy_default_wifi(s_netif);
        s_netif = NULL;
    }
    s_path = PATH_NONE;
}

/* Local mode needs the station netif to exist when the driver starts, because the netif learns
 * of the station from the start event; so making one takes a stop and a start of the driver.
 * Bridge mode has no netif and no restart. */
static bool path_set(uint8_t want)
{
    if (s_path == want) {
        return true;
    }
    bool restart = want == PATH_LOCAL;
    if (restart) {
        esp_wifi_stop();
        vTaskDelay(pdMS_TO_TICKS(50));  /* let the netif's stop handler run before it is destroyed */
    }
    path_remove();
    if (want == PATH_LOCAL) {
        if (low_heap()) {
            esp_wifi_start();
            return false;
        }
        s_netif = esp_netif_create_default_wifi_sta();
    }
    if (restart && esp_wifi_start() != ESP_OK) {
        path_remove();
        return false;
    }
    s_path = want;
    if (restart) {
        radio_apply();
    }
    return true;
}

static void do_connect(const srp_wifi_connect_t *c)
{
    if (s_scanning) {
        esp_wifi_scan_stop();
    }
    link_down();
    if (!path_set((c->flags & SRP_WIFI_CONN_BRIDGE) ? PATH_BRIDGE : PATH_LOCAL)) {
        st_idle_fail("could not set up the network path");
        return;
    }
    wifi_band_mode_t bm = WIFI_BAND_MODE_AUTO;
    if (c->flags & SRP_WIFI_CONN_ONLY_5G) {
        bm = WIFI_BAND_MODE_5G_ONLY;
    } else if (c->flags & SRP_WIFI_CONN_ONLY_2G) {
        bm = WIFI_BAND_MODE_2G_ONLY;
    }
    if (esp_wifi_set_band_mode(bm) != ESP_OK) {
        st_idle_fail("band mode refused");
        return;
    }

    wifi_config_t wc;
    memset(&wc, 0, sizeof(wc));
    memcpy(wc.sta.ssid, c->ssid, c->ssid_len);
    memcpy(wc.sta.password, c->pass, c->pass_len);
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    /* an open network must pass the threshold; otherwise WPA2 or better, which also takes WPA3 */
    wc.sta.threshold.authmode = c->pass_len == 0 ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    wc.sta.bssid_set = (c->flags & SRP_WIFI_CONN_BSSID) != 0;
    memcpy(wc.sta.bssid, c->bssid, 6);
    wc.sta.channel = c->channel;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.pmf_cfg.required = (c->flags & SRP_WIFI_CONN_PMF_REQ) != 0;
    wc.sta.rm_enabled = (c->flags & SRP_WIFI_CONN_ROAM_KV) != 0;
    wc.sta.btm_enabled = (c->flags & SRP_WIFI_CONN_ROAM_KV) != 0;
    wc.sta.ft_enabled = (c->flags & SRP_WIFI_CONN_FT) != 0;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &wc);
    wipe(&wc, sizeof(wc));
    if (e != ESP_OK) {
        st_idle_fail("the driver refused the settings");
        return;
    }
    radio_apply();

    s_conn_flags = c->flags;
    take();
    st_clear_link();
    st_clear_ip();
    s_st.state = SRP_WIFI_ST_CONNECTING;
    s_st.flags = s_path == PATH_BRIDGE ? SRP_WIFI_STF_BRIDGE : 0;
    s_st.ssid_len = c->ssid_len;
    memcpy(s_st.ssid, c->ssid, c->ssid_len);
    if (c->flags & SRP_WIFI_CONN_BSSID) {
        memcpy(s_st.bssid, c->bssid, 6);
    }
    s_st.since_ms = now_ms();
    give();
    st_publish();

    s_want = true;
    if (esp_wifi_connect() == ESP_OK) {
        s_busy = true;
    } else {
        st_idle_fail("the driver would not start the join");
    }
}

static void do_disconnect(void)
{
    link_down();
    if (s_path == PATH_BRIDGE) {
        esp_wifi_internal_reg_rxcb(WIFI_IF_STA, NULL);
    }
    esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    st_idle(0);
}

/* The scan has ended: keep the strongest SCAN_MAX results in our own format, then tell the Tab5. */
static void scan_finish(void)
{
    uint8_t status = s_scan_status ? 1 : 0;
    uint16_t found = 0;
    srp_wifi_ap_t *arr = NULL;
    if (!status) {
        uint16_t n = 0;
        esp_wifi_scan_get_ap_num(&n);
        uint16_t keep = n < CONFIG_C5R_WIFI_SCAN_MAX ? n : CONFIG_C5R_WIFI_SCAN_MAX;
        if (keep && !low_heap()) {
            arr = malloc(keep * sizeof(*arr));
        }
        if (arr) {
            wifi_ap_record_t r;
            for (uint16_t i = 0; i < keep && esp_wifi_scan_get_ap_record(&r) == ESP_OK; i++) {
                srp_wifi_ap_t *o = &arr[found++];
                memset(o, 0, sizeof(*o));
                memcpy(o->bssid, r.bssid, 6);
                o->ssid_len = (uint8_t)strnlen((const char *)r.ssid, SRP_WIFI_SSID_MAX);
                memcpy(o->ssid, r.ssid, o->ssid_len);
                o->channel = r.primary;
                o->second = (uint8_t)r.second;
                o->rssi = r.rssi;
                o->authmode = (uint8_t)r.authmode;
                o->pairwise = (uint8_t)r.pairwise_cipher;
                o->group = (uint8_t)r.group_cipher;
                o->phy = phy_bits(&r);
                o->bandwidth = (uint8_t)r.bandwidth;
                o->caps = (uint8_t)((r.wps ? SRP_WIFI_AP_CAP_WPS : 0) | (r.ftm_responder ? SRP_WIFI_AP_CAP_FTM_RSP : 0) |
                                    (r.ftm_initiator ? SRP_WIFI_AP_CAP_FTM_INI : 0) | (r.akm_dpp ? SRP_WIFI_AP_CAP_DPP : 0));
                if (r.country.cc[0]) {              /* the beacon's country, else two zeros */
                    o->country[0] = r.country.cc[0];
                    o->country[1] = r.country.cc[1];
                }
                o->bss_color = (uint8_t)((r.he_ap.bss_color & 0x3F) | (r.he_ap.bss_color_disabled ? 0x80 : 0));
                o->center1 = r.bandwidth >= WIFI_BW80 ? r.vht_ch_freq1 : 0;
            }
        } else if (keep) {
            status = 1;                 /* no memory for the list */
        }
    }
    esp_wifi_clear_ap_list();           /* frees what we did not take */
    take();
    free(s_scan);
    s_scan = arr;
    s_scan_n = found;
    give();
    s_scanning = false;
    srp_wifi_scan_done_t d = {.count = found, .status = status};
    uint8_t b[SRP_WIFI_SCAN_DONE_LEN];
    svc_event(s_svc, SRP_T_WIFI_SCAN, b, srp_wifi_scan_done_put(b, sizeof(b), &d));
}

static void ftm_timeout(void)
{
    s_ftm_busy = false;
    esp_wifi_ftm_end_session();
    srp_wifi_ftm_t f = {.status = SRP_WIFI_FTM_NO_RESPONSE};
    memcpy(f.bssid, s_ftm_bssid, 6);
    uint8_t b[SRP_WIFI_FTM_LEN];
    svc_event(s_svc, SRP_T_WIFI_FTM, b, srp_wifi_ftm_put(b, sizeof(b), &f));
}

static void mode_task(void *arg)
{
    (void)arg;
    while (!s_quit) {
        /* commands */
        take();
        uint8_t kind = s_cmd.kind;
        srp_wifi_connect_t conn;
        if (kind == CMD_CONNECT) {
            conn = s_cmd.conn;
        }
        s_cmd.kind = CMD_NONE;
        if (kind != CMD_NONE) {
            wipe(&s_cmd.conn, sizeof(s_cmd.conn));      /* the passphrase does not stay here */
        }
        give();
        if (kind == CMD_CONNECT) {
            do_connect(&conn);
            wipe(&conn, sizeof(conn));
        } else if (kind == CMD_DISCONNECT) {
            do_disconnect();
        }

        if (s_scan_pend) {
            s_scan_pend = false;
            scan_finish();
        }

        /* timers */
        uint32_t now = now_ms();
        if (s_retry_on && s_want && (int32_t)(now - s_retry_at) >= 0) {
            s_retry_on = false;
            if (esp_wifi_connect() == ESP_OK) {
                s_busy = true;
            } else {
                s_retry_at = now + RECONNECT_MS;
                s_retry_on = true;
            }
        }
        if (s_ftm_busy && (int32_t)(now - s_ftm_deadline) >= 0) {
            ftm_timeout();
        }
        if (s_svc->region != s_region_seen) {
            radio_apply();              /* the region changed: the power cap may have too */
        }

        /* events: the small ones first, then a few frames */
        citem_t c;
        while (xQueueReceive(s_cq, &c, 0) == pdTRUE) {
            svc_event(s_svc, c.type, c.data, c.len);
        }
        ditem_t d;
        if (xQueueReceive(s_dq, &d, pdMS_TO_TICKS(TURN_MS)) == pdTRUE) {
            int more = 8;
            do {
                svc_event(s_svc, d.type, d.buf, d.len);
                free(d.buf);
            } while (--more > 0 && xQueueReceive(s_dq, &d, 0) == pdTRUE);
        }
    }
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);
}

/* --- handlers, on the link task --- */

#define NEED_MODE()                                 \
    do {                                            \
        if (!c5r_mode_running(SRP_MODE_WIFI)) {     \
            return SRP_ERR_MODE;                    \
        }                                           \
    } while (0)

static bool channel_ok(uint8_t ch)
{
    return (ch >= 1 && ch <= 14) || (ch >= 36 && ch <= 177);
}

static int h_scan(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    NEED_MODE();
    srp_wifi_scan_req_t r;
    if (!srp_wifi_scan_req_get(req->payload, req->len, &r)) {
        return bad(s, "scan request too short");
    }
    uint8_t bands = r.bands ? r.bands : (SRP_WIFI_BAND_2G | SRP_WIFI_BAND_5G);
    if (bands & ~(SRP_WIFI_BAND_2G | SRP_WIFI_BAND_5G)) {
        return bad(s, "bands: 1, 2 or 0 for both");
    }
    if (r.dwell_ms > 1500) {
        return bad(s, "dwell: 1500 ms at most");
    }
    if (r.channel) {
        uint8_t need = r.channel > 14 ? SRP_WIFI_BAND_5G : SRP_WIFI_BAND_2G;
        if (!channel_ok(r.channel) || !(bands & need)) {
            return bad(s, "channel not in the chosen bands");
        }
    }
    if (s_scanning) {
        svc_err_text(s, "a scan is running");
        return SRP_ERR_BUSY;
    }

    wifi_scan_config_t sc;
    memset(&sc, 0, sizeof(sc));
    sc.show_hidden = (r.flags & SRP_WIFI_SCAN_HIDDEN) != 0;
    sc.scan_type = (r.flags & SRP_WIFI_SCAN_PASSIVE) ? WIFI_SCAN_TYPE_PASSIVE : WIFI_SCAN_TYPE_ACTIVE;
    sc.scan_time.active.min = WIFI_ACTIVE_SCAN_MIN_DEFAULT_TIME;
    sc.scan_time.active.max = r.dwell_ms ? r.dwell_ms : WIFI_ACTIVE_SCAN_MAX_DEFAULT_TIME;
    sc.scan_time.passive = r.dwell_ms ? r.dwell_ms : WIFI_PASSIVE_SCAN_DEFAULT_TIME;
    sc.home_chan_dwell_time = WIFI_SCAN_HOME_CHANNEL_DWELL_DEFAULT_TIME;
    if (r.channel) {
        sc.channel = r.channel;
    } else if (bands == SRP_WIFI_BAND_2G) {
        sc.channel_bitmap.ghz_2_channels = 0x7FFE;      /* channels 1-14 */
        sc.channel_bitmap.ghz_5_channels = 0x1u;        /* bit 0: skip all of 5 GHz */
    } else if (bands == SRP_WIFI_BAND_5G) {
        sc.channel_bitmap.ghz_2_channels = 0x1u;
        sc.channel_bitmap.ghz_5_channels = 0x1FFFFFFEu; /* channels 36-177 */
    }
    if (!s_busy) {
        esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);    /* an earlier join may have limited the band */
    }
    s_scanning = true;
    esp_err_t e = esp_wifi_scan_start(&sc, false);
    if (e != ESP_OK) {
        s_scanning = false;
        if (e == ESP_ERR_WIFI_STATE) {
            svc_err_text(s, "busy joining");
            return SRP_ERR_BUSY;
        }
        return fail(s, "the driver would not scan");
    }
    return SRP_OK;
}

static int h_scan_get(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    NEED_MODE();
    srp_wifi_scan_get_req_t r;
    if (!srp_wifi_scan_get_req_get(req->payload, req->len, &r)) {
        return bad(s, "scan_get request too short");
    }
    size_t room = cap > SRP_WIFI_SCAN_GET_HDR_LEN ? (cap - SRP_WIFI_SCAN_GET_HDR_LEN) / SRP_WIFI_AP_LEN : 0;
    size_t most = room < SRP_WIFI_SCAN_GET_MAX ? room : SRP_WIFI_SCAN_GET_MAX;
    if (r.max && r.max < most) {
        most = r.max;
    }
    size_t n = 0;
    take();
    uint16_t total = s_scan_n;
    for (size_t i = r.offset; i < total && n < most; i++, n++) {
        srp_wifi_ap_put(rsp + SRP_WIFI_SCAN_GET_HDR_LEN + n * SRP_WIFI_AP_LEN, SRP_WIFI_AP_LEN, &s_scan[i]);
    }
    give();
    srp_put16(rsp, total);
    rsp[2] = (uint8_t)n;
    *rsp_len = SRP_WIFI_SCAN_GET_HDR_LEN + n * SRP_WIFI_AP_LEN;
    return SRP_OK;
}

static int h_connect(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    NEED_MODE();
    srp_wifi_connect_t c;
    if (!srp_wifi_connect_get(req->payload, req->len, &c)) {
        return bad(s, "SSID 1-32 bytes; passphrase none or 8-64");
    }
    if ((c.flags & SRP_WIFI_CONN_ONLY_5G) && (c.flags & SRP_WIFI_CONN_ONLY_2G)) {
        wipe(&c, sizeof(c));
        return bad(s, "5 GHz only and 2.4 GHz only together");
    }
    if (c.channel && !channel_ok(c.channel)) {
        wipe(&c, sizeof(c));
        return bad(s, "channel hint is not a Wi-Fi channel");
    }
    take();
    s_cmd.conn = c;
    s_cmd.kind = CMD_CONNECT;
    give();
    wipe(&c, sizeof(c));
    return SRP_OK;
}

static int h_disconnect(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    (void)req;
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    NEED_MODE();
    take();
    s_cmd.kind = CMD_DISCONNECT;
    wipe(&s_cmd.conn, sizeof(s_cmd.conn));
    give();
    return SRP_OK;
}

static int h_state(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    (void)req;
    NEED_MODE();
    take();
    srp_wifi_status_t st = s_st;
    give();
    int rssi;
    if (st.state >= SRP_WIFI_ST_CONNECTED && st.state != SRP_WIFI_ST_DISCONNECTED &&
        esp_wifi_sta_get_rssi(&rssi) == ESP_OK) {
        st.rssi = (int8_t)rssi;         /* the event carries the RSSI at the join; a request asks for now */
    }
    *rsp_len = srp_wifi_status_put(rsp, cap, &st);
    return SRP_OK;
}

static int h_data(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    NEED_MODE();
    if (s_path != PATH_BRIDGE) {
        return bad(s, "DATA needs a bridge-mode connection");
    }
    if (req->len < SRP_WIFI_ETH_MIN || req->len > SRP_WIFI_ETH_MAX) {
        return bad(s, "frame must be 14-1514 bytes");
    }
    int e = esp_wifi_internal_tx(WIFI_IF_STA, (void *)req->payload, req->len);   /* it copies the frame */
    if (e == ESP_OK) {
        return SRP_OK;
    }
    svc_err_text(s, e == ESP_ERR_NO_MEM ? "send queue full" : "not associated");
    return (e == ESP_ERR_NO_MEM || e == ESP_ERR_WIFI_NOT_ASSOC || e == ESP_ERR_WIFI_TX_DISALLOW ||
            e == ESP_ERR_WIFI_STATE) ? SRP_ERR_BUSY : SRP_ERR_INTERNAL;
}

static int h_ftm(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    NEED_MODE();
    srp_wifi_ftm_req_t r;
    if (!srp_wifi_ftm_req_get(req->payload, req->len, &r)) {
        return bad(s, "ftm request too short");
    }
    if (!channel_ok(r.channel)) {
        return bad(s, "not a Wi-Fi channel");
    }
    if (r.frames != 0 && r.frames != 8 && r.frames != 16 && r.frames != 24 && r.frames != 32 && r.frames != 64) {
        return bad(s, "frames: 0, 8, 16, 24, 32 or 64");
    }
    if (r.burst_period > 100) {
        return bad(s, "burst period: 0-100 (100 ms units)");
    }
    if (s_ftm_busy) {
        svc_err_text(s, "a measurement is running");
        return SRP_ERR_BUSY;
    }
    wifi_ftm_initiator_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    memcpy(cfg.resp_mac, r.bssid, 6);
    cfg.channel = r.channel;
    cfg.frm_count = r.frames ? r.frames : 32;
    cfg.burst_period = r.burst_period ? r.burst_period : 2;
    /* the driver reports on its own; if it never does, give up after the bursts could have ended */
    uint32_t wait = (uint32_t)cfg.burst_period * 100u * 16u;
    memcpy(s_ftm_bssid, r.bssid, 6);
    s_ftm_deadline = now_ms() + (wait > FTM_MIN_WAIT_MS ? wait : FTM_MIN_WAIT_MS);
    s_ftm_busy = true;
    if (esp_wifi_ftm_initiate_session(&cfg) != ESP_OK) {
        s_ftm_busy = false;
        return fail(s, "the driver would not start FTM");
    }
    return SRP_OK;
}

static int h_csi(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    NEED_MODE();
    srp_wifi_csi_req_t r;
    if (!srp_wifi_csi_req_get(req->payload, req->len, &r)) {
        return bad(s, "csi request too short");
    }
    if (!r.on) {
        csi_off();
        return SRP_OK;
    }
    if (r.ltf & ~(SRP_WIFI_CSI_LLTF | SRP_WIFI_CSI_HT | SRP_WIFI_CSI_HE)) {
        return bad(s, "LTFs: 1 legacy, 2 HT, 4 HE");
    }
    if (r.rate_hz > configTICK_RATE_HZ) {
        return bad(s, "rate is limited by the RTOS tick");
    }
    uint8_t gw[4] = {0};
    if (r.rate_hz && s_path == PATH_LOCAL) {
        take();
        bool up = s_st.state == SRP_WIFI_ST_GOT_IP;
        memcpy(gw, s_st.gateway, 4);
        give();
        if (!up) {
            return bad(s, "no IP address yet to ping");
        }
    }
    csi_off();
    uint8_t ltf = r.ltf ? r.ltf : SRP_WIFI_CSI_LLTF;
    wifi_csi_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.enable = 1;
    /* HT, VHT and HE frames carry an L-LTF ahead of their own LTF, and the C5 reports one of the
     * two for each frame: the L-LTF only when acquire_csi_force_lltf is set (ESP-IDF
     * wifi-vendor-features.rst, CSI). acquire_csi_legacy alone covers 11a/g frames only, so an
     * 11n or 11ax access point gave no records at all. A request for the L-LTF alone therefore
     * acquires every frame type and forces the L-LTF, HE frames sent with DCM or beamforming
     * included. The gateway ping replies that make the CSI traffic are unicast frames, which an
     * access point may beamform to the C5: without these two, only the odd frame gave a record,
     * in bursts far below the ping rate. */
    bool lltf_only = ltf == SRP_WIFI_CSI_LLTF;
    cfg.acquire_csi_legacy = (ltf & SRP_WIFI_CSI_LLTF) != 0;
    cfg.acquire_csi_force_lltf = lltf_only;
    cfg.acquire_csi_ht20 = lltf_only || (ltf & SRP_WIFI_CSI_HT) != 0;
    cfg.acquire_csi_ht40 = lltf_only || (ltf & SRP_WIFI_CSI_HT) != 0;
    cfg.acquire_csi_vht = lltf_only;
    cfg.acquire_csi_su = lltf_only || (ltf & SRP_WIFI_CSI_HE) != 0;
    cfg.acquire_csi_mu = lltf_only;
    cfg.acquire_csi_dcm = lltf_only;
    cfg.acquire_csi_beamformed = lltf_only;
    cfg.acquire_csi_he_stbc_mode = 2;
    s_csi_on = true;
    if (esp_wifi_set_csi_rx_cb(csi_cb, NULL) != ESP_OK || esp_wifi_set_csi_config(&cfg) != ESP_OK ||
        esp_wifi_set_csi(true) != ESP_OK) {
        csi_off();
        return fail(s, "the driver would not start CSI");
    }
    /* In bridge mode the Tab5 makes its own traffic; the rate only means something in local mode. */
    if (r.rate_hz && s_path == PATH_LOCAL) {
        if (ping_start(PING_CSI, gw, 1000u / r.rate_hz, 8, 0, 200) != ESP_OK) {
            csi_off();
            return fail(s, "could not start the gateway ping");
        }
    }
    return SRP_OK;
}

static int h_ping(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    (void)rsp_len;
    NEED_MODE();
    srp_wifi_ping_req_t r;
    if (!srp_wifi_ping_req_get(req->payload, req->len, &r)) {
        return bad(s, "ping request too short");
    }
    if (r.interval_ms == 0) {
        ping_stop(PING_USER);
        return SRP_OK;
    }
    take();
    bool up = s_path == PATH_LOCAL && s_st.state == SRP_WIFI_ST_GOT_IP;
    uint8_t gw[4];
    memcpy(gw, s_st.gateway, 4);
    give();
    if (!up) {
        return bad(s, "ping needs a local-mode IP address");
    }
    if (r.size > 1400) {
        return bad(s, "payload: 1400 bytes at most");
    }
    if (r.interval_ms < portTICK_PERIOD_MS) {
        return bad(s, "interval is below one RTOS tick");
    }
    static const uint8_t any[4] = {0, 0, 0, 0};
    const uint8_t *target = memcmp(r.target, any, 4) == 0 ? gw : r.target;
    if (ping_start(PING_USER, target, r.interval_ms, r.size, r.count, r.timeout_ms ? r.timeout_ms : 1000) != ESP_OK) {
        return fail(s, "could not start the ping");
    }
    return SRP_OK;
}

static int h_config(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    NEED_MODE();
    srp_wifi_config_t c;
    if (!srp_wifi_config_get(req->payload, req->len, &c)) {
        return bad(s, "config request too short");
    }
    if (c.max_tx_dbm != 0 && (c.max_tx_dbm < 2 || c.max_tx_dbm > 20)) {
        return bad(s, "tx power: 2-20 dBm, or 0 for the cap");
    }
    s_tx_req = c.max_tx_dbm;
    s_ps = (c.flags & SRP_WIFI_CFG_PS) != 0;
    if (radio_apply() != ESP_OK) {
        return fail(s, "the driver would not take the power");
    }
    srp_wifi_config_t out = {.max_tx_dbm = (int8_t)tx_applied(s), .flags = s_ps ? SRP_WIFI_CFG_PS : 0};
    char cc[3] = {0};
    esp_wifi_get_country_code(cc);
    out.country[0] = cc[0];
    out.country[1] = cc[1];
    *rsp_len = srp_wifi_config_put(rsp, cap, &out);
    return SRP_OK;
}

/* --- the mode --- */

/* Undo whatever start() got as far as; also what stop() does. Safe to call at any stage. */
static void teardown(void)
{
    if (s_wifi_started) {
        csi_off();
        if (s_ftm_busy) {
            s_ftm_busy = false;
            esp_wifi_ftm_end_session();
        }
    }
    for (int i = 0; i < PING_SLOTS; i++) {
        ping_stop(i);
    }
    s_want = false;
    s_retry_on = false;
    if (s_wifi_started) {
        esp_wifi_disconnect();
        esp_wifi_stop();
        s_wifi_started = false;
        vTaskDelay(pdMS_TO_TICKS(50));  /* let the netif's stop handler run */
    }
    path_remove();
    if (s_wifi_inited) {
        esp_wifi_deinit();
        s_wifi_inited = false;
    }
    if (s_h_wifi) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, s_h_wifi);
        s_h_wifi = NULL;
    }
    if (s_h_ip) {
        esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, s_h_ip);
        s_h_ip = NULL;
    }
    if (s_task) {
        s_quit = true;
        if (xSemaphoreTake(s_done, pdMS_TO_TICKS(5000)) == pdTRUE) {
            ESP_LOGI(TAG, "stopped: %u events dropped, mode task stack low mark %u bytes free",
                     (unsigned)s_dropped, (unsigned)uxTaskGetStackHighWaterMark(s_task));
        } else {
            ESP_LOGE(TAG, "the mode task did not stop");
        }
        s_task = NULL;
    }
    take();
    QueueHandle_t dq = s_dq, cq = s_cq;
    s_dq = NULL;
    s_cq = NULL;
    free(s_scan);
    s_scan = NULL;
    s_scan_n = 0;
    s_cmd.kind = CMD_NONE;
    wipe(&s_cmd.conn, sizeof(s_cmd.conn));
    give();
    drain(dq, true);
    drain(cq, false);
    if (dq) {
        vQueueDelete(dq);
    }
    if (cq) {
        vQueueDelete(cq);
    }
    s_scanning = false;
    s_scan_pend = false;
    s_bssid_ok = false;
}

static int start(svc_t *s)
{
    s_svc = s;
    if (low_heap()) {
        return fail(s, "not enough memory for Wi-Fi");
    }
    if (!s_once) {
        /* The netif layer and the default event loop cannot be undone. NVS, which the PHY keeps its
         * calibration in, is main.c's to start. */
        if (esp_netif_init() != ESP_OK) {
            return fail(s, "the network stack would not start");
        }
        esp_err_t e = esp_event_loop_create_default();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {      /* INVALID_STATE: someone made it already */
            return fail(s, "the event loop would not start");
        }
        s_mx = xSemaphoreCreateMutex();
        s_done = xSemaphoreCreateBinary();
        if (!s_mx || !s_done) {
            return fail(s, "no memory");
        }
        s_once = true;
    }

    memset(&s_st, 0, sizeof(s_st));
    s_st.state = SRP_WIFI_ST_IDLE;
    s_path = PATH_NONE;
    s_dropped = 0;
    s_tx_req = 0;
    s_ps = false;
    s_conn_flags = 0;
    s_cmd.kind = CMD_NONE;
    s_quit = false;
    xSemaphoreTake(s_done, 0);

    s_dq = xQueueCreate(CONFIG_C5R_WIFI_QUEUE, sizeof(ditem_t));
    s_cq = xQueueCreate(CTL_DEPTH, sizeof(citem_t));
    if (!s_dq || !s_cq || xTaskCreate(mode_task, "c5r_wifi", TASK_STACK, NULL, TASK_PRIO, &s_task) != pdPASS) {
        s_task = NULL;
        teardown();
        return fail(s, "no memory for the Wi-Fi tasks");
    }

    /* The error name goes into the reply: the log is on UART0, which the bench build leaves unwired. */
    static char why_buf[64];
    const char *why = NULL;
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ic.nvs_enable = 0;      /* settings stay in RAM (WIFI_STORAGE_RAM below): the driver needs no NVS */
    esp_err_t err = esp_wifi_init(&ic);
    if (err != ESP_OK) {
        snprintf(why_buf, sizeof(why_buf), "Wi-Fi driver init failed: %s", esp_err_to_name(err));
        why = why_buf;
    } else {
        s_wifi_inited = true;
    }
    if (!why && (esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, &s_h_wifi) != ESP_OK ||
                 esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, on_ip, NULL, &s_h_ip) != ESP_OK)) {
        why = "could not listen for Wi-Fi events";
    }
    /* Region: US for US/Canada and for any other value; Licensed Laboratory is US too, only the
     * power cap differs (tx_cap). 802.11d off, so the AP's country cannot widen what we use. */
    if (!why && (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
                 esp_wifi_set_country_code("US", false) != ESP_OK)) {
        why = "the Wi-Fi driver refused its settings";
    }
    if (!why) {
        err = esp_wifi_start();
        if (err != ESP_OK) {
            snprintf(why_buf, sizeof(why_buf), "Wi-Fi driver start failed: %s", esp_err_to_name(err));
            why = why_buf;
        } else {
            s_wifi_started = true;
        }
    }
    if (!why && radio_apply() != ESP_OK) {
        why = "the driver would not take the power cap";
    }
    if (why) {
        ESP_LOGE(TAG, "start failed: %s", why);
        teardown();
        return fail(s, why);
    }
    esp_wifi_get_mac(WIFI_IF_STA, s_st.mac);
    ESP_LOGI(TAG, "started, region %u, tx power %d dBm", s->region, tx_applied(s));
    return SRP_OK;
}

static void stop(svc_t *s)
{
    (void)s;
    teardown();
}

static void init(svc_t *s)
{
    s_svc = s;
    svc_register(s, SRP_T_WIFI_SCAN, h_scan);
    svc_register(s, SRP_T_WIFI_SCAN_GET, h_scan_get);
    svc_register(s, SRP_T_WIFI_CONNECT, h_connect);
    svc_register(s, SRP_T_WIFI_DISCONNECT, h_disconnect);
    svc_register(s, SRP_T_WIFI_STATE, h_state);
    svc_register(s, SRP_T_WIFI_DATA, h_data);
    svc_register(s, SRP_T_WIFI_FTM, h_ftm);
    svc_register(s, SRP_T_WIFI_CSI, h_csi);
    svc_register(s, SRP_T_WIFI_PING, h_ping);
    svc_register(s, SRP_T_WIFI_CONFIG, h_config);
}

const c5r_mode_t c5r_mode_wifi = {SRP_MODE_WIFI, SRP_CAP_WIFI, init, start, stop};
