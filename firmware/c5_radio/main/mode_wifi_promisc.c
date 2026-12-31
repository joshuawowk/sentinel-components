/*
 * The Wi-Fi promiscuous (monitor) radio mode of the C5 radio service (modes.h, message types in
 * srp_msg.h and srp_wifi_promisc.h). A separate mode from the Wi-Fi station mode (mode_wifi.c):
 * a receive-only Wi-Fi capture mode. The C5 goes into monitor mode (unassociated), captures raw
 * 802.11 frames on one channel or while hopping, and sends each to the Tab5. SET_MODE stops
 * whichever mode ran first.
 *
 * Who does what (as in mode_wifi.c):
 *   - The handlers run on the link task. They check, answer and return at once. Driver calls that
 *     wait on the Wi-Fi task (set channel, filter, band, promiscuous) are made WITHOUT s_mx held,
 *     because the receive callback runs on that Wi-Fi task and takes s_mx: holding the lock across
 *     such a call would deadlock the C5.
 *   - The driver's promiscuous receive callback copies each frame into its wire form and drops it
 *     on a bounded queue, counting what will not fit so it never waits on the link.
 *   - The mode task drains the queue, sends each frame with svc_event(), and advances the channel
 *     when hopping is on. s_mx guards only the small shared state (the config, the queue handle,
 *     the hop list), never a driver call.
 *
 * Capture does not start on SET_MODE: the mode comes up quiet and starts only when the Tab5 sends
 * a CONFIG (as the 802.15.4 mode waits for RX on). A CONFIG with SRP_WIFI_PROMISC_CF_OFF, SET_MODE
 * to another mode, or idle stops it, so a C5 does not flood the link after an app ends.
 */
#include "sdkconfig.h"

#if CONFIG_C5R_MODE_WIFI_PROMISC

#include <stdlib.h>
#include <string.h>
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "modes.h"
#include "srp_wifi_promisc.h"

static const char *TAG = "c5r_wprom";

#define TASK_STACK      4096
#define TASK_PRIO       6           /* below the link task (10): handlers stay quick */
#define TURN_MS         20          /* how long the mode task waits for a frame before looking around */
#define LOW_HEAP_BYTES  (24 * 1024)
#define STOP_WAIT_MS    5000
#define HOP_MIN_MS      20u

/* A frame waiting for the link: the payload is already in its wire form (srp_wifi_promisc_rx_put). */
typedef struct {
    uint16_t len;
    uint8_t *buf;               /* malloc'd; whoever takes the item frees it */
} ditem_t;

static svc_t *s_svc;
static SemaphoreHandle_t s_mx;      /* guards the config, the queue handle and the hop list only */
static SemaphoreHandle_t s_done;    /* the mode task gives it when it has finished */
static QueueHandle_t s_dq;
static TaskHandle_t s_task;
static volatile bool s_quit;
static bool s_once;                 /* what cannot be undone is set up */
static bool s_wifi_inited, s_wifi_started, s_cb_set;
static bool s_wedged;               /* the task did not end: start refuses until a restart */
static volatile bool s_capturing;   /* promiscuous is enabled (events flow) */
static volatile bool s_applying;    /* a CONFIG is applying driver settings: the task holds off hopping */

static struct {                     /* under s_mx */
    uint8_t channel;
    uint8_t secondary;
    uint8_t band;
    uint16_t filter_mask;
    bool hop;
    uint16_t hop_dwell_ms;
} s_cfg;
static volatile uint16_t s_snaplen; /* read in the receive callback without the lock (16-bit atomic) */

/* The channels to hop across, built from the band at config time (under s_mx). */
static uint8_t s_hop_list[40];
static uint8_t s_hop_n;
static uint8_t s_hop_i;
static uint32_t s_hop_at;

static struct {
    uint32_t rx_frames, rx_dropped;
} s_stats;

