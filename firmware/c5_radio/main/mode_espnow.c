/*
 * ESP-NOW radio mode (SRP_MODE_ESPNOW): a plain pipe for raw ESP-NOW frames. Message types
 * 0x40-0x43 and their payloads: srp_msg.h and sapp_radio/shared/srp_espnow.h. The C5 sends the
 * bytes the Tab5 gives it and passes on what it hears. It holds no keys and does no crypto: the
 * peers encrypt their own payloads.
 *
 * Three contexts share the state below:
 *   - handlers, on the link task: one at a time, answer within a few ms (esp_now_send does not
 *     wait for the air);
 *   - the mode task: the only one that sends this mode's events;
 *   - the Wi-Fi task, which runs the ESP-NOW callbacks: they copy into a queue and return, and
 *     drop (counted) when the queue is full, so the Wi-Fi task never waits on the link.
 *
 * Received frames and send results use separate queues, so a burst of frames cannot push a send
 * result out. Send results are matched to send IDs by order: the driver reports frames in the
 * order they were sent, so each callback takes the oldest ID still waiting.
 */
#include "sdkconfig.h"

#if CONFIG_C5R_MODE_ESPNOW

#include <stdio.h>
#include <string.h>
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "modes.h"
#include "srp_espnow.h"
#include "svc.h"

static const char *TAG = "c5r_now";

#define TASK_STACK      4096
#define TASK_PRIO       6           /* as the Wi-Fi mode's task: below the link task (10) */
#define TURN_MS         10          /* how long the task waits for a frame before looking for send results */
#define STOP_WAIT_MS    3000
#define RX_DEPTH        16
#define MAX_PEERS       16          /* unicast peers kept; the broadcast peer is extra */
#define MAX_PENDING     16          /* sends the driver has not reported, plus results not yet sent on */
#define FIRST_CHANNEL   1

typedef struct {
    uint8_t src[SRP_ESPNOW_MAC_LEN];
    int8_t rssi;
    uint8_t channel;
    uint8_t len;
    uint32_t t_ms;
    uint8_t data[SRP_ESPNOW_DATA_MAX];
} rx_item_t;

typedef struct {
    uint16_t send_id;
    uint8_t status;
} sent_item_t;

typedef struct {
    bool used;
    uint8_t mac[SRP_ESPNOW_MAC_LEN];
    uint32_t tick;                  /* when it was last used: a counter, not a time */
} peer_t;

static const uint8_t k_bcast[SRP_ESPNOW_MAC_LEN] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

static svc_t *s_svc;
static SemaphoreHandle_t s_mx;      /* guards the state marked "under s_mx"; made once, kept */
static SemaphoreHandle_t s_done;    /* given by the task as it ends; made once, kept */
static QueueHandle_t s_q;           /* rx_item_t, from the receive callback */
static QueueHandle_t s_sq;          /* sent_item_t, from the send callback */
static bool s_task_up;
static bool s_wedged;               /* the task did not end; start refuses until a restart */
static volatile bool s_stop;
static bool s_once;                 /* what cannot be undone is set up */
static bool s_wifi_inited, s_wifi_started, s_now_inited;

static srp_espnow_config_t s_cfg;   /* under s_mx */
static uint8_t s_chan;              /* under s_mx */
static uint16_t s_pend[MAX_PENDING];    /* send IDs the driver has not reported yet, oldest first; under s_mx */
static uint8_t s_pend_head, s_pend_n;   /* under s_mx */
static uint8_t s_inflight;          /* IDs in s_pend plus results in s_sq; under s_mx. Never over MAX_PENDING,
                                       so the send callback always finds room in s_sq */
static uint16_t s_next_id;          /* link task only */
static peer_t s_peers[MAX_PEERS];   /* link task only */
static uint32_t s_tick;             /* link task only */
static uint8_t s_mac[SRP_ESPNOW_MAC_LEN];

