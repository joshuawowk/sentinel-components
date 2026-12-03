/*
 * Raw IEEE 802.15.4 mode (SRP_MODE_802154): capture every frame on one channel, scan channels
 * for energy, send single frames. Message types 0x10-0x14 and their payloads: srp_msg.h and
 * sapp_radio/shared/srp_154.h. Zigbee, Thread and Matter decoding is the Tab5's job.
 *
 * Three contexts share the state below:
 *   - handlers, on the link task: one at a time, answer within a few ms;
 *   - the mode task: moves captured frames to the link and runs energy scans;
 *   - the radio driver's callbacks, in the interrupt: queue a frame, wake a waiter.
 */
#include "sdkconfig.h"

#if CONFIG_C5R_MODE_802154

#include <string.h>
#include "esp_attr.h"
#include "esp_ieee802154.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "modes.h"
#include "srp_154.h"
#include "svc.h"

static const char *TAG = "c5r154";

/* The radio's own power table (what its driver clamps to), which the driver does not export. */
extern const int8_t *bt_bb_get_tx_pwr_table(uint8_t *length);

#define LAB_MAX_DBM         20
#define FALLBACK_MIN_DBM    (-24)
#define DEFAULT_TX_DBM      0
#define NO_READING          INT8_MIN

#define TASK_STACK          4096
#define TASK_PRIO           9       /* below the link task (10): handlers stay quick */
#define TASK_POLL_MS        20      /* how soon the task notices a scan request or a stop */
#define STOP_WAIT_MS        3000
#define LOCK_WAIT_MS        50
#define TX_WAIT_MS          50
#define ED_PIECE_SYMBOLS    64      /* 16 us each: about 1 ms. The radio reports the average over a
                                       run, so short runs keep a burst from being averaged away */
#define ED_PIECE_WAIT_MS    30
#define DWELL_MAX_MS        1000

/* The driver hands over the length, the MAC bytes without their FCS, then RSSI and LQI in the
 * FCS's place. So the queue holds the MAC bytes; the task appends the FCS it computes. */
#define MAC_MAX             (SRP_154_PSDU_MAX - SRP_154_FCS_LEN)

typedef struct {
    uint32_t timestamp_us;
    int8_t rssi;
    uint8_t lqi;
    uint8_t channel;
    uint8_t len;                    /* MAC bytes */
    uint8_t mac[MAC_MAX];
} rx_item_t;

static svc_t *s_svc;
static QueueHandle_t s_q;
static SemaphoreHandle_t s_lock;    /* the state below, against the end of a scan */
static SemaphoreHandle_t s_tx_sem;  /* given by the transmit callbacks */
static SemaphoreHandle_t s_ed_sem;  /* given by the energy-detect callback */
static SemaphoreHandle_t s_done;    /* given by the task as it ends */
static bool s_task_up;
static bool s_wedged;               /* the task did not end; start refuses until a restart */

static volatile bool s_stop;
static volatile bool s_scan_req;    /* the handler asked; the task has not begun */
static volatile bool s_scan_busy;   /* from the request until the radio is back on its channel */
static uint32_t s_scan_mask;
static uint32_t s_scan_dwell_ms;

static srp_154_config_t s_cfg;      /* what is applied */
static bool s_rx_on;                /* what the Tab5 asked for; the radio follows it unless scanning */
static int8_t s_pwr_lo, s_pwr_hi;

static volatile uint8_t s_tx_result;
static volatile int8_t s_ed_power;
static uint8_t s_tx_buf[1 + SRP_154_PSDU_MAX];     /* the driver reads it until the send is done */

static struct {
    uint32_t rx_frames, rx_dropped, rx_bad_fcs, tx_frames, tx_failed;
} s_stats;

static IRAM_ATTR void count(uint32_t *c)
{
    __atomic_fetch_add(c, 1, __ATOMIC_RELAXED);
}