/* The channels the C5 can capture on under the US country (srp_wifi_promisc_channel_ok). */
static const uint8_t k_ch_2g[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t k_ch_5g[] = {36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120,
                                  124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165, 173, 177};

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

static bool low_heap(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < LOW_HEAP_BYTES;
}

static void count_drop(void)
{
    __atomic_add_fetch(&s_stats.rx_dropped, 1, __ATOMIC_RELAXED);
}

/* Build the hop list for the band. 2.4 GHz channels for 2G and AUTO; 5 GHz for 5G and AUTO. */
static void build_hop_list(uint8_t band)
{
    s_hop_n = 0;
    if (band == SRP_WIFI_PROMISC_BAND_2G || band == SRP_WIFI_PROMISC_BAND_AUTO) {
        for (size_t i = 0; i < sizeof(k_ch_2g) && s_hop_n < sizeof(s_hop_list); i++) {
            s_hop_list[s_hop_n++] = k_ch_2g[i];
        }
    }
    if (band == SRP_WIFI_PROMISC_BAND_5G || band == SRP_WIFI_PROMISC_BAND_AUTO) {
        for (size_t i = 0; i < sizeof(k_ch_5g) && s_hop_n < sizeof(s_hop_list); i++) {
            s_hop_list[s_hop_n++] = k_ch_5g[i];
        }
    }
    s_hop_i = 0;
}

static wifi_band_mode_t band_mode(uint8_t band)
{
    switch (band) {
    case SRP_WIFI_PROMISC_BAND_2G: return WIFI_BAND_MODE_2G_ONLY;
    case SRP_WIFI_PROMISC_BAND_5G: return WIFI_BAND_MODE_5G_ONLY;
    default:                       return WIFI_BAND_MODE_AUTO;
    }
}

/* Put the radio on a channel. A driver call that waits on the Wi-Fi task: never call it with s_mx
 * held (it would deadlock the receive callback, which takes s_mx). */
static esp_err_t set_channel(uint8_t channel, uint8_t secondary)
{
    wifi_second_chan_t sec = secondary == SRP_WIFI_PROMISC_SEC_ABOVE ? WIFI_SECOND_CHAN_ABOVE :
                             secondary == SRP_WIFI_PROMISC_SEC_BELOW ? WIFI_SECOND_CHAN_BELOW :
                                                                       WIFI_SECOND_CHAN_NONE;
    return esp_wifi_set_channel(channel, sec);
}

/* --- the driver's promiscuous receive callback (Wi-Fi task context) --- */
static void promisc_cb(void *buf, wifi_promiscuous_pkt_type_t type)
{
    /* WIFI_PKT_MISC carries only the 64-byte header, no payload (its sig_len is not a byte count
     * we may read), so skip it: copying sig_len bytes would over-read the C5's heap. */
    if (!buf || type == WIFI_PKT_MISC) {
        return;
    }
    const wifi_promiscuous_pkt_t *pkt = buf;
    const wifi_pkt_rx_ctrl_t *rc = &pkt->rx_ctrl;
    uint16_t orig = (uint16_t)rc->sig_len;
    if (orig == 0) {
        return;                     /* nothing to send */
    }
    if (low_heap()) {
        count_drop();
        return;
    }
    uint16_t snap = s_snaplen;
    uint16_t cap = orig < snap ? orig : snap;
    if (cap == 0) {
        count_drop();
        return;
    }
    uint8_t *b = malloc((size_t)SRP_WIFI_PROMISC_RX_HDR_LEN + cap);
    if (!b) {
        count_drop();
        return;
    }
    uint8_t pkt_type = type == WIFI_PKT_MGMT ? SRP_WIFI_PROMISC_PKT_MGMT :
                       type == WIFI_PKT_CTRL ? SRP_WIFI_PROMISC_PKT_CTRL :
                                               SRP_WIFI_PROMISC_PKT_DATA;
    /* The ESP32-C5's receive-control header carries no legacy sig_mode/MCS/cwb: sig_mode takes the
     * reception format (wifi_rx_bb_format_t), mcs is "unknown" (the MCS is in HT-/VHT-/HE-SIG,
     * not decoded here), bandwidth is the receiver's current width, and flags marks a frame the
     * radio reported as damaged (rx_state != 0; a bad FCS, delivered only with F_FCSFAIL set). */
    srp_wifi_promisc_rx_t r = {
        .timestamp_us = (uint32_t)rc->timestamp,
        .rssi = (int8_t)rc->rssi,
        .noise_floor = (int8_t)rc->noise_floor,
        .channel = (uint8_t)rc->channel,
        .secondary = (uint8_t)rc->second,
        .rate = (uint8_t)rc->rate,
        .sig_mode = (uint8_t)rc->cur_bb_format,
        .mcs = SRP_WIFI_PROMISC_MCS_UNKNOWN,
        .bandwidth = rc->second ? 1u : 0u,
        .pkt_type = pkt_type,
        .flags = (uint8_t)(rc->rx_state ? SRP_WIFI_PROMISC_RX_F_BAD_FCS : 0),
        .orig_len = orig,
        .cap_len = cap,
        .bytes = pkt->payload,
    };
    size_t len = srp_wifi_promisc_rx_put(b, (size_t)SRP_WIFI_PROMISC_RX_HDR_LEN + cap, &r);
    if (len == 0) {
        free(b);
        count_drop();
        return;
    }
    ditem_t it = {.len = (uint16_t)len, .buf = b};
    bool ok = false;
    take();
    if (s_dq) {
        ok = xQueueSend(s_dq, &it, 0) == pdTRUE;
    }
    give();
    if (!ok) {
        free(b);
        count_drop();
    }
}

/* --- the mode task --- */
static void mode_task(void *arg)
{
    (void)arg;
    while (!s_quit) {
        /* channel hopping: pick the next channel under the lock, set it outside the lock */
        uint8_t next_ch = 0;
        bool do_hop = false;
        uint32_t dwell = SRP_WIFI_PROMISC_HOP_DEFAULT;
        take();
        if (s_capturing && s_cfg.hop && !s_applying && s_hop_n > 1 &&
            (int32_t)(now_ms() - s_hop_at) >= 0) {
            s_hop_i = (uint8_t)((s_hop_i + 1) % s_hop_n);
            next_ch = s_hop_list[s_hop_i];
            s_cfg.channel = next_ch;
            dwell = s_cfg.hop_dwell_ms;
            do_hop = true;
        }
        give();
        if (do_hop) {
            set_channel(next_ch, SRP_WIFI_PROMISC_SEC_NONE);
            s_hop_at = now_ms() + (dwell ? dwell : SRP_WIFI_PROMISC_HOP_DEFAULT);
        }

        ditem_t d;
        if (xQueueReceive(s_dq, &d, pdMS_TO_TICKS(TURN_MS)) == pdTRUE) {
            int more = 8;
            do {
                /* On stop, drop what is left instead of flushing it to the link (it would delay
                 * the next app's hello): free and quit quietly. */
                if (!s_quit && svc_event(s_svc, SRP_T_WIFI_PROMISC_RX, d.buf, d.len) == 0) {
                    __atomic_add_fetch(&s_stats.rx_frames, 1, __ATOMIC_RELAXED);
                } else if (!s_quit) {
                    count_drop();
                }
                free(d.buf);
            } while (!s_quit && --more > 0 && xQueueReceive(s_dq, &d, 0) == pdTRUE);
        }
    }
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);
}