static struct {
    uint32_t rx, rx_dropped, rx_filtered, tx, tx_fail;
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

static int fail(svc_t *s, const char *why)
{
    svc_err_text(s, why);
    return SRP_ERR_INTERNAL;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* --- the driver's callbacks, on the Wi-Fi task --- */
static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    QueueHandle_t q = s_q;
    if (!q || !info || !info->src_addr || !info->rx_ctrl || !data || len < 1 || len > (int)SRP_ESPNOW_DATA_MAX) {
        return;
    }
    take();
    srp_espnow_config_t cfg = s_cfg;
    uint8_t chan = s_chan;
    give();
    if (!srp_espnow_filter_match(&cfg, data, (size_t)len)) {
        count(&s_stats.rx_filtered);
        return;
    }
    rx_item_t it;
    memcpy(it.src, info->src_addr, SRP_ESPNOW_MAC_LEN);
    it.rssi = (int8_t)info->rx_ctrl->rssi;
    it.channel = chan;
    it.len = (uint8_t)len;
    it.t_ms = now_ms();
    memcpy(it.data, data, (size_t)len);
    if (xQueueSend(q, &it, 0) != pdTRUE) {
        count(&s_stats.rx_dropped);
    }
}

static void on_sent(const esp_now_send_info_t *tx_info, esp_now_send_status_t status)
{
    (void)tx_info;
    bool ok = status == ESP_NOW_SEND_SUCCESS;
    count(ok ? &s_stats.tx : &s_stats.tx_fail);
    sent_item_t it = {.send_id = 0, .status = ok ? SRP_ESPNOW_SENT_OK : SRP_ESPNOW_SENT_FAILED};
    bool have = false;
    take();
    if (s_pend_n > 0) {
        it.send_id = s_pend[s_pend_head];
        s_pend_head = (uint8_t)((s_pend_head + 1) % MAX_PENDING);
        s_pend_n--;
        have = true;
    }
    give();
    if (!have) {
        return;                     /* a report for a send we do not know: nothing to match it to */
    }
    if (xQueueSend(s_sq, &it, 0) != pdTRUE) {
        take();                     /* cannot happen (see s_inflight); keep the count honest */
        if (s_inflight > 0) {
            s_inflight--;
        }
        give();
    }
}

/* --- peers, on the link task --- */
static bool is_bcast(const uint8_t *mac)
{
    return memcmp(mac, k_bcast, SRP_ESPNOW_MAC_LEN) == 0;
}

/* Make sure `mac` is in the driver's peer list, evicting the least recently used when the table
 * is full. Peers are unencrypted and have channel 0: "the channel the station is on", so a
 * channel change needs no change to them. */
static int peer_use(svc_t *s, const uint8_t *mac)
{
    int free_i = -1;
    int lru = -1;
    for (int i = 0; i < MAX_PEERS; i++) {
        if (!s_peers[i].used) {
            if (free_i < 0) {
                free_i = i;
            }
        } else if (memcmp(s_peers[i].mac, mac, SRP_ESPNOW_MAC_LEN) == 0) {
            s_peers[i].tick = ++s_tick;
            return SRP_OK;
        } else if (lru < 0 || (int32_t)(s_peers[i].tick - s_peers[lru].tick) < 0) {
            lru = i;
        }
    }
    int slot = free_i;
    if (slot < 0) {
        slot = lru;
        esp_now_del_peer(s_peers[slot].mac);
        s_peers[slot].used = false;
    }
    esp_now_peer_info_t p;
    memset(&p, 0, sizeof(p));
    memcpy(p.peer_addr, mac, SRP_ESPNOW_MAC_LEN);
    p.channel = 0;
    p.ifidx = WIFI_IF_STA;
    p.encrypt = false;
    esp_err_t e = esp_now_add_peer(&p);
    if (e != ESP_OK && e != ESP_ERR_ESPNOW_EXIST) {
        char why[48];
        snprintf(why, sizeof(why), "peer refused: %.20s", esp_err_to_name(e));
        return fail(s, why);
    }
    s_peers[slot].used = true;
    memcpy(s_peers[slot].mac, mac, SRP_ESPNOW_MAC_LEN);
    s_peers[slot].tick = ++s_tick;
    return SRP_OK;
}

/* --- handlers, on the link task --- */
static int h_config(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    if (!c5r_mode_running(SRP_MODE_ESPNOW)) {
        return SRP_ERR_MODE;
    }
    srp_espnow_config_t c;
    if (!srp_espnow_config_get(req->payload, req->len, &c)) {
        return bad(s, "config: channel, flags 0 or 1, filter 0-8 bytes");
    }
    if (!srp_espnow_channel_ok(s->region, c.channel)) {
        if (srp_espnow_channel_ok(SRP_REGION_LAB, c.channel)) {
            svc_err_text(s, "channel not allowed in this region");
            return SRP_ERR_DENIED;
        }
        return bad(s, "no such channel");
    }
    esp_err_t e = esp_wifi_set_channel(c.channel, WIFI_SECOND_CHAN_NONE);
    if (e != ESP_OK) {
        char why[48];
        snprintf(why, sizeof(why), "driver refused channel: %.20s", esp_err_to_name(e));
        return bad(s, why);
    }
    take();
    s_cfg = c;
    s_chan = c.channel;
    give();
    *rsp_len = 0;
    return SRP_OK;
}

static int h_send(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (!c5r_mode_running(SRP_MODE_ESPNOW)) {
        return SRP_ERR_MODE;
    }
    srp_espnow_send_t m;
    if (!srp_espnow_send_get(req->payload, req->len, &m)) {
        return bad(s, "send: MAC, then 1-250 bytes");
    }
    if (s->region != SRP_REGION_US_CA && s->region != SRP_REGION_LAB) {
        svc_err_text(s, "set a region first");
        return SRP_ERR_DENIED;
    }
    /* The region may have changed since the last config: hold the limit now. */
    take();
    uint8_t chan = s_chan;
    give();
    if (!srp_espnow_channel_ok(s->region, chan)) {
        svc_err_text(s, "channel not allowed in this region");
        return SRP_ERR_DENIED;
    }
    if (cap < SRP_ESPNOW_SEND_REPLY_LEN) {
        return SRP_ERR_INTERNAL;
    }
    if (!is_bcast(m.dest)) {
        int rc = peer_use(s, m.dest);
        if (rc != SRP_OK) {
            return rc;
        }
    }
    take();
    if (s_inflight >= MAX_PENDING) {
        give();
        svc_err_text(s, "too many sends waiting");
        return SRP_ERR_BUSY;
    }
    uint16_t id = s_next_id;
    s_next_id = (uint16_t)(id + 1 == 0 ? 1 : id + 1);
    s_pend[(s_pend_head + s_pend_n) % MAX_PENDING] = id;
    s_pend_n++;
    s_inflight++;
    give();

    esp_err_t e = esp_now_send(m.dest, m.data, m.len);
    if (e != ESP_OK) {
        /* Nothing was queued, so no report will come: take the ID back. Reports for earlier sends
         * only remove entries from the front, so this one is still the last. */
        take();
        if (s_pend_n > 0) {
            s_pend_n--;
        }
        if (s_inflight > 0) {
            s_inflight--;
        }
        give();
        s_next_id = id;
        count(&s_stats.tx_fail);
        if (e == ESP_ERR_ESPNOW_NO_MEM) {
            svc_err_text(s, "radio queue full");
            return SRP_ERR_BUSY;
        }
        char why[48];
        snprintf(why, sizeof(why), "send refused: %.20s", esp_err_to_name(e));
        return fail(s, why);
    }
    *rsp_len = srp_espnow_send_id_put(rsp, cap, id);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_stat(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    (void)req;
    if (!c5r_mode_running(SRP_MODE_ESPNOW)) {
        return SRP_ERR_MODE;
    }
    take();
    uint8_t chan = s_chan;
    give();
    srp_espnow_stat_t st = {
        .rx = load(&s_stats.rx),
        .rx_dropped = load(&s_stats.rx_dropped),
        .rx_filtered = load(&s_stats.rx_filtered),
        .tx = load(&s_stats.tx),
        .tx_fail = load(&s_stats.tx_fail),
        .channel = chan,
    };
    memcpy(st.own_mac, s_mac, SRP_ESPNOW_MAC_LEN);
    *rsp_len = srp_espnow_stat_put(rsp, cap, &st);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

/* --- the mode task --- */
static void emit_rx(const rx_item_t *it)
{
    uint8_t buf[SRP_ESPNOW_RX_HDR_LEN + SRP_ESPNOW_DATA_MAX];
    srp_espnow_rx_t r = {
        .rssi = it->rssi,
        .channel = it->channel,
        .t_ms = it->t_ms,
        .len = it->len,
        .data = it->data,
    };
    memcpy(r.src, it->src, SRP_ESPNOW_MAC_LEN);
    size_t n = srp_espnow_rx_put(buf, sizeof(buf), &r);
    if (n && svc_event(s_svc, SRP_T_ESPNOW_RX, buf, n) == 0) {
        count(&s_stats.rx);
    } else {
        count(&s_stats.rx_dropped);
    }
}

static void emit_sent(const sent_item_t *it)
{
    uint8_t buf[SRP_ESPNOW_SENT_LEN];
    srp_espnow_sent_t r = {.send_id = it->send_id, .status = it->status};
    size_t n = srp_espnow_sent_put(buf, sizeof(buf), &r);
    if (n) {
        svc_event(s_svc, SRP_T_ESPNOW_SEND, buf, n);
    }
    take();
    if (s_inflight > 0) {
        s_inflight--;
    }
    give();
}

static void mode_task(void *arg)
{
    (void)arg;
    rx_item_t it;
    sent_item_t st;
    while (!s_stop) {
        if (xQueueReceive(s_q, &it, pdMS_TO_TICKS(TURN_MS)) == pdTRUE) {
            emit_rx(&it);
        }
        while (!s_stop && xQueueReceive(s_sq, &st, 0) == pdTRUE) {
            emit_sent(&st);
        }
    }
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);                  /* holds nothing now: stop() frees the rest */
}

/* --- lifecycle --- */

/* Undo whatever start() got as far as, in reverse; also what stop() does. Safe at any stage. */
static void teardown(void)
{
    if (s_now_inited) {
        esp_now_deinit();               /* also drops every peer and both callbacks */
        s_now_inited = false;
    }
    if (s_wifi_started) {
        esp_wifi_stop();
        s_wifi_started = false;
    }
    if (s_wifi_inited) {
        esp_wifi_deinit();
        s_wifi_inited = false;
    }
    bool task_gone = true;
    if (s_task_up) {
        s_stop = true;
        task_gone = xSemaphoreTake(s_done, pdMS_TO_TICKS(STOP_WAIT_MS)) == pdTRUE;
        s_task_up = false;
    }
    if (task_gone) {
        if (s_q) {
            vQueueDelete(s_q);
            s_q = NULL;
        }
        if (s_sq) {
            vQueueDelete(s_sq);
            s_sq = NULL;
        }
    } else {
        /* The task may still use the queues: leave them, and refuse a new start. */
        ESP_LOGE(TAG, "ESP-NOW task did not end");
        s_wedged = true;
    }
    memset(s_peers, 0, sizeof(s_peers));
}

static int start(svc_t *s)
{
    s_svc = s;
    if (s_wedged) {
        return fail(s, "ESP-NOW task stuck; restart the C5");
    }
    if (!s_once) {
        /* The netif layer and the default event loop cannot be undone, and the Wi-Fi mode may have
         * made them already. NVS, which the PHY keeps its calibration in, is main.c's to start. */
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

    memset(&s_stats, 0, sizeof(s_stats));
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.channel = FIRST_CHANNEL;
    s_chan = FIRST_CHANNEL;
    s_pend_head = 0;
    s_pend_n = 0;
    s_inflight = 0;
    s_next_id = 1;
    s_tick = 0;
    memset(s_peers, 0, sizeof(s_peers));
    memset(s_mac, 0, sizeof(s_mac));
    s_stop = false;
    xSemaphoreTake(s_done, 0);

    /* Queues and task first: the callbacks start the moment ESP-NOW does, and stop() undoes it all
     * in the opposite order. */
    s_q = xQueueCreate(RX_DEPTH, sizeof(rx_item_t));
    s_sq = xQueueCreate(MAX_PENDING, sizeof(sent_item_t));
    if (!s_q || !s_sq || xTaskCreate(mode_task, "c5r_now", TASK_STACK, NULL, TASK_PRIO, NULL) != pdPASS) {
        teardown();
        return fail(s, "no memory for the ESP-NOW task");
    }
    s_task_up = true;

    /* The error name goes into the reply: the log is on UART0, which the bench build leaves unwired. */
    char why_buf[64];
    const char *why = NULL;
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ic.nvs_enable = 0;      /* settings stay in RAM (WIFI_STORAGE_RAM below): the driver needs no NVS */
    esp_err_t err = esp_wifi_init(&ic);
    if (err != ESP_OK) {
        snprintf(why_buf, sizeof(why_buf), "Wi-Fi driver init failed: %.24s", esp_err_to_name(err));
        why = why_buf;
    } else {
        s_wifi_inited = true;
    }
    /* A station that never connects. Region: US for US/Canada and for Licensed Laboratory alike (the
     * Wi-Fi mode does the same); 802.11d off, so nothing on the air can widen the channels. Which
     * channels the Tab5 may pick is srp_espnow_channel_ok(). */
    if (!why && (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
                 esp_wifi_set_country_code("US", false) != ESP_OK)) {
        why = "the Wi-Fi driver refused its settings";
    }
    if (!why) {
        err = esp_wifi_start();
        if (err != ESP_OK) {
            snprintf(why_buf, sizeof(why_buf), "Wi-Fi driver start failed: %.24s", esp_err_to_name(err));
            why = why_buf;
        } else {
            s_wifi_started = true;
        }
    }
    if (!why && esp_wifi_set_channel(FIRST_CHANNEL, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
        why = "the Wi-Fi driver would not take the channel";
    }
    if (!why) {
        err = esp_now_init();
        if (err != ESP_OK) {
            snprintf(why_buf, sizeof(why_buf), "ESP-NOW init failed: %.24s", esp_err_to_name(err));
            why = why_buf;
        } else {
            s_now_inited = true;
        }
    }
    if (!why && (esp_now_register_send_cb(on_sent) != ESP_OK || esp_now_register_recv_cb(on_recv) != ESP_OK)) {
        why = "ESP-NOW callbacks refused";
    }
    if (!why) {
        esp_now_peer_info_t p;
        memset(&p, 0, sizeof(p));
        memcpy(p.peer_addr, k_bcast, SRP_ESPNOW_MAC_LEN);
        p.channel = 0;
        p.ifidx = WIFI_IF_STA;
        p.encrypt = false;
        if (esp_now_add_peer(&p) != ESP_OK) {
            why = "ESP-NOW broadcast peer refused";
        }
    }
    if (!why) {
        esp_wifi_get_mac(WIFI_IF_STA, s_mac);
    }
    if (why) {
        ESP_LOGE(TAG, "start failed: %s", why);
        teardown();
        return fail(s, why);
    }
    ESP_LOGI(TAG, "ESP-NOW on, channel %d", FIRST_CHANNEL);
    return SRP_OK;
}

static void stop(svc_t *s)
{
    (void)s;
    teardown();
    ESP_LOGI(TAG, "ESP-NOW off");
}

static void init(svc_t *s)
{
    s_svc = s;
    svc_register(s, SRP_T_ESPNOW_CONFIG, h_config);
    svc_register(s, SRP_T_ESPNOW_SEND, h_send);
    svc_register(s, SRP_T_ESPNOW_STAT, h_stat);
    /* SRP_T_ESPNOW_RX is an event only: no handler, so a request of that type is SRP_ERR_UNKNOWN. */
}

const c5r_mode_t c5r_mode_espnow = {SRP_MODE_ESPNOW, SRP_CAP_ESPNOW, init, start, stop};

#endif /* CONFIG_C5R_MODE_ESPNOW */