/* --- the radio driver's callbacks, in the interrupt --- */
static IRAM_ATTR void on_rx_done(uint8_t *frame, esp_ieee802154_frame_info_t *info)
{
    uint8_t len = frame[0];             /* the PSDU length, FCS included */
    QueueHandle_t q = s_q;
    /* During a scan the radio only listens between measurements: nothing to keep. */
    if (q && !s_scan_busy && len >= 3 && len <= SRP_154_PSDU_MAX) {
        rx_item_t it;
        it.timestamp_us = (uint32_t)info->timestamp;    /* esp_timer us at the start of the frame */
        it.rssi = info->rssi;
        it.lqi = info->lqi;
        it.channel = info->channel;
        it.len = (uint8_t)(len - SRP_154_FCS_LEN);
        memcpy(it.mac, frame + 1, it.len);
        BaseType_t woken = pdFALSE;
        if (xQueueSendFromISR(q, &it, &woken) != pdTRUE) {
            count(&s_stats.rx_dropped);
        }
        if (woken) {
            portYIELD_FROM_ISR();
        }
    }
    esp_ieee802154_receive_handle_done(frame);
}

static IRAM_ATTR void tx_finished(uint8_t result)
{
    BaseType_t woken = pdFALSE;
    s_tx_result = result;
    xSemaphoreGiveFromISR(s_tx_sem, &woken);
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

static IRAM_ATTR void on_tx_done(const uint8_t *frame, const uint8_t *ack, esp_ieee802154_frame_info_t *ack_info)
{
    (void)frame;
    (void)ack_info;
    if (ack) {
        esp_ieee802154_receive_handle_done(ack);
    }
    tx_finished(SRP_154_TX_OK);
}

static IRAM_ATTR void on_tx_failed(const uint8_t *frame, esp_ieee802154_tx_error_t error)
{
    (void)frame;
    switch (error) {
    case ESP_IEEE802154_TX_ERR_CCA_BUSY:
        tx_finished(SRP_154_TX_CCA_BUSY);
        break;
    case ESP_IEEE802154_TX_ERR_NO_ACK:
    case ESP_IEEE802154_TX_ERR_INVALID_ACK:
        tx_finished(SRP_154_TX_NO_ACK);
        break;
    default:
        tx_finished(SRP_154_TX_ABORTED);
        break;
    }
}

static IRAM_ATTR void on_ed_done(int8_t power)
{
    BaseType_t woken = pdFALSE;
    s_ed_power = power;
    xSemaphoreGiveFromISR(s_ed_sem, &woken);
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

/* --- helpers --- */
static bool lock(void)
{
    return xSemaphoreTake(s_lock, pdMS_TO_TICKS(LOCK_WAIT_MS)) == pdTRUE;
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

static int bad(svc_t *s, const char *why)
{
    svc_err_text(s, why);
    return SRP_ERR_BAD_PAYLOAD;
}

static int8_t region_cap(const svc_t *s)
{
    return s->region == SRP_REGION_LAB ? LAB_MAX_DBM : CONFIG_C5R_154_MAX_TX_DBM;
}

/* What the radio will really send at: the request, cut to the region's limit and to what the
 * radio can do at either end. */
static int8_t power_for(const svc_t *s, int8_t want)
{
    int8_t v = want;
    int8_t cap = region_cap(s);
    if (cap > s_pwr_hi) {
        cap = s_pwr_hi;
    }
    if (v > cap) {
        v = cap;
    }
    if (v < s_pwr_lo) {
        v = s_pwr_lo;
    }
    return v;
}

static void read_power_range(void)
{
    uint8_t n = 0;
    const int8_t *t = bt_bb_get_tx_pwr_table(&n);
    if (t && n > 0 && t[0] <= t[n - 1]) {
        s_pwr_lo = t[0];
        s_pwr_hi = t[n - 1];
    } else {
        s_pwr_lo = FALLBACK_MIN_DBM;
        s_pwr_hi = LAB_MAX_DBM;
    }
}

/* Put the radio where the Tab5 asked: listening on the channel, or asleep. Call with s_lock held
 * and no scan running. A channel or power change only reaches the radio on its next operation,
 * and receive() restarts the capture when one is pending. */
static bool apply_rx(void)
{
    if (s_rx_on) {
        esp_ieee802154_set_rx_when_idle(true);
        return esp_ieee802154_receive() == ESP_OK;
    }
    esp_ieee802154_set_rx_when_idle(false);
    esp_ieee802154_sleep();
    return true;
}

/* --- handlers, on the link task --- */
static int h_config(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (!c5r_mode_running(SRP_MODE_802154)) {
        return SRP_ERR_MODE;
    }
    srp_154_config_t want;
    if (!srp_154_config_get(req->payload, req->len, &want)) {
        return bad(s, "config is 8 bytes");
    }
    if (want.channel < SRP_154_CH_MIN || want.channel > SRP_154_CH_MAX) {
        return bad(s, "channel 11-26");
    }
    if (!lock()) {
        svc_err_text(s, "radio busy");
        return SRP_ERR_BUSY;
    }
    s_cfg.channel = want.channel;
    s_cfg.tx_dbm = power_for(s, want.tx_dbm);
    s_cfg.flags = 0;                    /* no frame with a bad FCS reaches us; see on_rx_done */
    s_cfg.reserved = 0;
    s_cfg.pan_id = want.pan_id;         /* kept for frames the C5 builds later: no filter in use */
    s_cfg.short_addr = want.short_addr;
    esp_ieee802154_set_txpower(s_cfg.tx_dbm);
    int rc = SRP_OK;
    /* A scan keeps the radio and puts it back on this channel when it ends. */
    if (!s_scan_busy) {
        esp_ieee802154_set_channel(s_cfg.channel);
        if (s_rx_on && !apply_rx()) {
            rc = SRP_ERR_INTERNAL;
        }
    }
    unlock();
    if (rc != SRP_OK) {
        svc_err_text(s, "radio would not listen");
        return rc;
    }
    *rsp_len = srp_154_config_put(rsp, cap, &s_cfg);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_rx(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    if (!c5r_mode_running(SRP_MODE_802154)) {
        return SRP_ERR_MODE;
    }
    if (req->len < 1 || req->payload[0] > 1) {
        return bad(s, "rx is 0 or 1");
    }
    if (!lock()) {
        svc_err_text(s, "radio busy");
        return SRP_ERR_BUSY;
    }
    s_rx_on = req->payload[0] == 1;
    bool ok = s_scan_busy || apply_rx();
    if (!ok) {
        s_rx_on = false;
        apply_rx();
    }
    unlock();
    if (!ok) {
        svc_err_text(s, "radio would not listen");
        return SRP_ERR_INTERNAL;
    }
    *rsp_len = 0;
    return SRP_OK;
}

static int h_ed_scan(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    if (!c5r_mode_running(SRP_MODE_802154)) {
        return SRP_ERR_MODE;
    }
    srp_154_ed_req_t r;
    if (!srp_154_ed_req_get(req->payload, req->len, &r)) {
        return bad(s, "scan is 6 bytes");
    }
    if (!srp_154_mask_ok(r.channel_mask)) {
        return bad(s, "channels 11-26");
    }
    if (r.dwell_ms < 1 || r.dwell_ms > DWELL_MAX_MS) {
        return bad(s, "dwell 1-1000 ms");
    }
    if (!lock()) {
        svc_err_text(s, "radio busy");
        return SRP_ERR_BUSY;
    }
    if (s_scan_busy) {
        unlock();
        svc_err_text(s, "a scan is running");
        return SRP_ERR_BUSY;
    }
    s_scan_mask = r.channel_mask;
    s_scan_dwell_ms = r.dwell_ms;
    s_scan_busy = true;
    s_scan_req = true;
    unlock();
    *rsp_len = 0;
    return SRP_OK;
}

static int h_tx(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (!c5r_mode_running(SRP_MODE_802154)) {
        return SRP_ERR_MODE;
    }
    /* flags byte, then 3-125 bytes of MAC frame: the radio adds the 2-byte FCS */
    if (req->len < 1 + 3 || req->len > 1 + (SRP_154_PSDU_MAX - SRP_154_FCS_LEN)) {
        return bad(s, "frame is 3-125 bytes");
    }
    if (s->region != SRP_REGION_US_CA && s->region != SRP_REGION_LAB) {
        svc_err_text(s, "set a region first");
        return SRP_ERR_DENIED;
    }
    if (!lock()) {
        svc_err_text(s, "radio busy");
        return SRP_ERR_BUSY;
    }
    if (s_scan_busy) {
        unlock();
        svc_err_text(s, "a scan is running");
        return SRP_ERR_BUSY;
    }
    /* The region may have changed since the last config: hold the limit now. */
    int8_t dbm = power_for(s, s_cfg.tx_dbm);
    if (dbm > region_cap(s)) {
        unlock();
        svc_err_text(s, "radio's lowest power is over the limit");
        return SRP_ERR_DENIED;
    }
    s_cfg.tx_dbm = dbm;
    esp_ieee802154_set_txpower(dbm);
    esp_ieee802154_set_channel(s_cfg.channel);

    size_t n = req->len - 1;
    s_tx_buf[0] = (uint8_t)(n + SRP_154_FCS_LEN);
    memcpy(s_tx_buf + 1, req->payload + 1, n);
    bool cca = (req->payload[0] & SRP_154_TX_CCA) != 0;

    uint8_t result = SRP_154_TX_TIMEOUT;
    xSemaphoreTake(s_tx_sem, 0);
    if (esp_ieee802154_transmit(s_tx_buf, cca) != ESP_OK) {
        count(&s_stats.tx_failed);
        apply_rx();
        unlock();
        svc_err_text(s, "radio would not send");
        return SRP_ERR_INTERNAL;
    }
    if (xSemaphoreTake(s_tx_sem, pdMS_TO_TICKS(TX_WAIT_MS)) == pdTRUE) {
        result = s_tx_result;
    }
    /* After a send the driver listens again when rx_when_idle is on, and sleeps when it is off;
     * after a timeout this also stops whatever the radio is still doing. */
    apply_rx();
    unlock();

    count(result == SRP_154_TX_OK ? &s_stats.tx_frames : &s_stats.tx_failed);
    if (cap < 1) {
        return SRP_ERR_INTERNAL;
    }
    rsp[0] = result;
    *rsp_len = 1;
    return SRP_OK;
}

static int h_stats(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    (void)req;
    if (!c5r_mode_running(SRP_MODE_802154)) {
        return SRP_ERR_MODE;
    }
    srp_154_stats_t st = {
        .rx_frames = s_stats.rx_frames,
        .rx_dropped = s_stats.rx_dropped,
        .rx_bad_fcs = s_stats.rx_bad_fcs,
        .tx_frames = s_stats.tx_frames,
        .tx_failed = s_stats.tx_failed,
        .channel = s_cfg.channel,
        .receiving = s_rx_on,
    };
    *rsp_len = srp_154_stats_put(rsp, cap, &st);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

/* --- the mode task --- */
static void send_frame(const rx_item_t *it)
{
    uint8_t psdu[SRP_154_PSDU_MAX];
    uint8_t out[SRP_154_FRAME_HDR_LEN + SRP_154_PSDU_MAX];
    memcpy(psdu, it->mac, it->len);
    /* The radio has already checked the FCS and dropped a frame that fails; this rebuilds it. */
    uint16_t fcs = srp_154_fcs(it->mac, it->len);
    psdu[it->len] = (uint8_t)fcs;
    psdu[it->len + 1] = (uint8_t)(fcs >> 8);
    srp_154_frame_t f = {
        .timestamp_us = it->timestamp_us,
        .rssi = it->rssi,
        .lqi = it->lqi,
        .channel = it->channel,
        .flags = 0,
        .len = (uint8_t)(it->len + SRP_154_FCS_LEN),
        .psdu = psdu,
    };
    size_t n = srp_154_frame_put(out, sizeof(out), &f);
    if (n && svc_event(s_svc, SRP_T_154_RX, out, n) == 0) {
        count(&s_stats.rx_frames);
    } else {
        count(&s_stats.rx_dropped);
    }
}

/* One channel: the highest of the short measurements over the dwell. NO_READING when none came. */
static int8_t measure(uint8_t channel, uint32_t dwell_ms)
{
    int8_t best = NO_READING;
    int64_t end = esp_timer_get_time() + (int64_t)dwell_ms * 1000;
    esp_ieee802154_set_channel(channel);
    do {
        xSemaphoreTake(s_ed_sem, 0);
        if (esp_ieee802154_energy_detect(ED_PIECE_SYMBOLS) != ESP_OK) {
            vTaskDelay(1);
        } else if (xSemaphoreTake(s_ed_sem, pdMS_TO_TICKS(ED_PIECE_WAIT_MS)) == pdTRUE && s_ed_power > best) {
            best = s_ed_power;
        }
    } while (!s_stop && esp_timer_get_time() < end);
    return best;
}

static void run_scan(void)
{
    srp_154_ed_t res;
    memset(&res, 0, sizeof(res));
    /* Keep the radio on between measurements instead of letting it sleep and wake each time. */
    esp_ieee802154_set_rx_when_idle(true);
    for (uint8_t ch = SRP_154_CH_MIN; ch <= SRP_154_CH_MAX && !s_stop; ch++) {
        if (s_scan_mask & (1u << ch)) {
            res.channel[res.count] = ch;
            res.dbm[res.count] = measure(ch, s_scan_dwell_ms);
            res.count++;
        }
    }
    if (s_stop) {
        s_scan_busy = false;            /* stop() shuts the radio down: no event, nothing to restore */
        return;
    }
    /* Back to the Tab5's channel and capture state; handlers recorded changes made meanwhile. */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_ieee802154_set_channel(s_cfg.channel);
    if (!apply_rx()) {
        ESP_LOGW(TAG, "radio would not listen again after the scan");
    }
    s_scan_busy = false;
    unlock();

    uint8_t out[1 + 2 * 16];
    size_t n = srp_154_ed_put(out, sizeof(out), &res);
    if (n) {
        svc_event(s_svc, SRP_T_154_ED_SCAN, out, n);
    }
}

static void mode_task(void *arg)
{
    (void)arg;
    rx_item_t it;
    while (!s_stop) {
        if (s_scan_req) {
            s_scan_req = false;
            run_scan();
        } else if (xQueueReceive(s_q, &it, pdMS_TO_TICKS(TASK_POLL_MS)) == pdTRUE) {
            send_frame(&it);
        }
    }
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);                  /* holds nothing now: stop() frees the rest */
}

/* --- lifecycle --- */
static void free_sync(void)
{
    if (s_q) {
        vQueueDelete(s_q);
        s_q = NULL;
    }
    SemaphoreHandle_t *all[] = {&s_lock, &s_tx_sem, &s_ed_sem, &s_done};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        if (*all[i]) {
            vSemaphoreDelete(*all[i]);
            *all[i] = NULL;
        }
    }
}

static void mode_init(svc_t *s)
{
    s_svc = s;
    svc_register(s, SRP_T_154_CONFIG, h_config);
    svc_register(s, SRP_T_154_RX, h_rx);
    svc_register(s, SRP_T_154_ED_SCAN, h_ed_scan);
    svc_register(s, SRP_T_154_TX, h_tx);
    svc_register(s, SRP_T_154_STATS, h_stats);
}

static int mode_start(svc_t *s)
{
    if (s_wedged) {
        svc_err_text(s, "802.15.4 task stuck; restart the C5");
        return SRP_ERR_INTERNAL;
    }
    s_q = xQueueCreate(CONFIG_C5R_154_RX_QUEUE, sizeof(rx_item_t));      /* internal RAM: no PSRAM */
    s_lock = xSemaphoreCreateMutex();
    s_tx_sem = xSemaphoreCreateBinary();
    s_ed_sem = xSemaphoreCreateBinary();
    s_done = xSemaphoreCreateBinary();
    if (!s_q || !s_lock || !s_tx_sem || !s_ed_sem || !s_done) {
        free_sync();
        svc_err_text(s, "out of memory");
        return SRP_ERR_INTERNAL;
    }
    s_stop = false;
    s_scan_req = false;
    s_scan_busy = false;
    s_rx_on = false;
    memset((void *)&s_stats, 0, sizeof(s_stats));

    const esp_ieee802154_event_cb_list_t cbs = {
        .rx_done_cb = on_rx_done,
        .tx_done_cb = on_tx_done,
        .tx_failed_cb = on_tx_failed,
        .ed_done_cb = on_ed_done,
    };
    if (esp_ieee802154_event_callback_list_register(cbs) != ESP_OK) {
        free_sync();
        svc_err_text(s, "radio callbacks refused");
        return SRP_ERR_INTERNAL;
    }
    if (esp_ieee802154_enable() != ESP_OK) {
        esp_ieee802154_disable();
        esp_ieee802154_event_callback_list_unregister();
        free_sync();
        svc_err_text(s, "radio would not start");
        return SRP_ERR_INTERNAL;
    }
    read_power_range();
    s_cfg = (srp_154_config_t){
        .channel = CONFIG_C5R_154_CHANNEL,
        .tx_dbm = 0,
        .flags = 0,
        .reserved = 0,
        .pan_id = 0xFFFF,
        .short_addr = 0xFFFF,
    };
    s_cfg.tx_dbm = power_for(s, DEFAULT_TX_DBM);
    /* The driver starts every enable on channel 11 at full power: set ours before anything runs. */
    esp_ieee802154_set_promiscuous(true);
    esp_ieee802154_set_rx_when_idle(false);
    esp_ieee802154_set_channel(s_cfg.channel);
    esp_ieee802154_set_txpower(s_cfg.tx_dbm);
    esp_ieee802154_sleep();

    if (xTaskCreate(mode_task, "c5r_154", TASK_STACK, NULL, TASK_PRIO, NULL) != pdPASS) {
        esp_ieee802154_disable();
        esp_ieee802154_event_callback_list_unregister();
        free_sync();
        svc_err_text(s, "out of memory");
        return SRP_ERR_INTERNAL;
    }
    s_task_up = true;
    ESP_LOGI(TAG, "802.15.4 on, channel %d, %d dBm (radio range %d to %d dBm)", s_cfg.channel, s_cfg.tx_dbm,
             s_pwr_lo, s_pwr_hi);
    return SRP_OK;
}

static void mode_stop(svc_t *s)
{
    (void)s;
    bool task_gone = true;
    if (s_task_up) {
        s_stop = true;
        task_gone = xSemaphoreTake(s_done, pdMS_TO_TICKS(STOP_WAIT_MS)) == pdTRUE;
        s_task_up = false;
    }
    esp_ieee802154_set_rx_when_idle(false);
    esp_ieee802154_sleep();
    esp_ieee802154_disable();
    esp_ieee802154_event_callback_list_unregister();
    if (task_gone) {
        free_sync();
    } else {
        /* The task may still use the queue and semaphores: leave them, and refuse a new start. */
        ESP_LOGE(TAG, "802.15.4 task did not end");
        s_wedged = true;
    }
    ESP_LOGI(TAG, "802.15.4 off");
}

const c5r_mode_t c5r_mode_802154 = {SRP_MODE_802154, SRP_CAP_802154, mode_init, mode_start, mode_stop};

#endif /* CONFIG_C5R_MODE_802154 */