/* --- handlers, on the link task --- */
#define NEED_MODE()                                         \
    do {                                                    \
        if (!c5r_mode_running(SRP_MODE_WIFI_PROMISC)) {     \
            return SRP_ERR_MODE;                            \
        }                                                   \
    } while (0)

static size_t config_reply(uint8_t *rsp, size_t cap)
{
    take();
    srp_wifi_promisc_config_t out = {
        .channel = s_cfg.channel, .secondary = s_cfg.secondary, .band = s_cfg.band,
        .filter_mask = s_cfg.filter_mask, .snaplen = s_snaplen,
        .flags = (uint8_t)((s_cfg.hop ? SRP_WIFI_PROMISC_CF_HOP : 0) |
                           (s_capturing ? 0 : SRP_WIFI_PROMISC_CF_OFF)),
        .hop_dwell_ms = s_cfg.hop_dwell_ms,
    };
    give();
    return srp_wifi_promisc_config_put(rsp, cap, &out);
}

static int h_config(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    NEED_MODE();
    srp_wifi_promisc_config_t c;
    if (!srp_wifi_promisc_config_get(req->payload, req->len, &c)) {
        return bad(s, "config is 10 bytes");
    }

    /* The off switch: stop capturing and quiet the link; nothing else is validated or applied. */
    if (c.flags & SRP_WIFI_PROMISC_CF_OFF) {
        if (s_capturing) {
            esp_wifi_set_promiscuous(false);        /* outside the lock */
            s_capturing = false;
        }
        take();
        s_cfg.hop = false;
        give();
        *rsp_len = config_reply(rsp, cap);
        return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
    }

    /* Validate everything before touching the driver, so a refused CONFIG changes nothing. */
    if (!srp_wifi_promisc_channel_ok(c.channel)) {
        return bad(s, "channel not allowed in this country (2.4 GHz 1-11, US 5 GHz channels)");
    }
    if (c.band > SRP_WIFI_PROMISC_BAND_5G) {
        return bad(s, "band 0 auto, 1 2.4, 2 5");
    }
    if (c.secondary > SRP_WIFI_PROMISC_SEC_BELOW) {
        return bad(s, "secondary 0 none, 1 above, 2 below");
    }
    uint16_t snap = c.snaplen ? c.snaplen : CONFIG_C5R_WIFI_PROMISC_SNAPLEN;
    if (snap > SRP_WIFI_PROMISC_SNAP_MAX) {
        snap = SRP_WIFI_PROMISC_SNAP_MAX;
    }
    uint16_t mask = c.filter_mask ? (uint16_t)(c.filter_mask & SRP_WIFI_PROMISC_F_ALL)
                                  : (uint16_t)SRP_WIFI_PROMISC_F_MGMT;
    bool hop = (c.flags & SRP_WIFI_PROMISC_CF_HOP) != 0;
    uint16_t dwell = c.hop_dwell_ms ? c.hop_dwell_ms : (uint16_t)SRP_WIFI_PROMISC_HOP_DEFAULT;
    if (dwell < HOP_MIN_MS) {
        dwell = HOP_MIN_MS;
    }

    /* Apply to the driver OUTSIDE the lock (these calls wait on the Wi-Fi task). Pause hopping so
     * the mode task does not set the channel from under us. Commit s_cfg only once all succeed. */
    s_applying = true;
    wifi_promiscuous_filter_t filter = {.filter_mask = mask};
    esp_err_t e = esp_wifi_set_band_mode(band_mode(c.band));
    if (e == ESP_OK) {
        e = esp_wifi_set_promiscuous_filter(&filter);
    }
    if (e == ESP_OK) {
        e = set_channel(c.channel, c.secondary);
    }
    if (e == ESP_OK && !s_capturing) {
        e = esp_wifi_set_promiscuous(true);
    }
    if (e != ESP_OK) {
        s_applying = false;
        return fail(s, "the driver would not take the capture settings");
    }

    take();
    s_cfg.channel = c.channel;
    s_cfg.secondary = c.secondary;
    s_cfg.band = c.band;
    s_cfg.filter_mask = mask;
    s_cfg.hop = hop;
    s_cfg.hop_dwell_ms = dwell;
    s_snaplen = snap;
    build_hop_list(c.band);
    s_hop_at = now_ms() + dwell;
    give();
    s_capturing = true;
    s_applying = false;

    *rsp_len = config_reply(rsp, cap);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_stats(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    NEED_MODE();
    take();
    uint8_t ch = s_cfg.channel;
    give();
    srp_wifi_promisc_stats_t st = {
        .rx_frames = __atomic_load_n(&s_stats.rx_frames, __ATOMIC_RELAXED),
        .rx_dropped = __atomic_load_n(&s_stats.rx_dropped, __ATOMIC_RELAXED),
        .filtered = 0,              /* the driver's hardware filter does the filtering */
        .channel = ch,
        .receiving = s_capturing ? 1u : 0u,
    };
    *rsp_len = srp_wifi_promisc_stats_put(rsp, cap, &st);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

/* --- the mode --- */

/* Undo whatever start() got as far as; also what stop() does. Safe to call at any stage. Quiets
 * the link first (stop capturing, stop the task without flushing its backlog) so a mode change
 * does not delay the next app. */
static void teardown(void)
{
    if (s_capturing) {
        esp_wifi_set_promiscuous(false);
        s_capturing = false;
    }
    if (s_cb_set) {
        esp_wifi_set_promiscuous_rx_cb(NULL);
        s_cb_set = false;
    }
    bool task_gone = true;
    if (s_task) {
        s_quit = true;
        task_gone = xSemaphoreTake(s_done, pdMS_TO_TICKS(STOP_WAIT_MS)) == pdTRUE;
        if (task_gone) {
            ESP_LOGI(TAG, "stopped: %u frames, %u dropped, task stack low mark %u bytes free",
                     (unsigned)s_stats.rx_frames, (unsigned)s_stats.rx_dropped,
                     (unsigned)uxTaskGetStackHighWaterMark(s_task));
        } else {
            ESP_LOGE(TAG, "the capture task did not end");
            s_wedged = true;        /* the task may still use the queue: leave it, refuse a restart */
        }
        s_task = NULL;
    }
    if (s_wifi_started) {
        esp_wifi_stop();
        s_wifi_started = false;
    }
    if (s_wifi_inited) {
        esp_wifi_deinit();
        s_wifi_inited = false;
    }
    if (task_gone) {
        take();
        QueueHandle_t dq = s_dq;
        s_dq = NULL;
        give();
        if (dq) {
            ditem_t it;
            while (xQueueReceive(dq, &it, 0) == pdTRUE) {
                free(it.buf);
            }
            vQueueDelete(dq);
        }
    }
}

static int start(svc_t *s)
{
    s_svc = s;
    if (s_wedged) {
        return fail(s, "capture task stuck; restart the C5");
    }
    if (low_heap()) {
        return fail(s, "not enough memory for Wi-Fi");
    }
    if (!s_once) {
        /* The netif layer and the default event loop cannot be undone; NVS is main.c's to start. */
        if (esp_netif_init() != ESP_OK) {
            return fail(s, "the network stack would not start");
        }
        esp_err_t e = esp_event_loop_create_default();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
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
    s_cfg.channel = 1;
    s_cfg.secondary = SRP_WIFI_PROMISC_SEC_NONE;
    s_cfg.band = SRP_WIFI_PROMISC_BAND_AUTO;
    s_cfg.filter_mask = SRP_WIFI_PROMISC_F_MGMT;
    s_cfg.hop = false;
    s_cfg.hop_dwell_ms = SRP_WIFI_PROMISC_HOP_DEFAULT;
    s_snaplen = CONFIG_C5R_WIFI_PROMISC_SNAPLEN;
    build_hop_list(SRP_WIFI_PROMISC_BAND_AUTO);
    s_capturing = false;
    s_applying = false;
    s_quit = false;
    xSemaphoreTake(s_done, 0);

    s_dq = xQueueCreate(CONFIG_C5R_WIFI_PROMISC_QUEUE, sizeof(ditem_t));
    if (!s_dq || xTaskCreate(mode_task, "c5r_wprom", TASK_STACK, NULL, TASK_PRIO, &s_task) != pdPASS) {
        s_task = NULL;
        teardown();
        return fail(s, "no memory for the capture task");
    }

    static char why_buf[64];
    const char *why = NULL;
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ic.nvs_enable = 0;              /* settings stay in RAM (WIFI_STORAGE_RAM below) */
    esp_err_t err = esp_wifi_init(&ic);
    if (err != ESP_OK) {
        snprintf(why_buf, sizeof(why_buf), "Wi-Fi driver init failed: %s", esp_err_to_name(err));
        why = why_buf;
    } else {
        s_wifi_inited = true;
    }
    /* Monitor mode: no station, 802.11d off so the AP's country cannot change our channel set. */
    if (!why && (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
                 esp_wifi_set_mode(WIFI_MODE_NULL) != ESP_OK ||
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
    /* Register the receive callback now, but do not enter promiscuous mode: capture stays off and
     * the link stays quiet until the Tab5 sends a CONFIG. */
    if (!why && esp_wifi_set_promiscuous_rx_cb(promisc_cb) != ESP_OK) {
        why = "the driver would not set up the capture";
    } else if (!why) {
        s_cb_set = true;
    }
    if (why) {
        ESP_LOGE(TAG, "start failed: %s", why);
        teardown();
        return fail(s, why);
    }
    ESP_LOGI(TAG, "ready (quiet until configured)");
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
    svc_register(s, SRP_T_WIFI_PROMISC_CONFIG, h_config);
    svc_register(s, SRP_T_WIFI_PROMISC_STATS, h_stats);
    /* SRP_T_WIFI_PROMISC_RX is event-only: no handler, so a request of that type answers UNKNOWN. */
}

const c5r_mode_t c5r_mode_wifi_promisc = {SRP_MODE_WIFI_PROMISC, SRP_CAP_WIFI_PROMISC, init, start, stop};

#endif /* CONFIG_C5R_MODE_WIFI_PROMISC */
