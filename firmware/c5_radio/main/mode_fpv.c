/*
 * FPV video mode (SRP_MODE_FPV): receive an ESP32 camera FPV air unit's video and send it on to
 * the Tab5 as JPEG frames. Message types 0x80-0x84 and their payloads: srp_msg.h and
 * sapp_radio/shared/srp_fpv.h; the air format and the receiver: sapp_radio/shared/fpv_air.h.
 *
 * Receive only. Wi-Fi runs with no interface (WIFI_MODE_NULL) in promiscuous mode on one channel,
 * so the C5 sends nothing at all: no probe requests, no acknowledgements, nothing to the air unit.
 * The channel search hops channels the same way, listening only.
 *
 * Four contexts:
 *   - the Wi-Fi task runs the promiscuous callback: it keeps only air unit frames, copies each into
 *     a free slot and queues it, and drops (counted) when no slot is free, so it never waits;
 *   - the receive task takes the slots: packet header, block reassembly and erasure decoding
 *     (fpv_rx), then the messages: video parts go through the sequencer (fpv_seq) into the send
 *     queue, the air unit's config and statistics are kept for the AIR event. It also runs the
 *     channel search;
 *   - the send task takes the send queue and calls svc_event(), one part at a time. It runs below
 *     the link task, and svc_event() holds the link only for one frame, so replies go out between
 *     queued parts;
 *   - handlers, on the link task: answer at once (a channel change is one driver call).
 *
 * The link is slower than the air, so a new frame is started only when the send queue is (nearly)
 * empty: the frames in between are dropped whole, and the Tab5 always gets the newest frame the
 * link can carry. A frame that outgrows the room left in the queue is aborted (an ABORT part).
 */
#include "sdkconfig.h"

#if CONFIG_C5R_MODE_FPV

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_err.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/ringbuf.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fpv_air.h"
#include "modes.h"
#include "srp_fpv.h"
#include "svc.h"

static const char *TAG = "c5r_fpv";

#define RX_STACK        4096
#define TX_STACK        3072
#define RX_PRIO         7           /* below the link task (10), above the send task */
#define TX_PRIO         6
#define STOP_WAIT_MS    3000
#define SLOT_BYTES      (FPV_WLAN_MAX + 8)  /* a frame, its FCS and a little spare */
#define START_MAX_QUEUED 1024u      /* start a new frame only with at most this much still queued */
#define ABORT_RESERVE   64u         /* send-queue room always kept for an ABORT part */
#define AIR_EVENT_MS    500u
#define AIR_SWITCH_MS   2000u       /* follow another air unit after this long without the current one */
#define RSSI_SHIFT      3           /* average over about 8 frames */

typedef struct {
    uint16_t len;
    int8_t rssi;
    uint8_t pad;
    uint8_t data[SLOT_BYTES];
} slot_t;

typedef struct {
    uint8_t channel;
    uint16_t air_id;
    uint16_t gs_id;
    uint16_t packets;
    int8_t rssi;
    uint8_t resolution;
} found_t;

static svc_t *s_svc;
static SemaphoreHandle_t s_mx;          /* guards s_cfg, s_air, s_scan_req; made once, kept */
static SemaphoreHandle_t s_rx_done, s_tx_done;  /* given by the tasks as they end; made once, kept */
static bool s_once;
static bool s_wedged;
/* The air unit's k when it is above what this build restores (CONFIG_C5R_FPV_K_MAX), else 0: its
 * data packets then pass through without the erasure code. */
static uint8_t s_k_over;
static volatile bool s_stop;
static bool s_wifi_inited, s_wifi_started, s_prom_on;
static bool s_rx_up, s_tx_up;

static slot_t *s_slots;
static uint8_t s_nslots;
static QueueHandle_t s_free_q, s_full_q;    /* slot indices */
static RingbufHandle_t s_txq;               /* items: u8 type, then the event payload */
static size_t s_txq_size;
static volatile uint32_t s_queued;          /* payload bytes in s_txq, not yet sent */
static void *s_rx_mem;
static fpv_rx_t s_rx;                       /* receive task only */
static fpv_seq_t s_seq;                     /* receive task only */

static srp_fpv_config_t s_cfg;              /* under s_mx */
static volatile bool s_cfg_changed;         /* channel or air unit changed: reset the receiver */
static volatile bool s_scanning;
static bool s_scan_req;                     /* under s_mx */
static srp_fpv_scan_t s_scan;               /* under s_mx */

/* the air unit followed now: receive task writes, handlers read */
static volatile uint16_t s_air_id, s_gs_id;
static volatile int16_t s_rssi_acc;         /* RSSI << RSSI_SHIFT, 0 = none yet */
static volatile uint8_t s_version_seen;
static uint32_t s_air_last_ms;              /* receive task only */
static uint32_t s_last_start_ms;            /* receive task only */

static srp_fpv_air_t s_air;                 /* under s_mx */
static bool s_air_dirty;                    /* under s_mx */
static uint32_t s_air_sent_ms;              /* receive task only */

static struct {
    uint32_t frames, bad, other_version, dropped, bytes_sent;
} s_st;

static void count(volatile uint32_t *c, uint32_t n)
{
    __atomic_fetch_add(c, n, __ATOMIC_RELAXED);
}

static uint32_t load(const volatile uint32_t *c)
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

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static int bad_req(svc_t *s, const char *why)
{
    svc_err_text(s, why);
    return SRP_ERR_BAD_PAYLOAD;
}

static int fail(svc_t *s, const char *why)
{
    svc_err_text(s, why);
    return SRP_ERR_INTERNAL;
}

/* --- the Wi-Fi task --- */
static void on_promisc(void *buf, wifi_promiscuous_pkt_type_t type)
{
    if (type != WIFI_PKT_DATA || !buf) {
        return;
    }
    const wifi_promiscuous_pkt_t *p = buf;
    unsigned len = p->rx_ctrl.sig_len;
    const uint8_t *f = p->payload;
    /* The cheap part of fpv_frame_parse(): a data frame from an air unit, long enough. */
    if (len < FPV_WLAN_HDR_LEN + FPV_PKT_HDR_LEN || f[0] != 0x08 || memcmp(f + 10, fpv_air_mac, 6) != 0) {
        return;
    }
    QueueHandle_t fq = s_free_q, uq = s_full_q;
    if (!fq || !uq) {
        return;
    }
    uint8_t i;
    if (xQueueReceive(fq, &i, 0) != pdTRUE) {
        count(&s_st.dropped, 1);
        return;
    }
    slot_t *sl = &s_slots[i];
    if (len > SLOT_BYTES) {
        len = SLOT_BYTES;
    }
    memcpy(sl->data, f, len);
    sl->len = (uint16_t)len;
    sl->rssi = (int8_t)p->rx_ctrl.rssi;
    if (xQueueSend(uq, &i, 0) != pdTRUE) {
        xQueueSend(fq, &i, 0);          /* cannot happen: both queues hold every slot */
    }
}

/* --- the send queue --- */

/* Queue one event: type, then hdr and body (either may be empty). keep: room to leave free. */
static bool queue_event(uint8_t type, const void *hdr, size_t hlen, const void *body, size_t blen, size_t keep)
{
    size_t n = 1 + hlen + blen;
    if (!s_txq || hlen + blen > SRP_MAX_PAYLOAD) {
        return false;
    }
    if (keep && xRingbufferGetCurFreeSize(s_txq) < n + keep) {
        return false;
    }
    void *item = NULL;
    if (xRingbufferSendAcquire(s_txq, &item, n, 0) != pdTRUE || !item) {
        return false;
    }
    uint8_t *o = item;
    o[0] = type;
    if (hlen) {
        memcpy(o + 1, hdr, hlen);
    }
    if (blen) {
        memcpy(o + 1 + hlen, body, blen);
    }
    count(&s_queued, (uint32_t)(hlen + blen));
    xRingbufferSendComplete(s_txq, item);
    return true;
}

static void tx_task(void *arg)
{
    (void)arg;
    while (!s_stop) {
        size_t n = 0;
        uint8_t *item = xRingbufferReceive(s_txq, &n, pdMS_TO_TICKS(50));
        if (!item) {
            continue;
        }
        if (n >= 1) {
            size_t pl = n - 1;
            if (svc_event(s_svc, item[0], item + 1, pl) == 0 && item[0] == SRP_T_FPV_FRAME &&
                pl > SRP_FPV_PART_HDR_LEN) {
                count(&s_st.bytes_sent, (uint32_t)(pl - SRP_FPV_PART_HDR_LEN));
            }
            __atomic_fetch_sub(&s_queued, (uint32_t)pl, __ATOMIC_RELAXED);
        }
        vRingbufferReturnItem(s_txq, item);
    }
    xSemaphoreGive(s_tx_done);
    vTaskDelete(NULL);
}

/* --- the receive task: messages --- */

static int8_t rssi_now(void)
{
    int16_t a = s_rssi_acc;
    return (int8_t)(a >> RSSI_SHIFT);
}

static void send_part(uint32_t frame, uint8_t part, uint8_t flags, uint8_t res, const uint8_t *data, size_t len)
{
    uint8_t hdr[SRP_FPV_PART_HDR_LEN];
    srp_fpv_part_t p = {.frame = frame, .part = part, .flags = flags, .resolution = res, .rssi = rssi_now(),
                        .len = 0, .data = NULL};
    srp_fpv_part_put(hdr, sizeof(hdr), &p);
    if (flags & SRP_FPV_P_ABORT) {
        queue_event(SRP_T_FPV_FRAME, hdr, sizeof(hdr), NULL, 0, 0);
        return;
    }
    if (!queue_event(SRP_T_FPV_FRAME, hdr, sizeof(hdr), data, len, ABORT_RESERVE)) {
        /* No room: the frame cannot be finished. Make the sequencer and the far end drop it. */
        fpv_seq_cancel(&s_seq);
        send_part(frame, part, SRP_FPV_P_ABORT, res, NULL, 0);
    }
}

static bool may_start(uint8_t flags, uint8_t max_fps)
{
    if (!(flags & SRP_FPV_F_VIDEO) || s_scanning) {
        return false;
    }
    if (load(&s_queued) > START_MAX_QUEUED) {
        return false;
    }
    if (max_fps && now_ms() - s_last_start_ms < 1000u / max_fps) {
        return false;
    }
    return true;
}

static void on_video(const fpv_a2g_t *m, bool restored)
{
    take();
    uint8_t flags = s_cfg.flags;
    uint8_t max_fps = s_cfg.max_fps;
    give();
    bool start_ok = m->part == 0 ? may_start(flags, max_fps) : false;
    for (int round = 0; round < 2; round++) {
        uint32_t af = 0;
        bool again = false;
        fpv_seq_action_t a = fpv_seq_part(&s_seq, m->frame, m->part, m->last, start_ok, &af, &again);
        if (a == FPV_SEQ_ABORT) {
            send_part(af, 0, SRP_FPV_P_ABORT, m->resolution, NULL, 0);
            if (again) {
                start_ok = may_start(flags, max_fps);
                continue;
            }
            return;
        }
        if (a == FPV_SEQ_SEND) {
            if (m->part == 0) {
                s_last_start_ms = now_ms();
            }
            uint8_t pf = (m->last ? SRP_FPV_P_LAST : 0) | (restored ? SRP_FPV_P_RESTORED : 0);
            send_part(m->frame, m->part, pf, m->resolution, m->body, m->body_len);
        }
        return;
    }
}

static void on_message(void *ctx, const uint8_t *data, size_t len, bool restored)
{
    (void)ctx;
    fpv_a2g_t m;
    fpv_a2g_result_t r = fpv_a2g_parse(data, len, &m);
    if (r == FPV_A2G_UNKNOWN) {
        return;
    }
    if (r != FPV_A2G_OK) {
        count(&s_st.bad, 1);
        return;
    }
    s_gs_id = m.gs_id;
    switch (m.type) {
    case FPV_A2G_VIDEO:
        on_video(&m, restored);
        break;
    case FPV_A2G_CONFIG: {
        fpv_air_config_t c;
        if (fpv_a2g_config_get(&m, data, &c)) {
            if (c.fec_k >= 1 && c.fec_k <= s_rx.k_max) {
                fpv_rx_set_k(&s_rx, c.fec_k);
                s_k_over = 0;
            } else if (c.fec_k > s_rx.k_max) {
                if (s_k_over != c.fec_k) {
                    ESP_LOGW(TAG, "air unit k=%u is above this build's %u: no restoring", (unsigned)c.fec_k,
                             (unsigned)s_rx.k_max);
                }
                s_k_over = c.fec_k;     /* taking its packets 8+ as parity would restore garbage */
            }
            take();
            bool changed = !(s_air.flags & SRP_FPV_AIR_HAS_CONFIG) || s_air.resolution != c.resolution ||
                           s_air.fps_limit != c.fps_limit || s_air.quality != c.quality ||
                           s_air.wifi_channel != c.wifi_channel || s_air.wifi_rate != c.wifi_rate ||
                           s_air.fec_k != c.fec_k || s_air.fec_n != c.fec_n || s_air.wifi_power != c.wifi_power;
            s_air.flags |= SRP_FPV_AIR_HAS_CONFIG;
            s_air.resolution = c.resolution;
            s_air.fps_limit = c.fps_limit;
            s_air.quality = c.quality;
            s_air.wifi_power = c.wifi_power;
            s_air.wifi_rate = c.wifi_rate;
            s_air.wifi_channel = c.wifi_channel;
            s_air.fec_k = c.fec_k;
            s_air.fec_n = c.fec_n;
            s_air_dirty |= changed;
            give();
        }
        break;
    }
    case FPV_A2G_OSD:
        if (m.size >= FPV_A2G_STATS_OFF + FPV_AIRSTATS_LEN) {
            take();
            if (memcmp(s_air.stats, data + FPV_A2G_STATS_OFF, FPV_AIRSTATS_LEN) != 0 ||
                !(s_air.flags & SRP_FPV_AIR_HAS_STATS)) {
                memcpy(s_air.stats, data + FPV_A2G_STATS_OFF, FPV_AIRSTATS_LEN);
                s_air.flags |= SRP_FPV_AIR_HAS_STATS;
                s_air_dirty = true;
            }
            give();
        }
        break;
    default:
        break;      /* telemetry: the flight controller's serial stream, not used here */
    }
}

static void maybe_send_air(void)
{
    uint32_t t = now_ms();
    if (t - s_air_sent_ms < AIR_EVENT_MS) {
        return;
    }
    take();
    bool want = s_air_dirty && (s_cfg.flags & SRP_FPV_F_AIR);
    srp_fpv_air_t a = s_air;
    give();
    if (!want) {
        return;
    }
    a.air_id = s_air_id;
    a.gs_id = s_gs_id;
    a.version = s_version_seen;
    uint8_t buf[SRP_FPV_AIR_LEN];
    size_t n = srp_fpv_air_put(buf, sizeof(buf), &a);
    if (n && queue_event(SRP_T_FPV_AIR, buf, n, NULL, 0, ABORT_RESERVE)) {
        take();
        s_air_dirty = false;
        give();
        s_air_sent_ms = t;
    }
}

static void note_rssi(int8_t rssi)
{
    int16_t a = s_rssi_acc;
    if (a == 0) {
        a = (int16_t)(rssi * (1 << RSSI_SHIFT));
    } else {
        a = (int16_t)(a + rssi - (a >> RSSI_SHIFT));
    }
    s_rssi_acc = a ? a : -1;
}

/* Forget the current air unit's state (a channel change or another air unit). */
static void reset_receiver(void)
{
    fpv_rx_reset(&s_rx);
    s_k_over = 0;
    if (s_seq.sending) {
        send_part(s_seq.frame, 0, SRP_FPV_P_ABORT, 0, NULL, 0);
    }
    fpv_seq_restart(&s_seq);
    s_rssi_acc = 0;
    take();
    memset(&s_air, 0, sizeof(s_air));
    s_air_dirty = false;
    give();
}

static void take_frame(const slot_t *sl)
{
    fpv_pkt_hdr_t h;
    const uint8_t *data;
    fpv_frame_result_t r = fpv_frame_parse(sl->data, sl->len, &h, &data);
    if (r == FPV_FRAME_NOT_AIR) {
        return;
    }
    count(&s_st.frames, 1);
    if (r == FPV_FRAME_VERSION) {
        s_version_seen = h.version;
        count(&s_st.other_version, 1);
        return;
    }
    if (r != FPV_FRAME_OK) {
        count(&s_st.bad, 1);
        return;
    }
    s_version_seen = h.version;
    take();
    bool lock = s_cfg.flags & SRP_FPV_F_LOCK;
    uint16_t want = s_cfg.air_id;
    give();
    uint32_t t = now_ms();
    if (lock && want && h.from_id != want) {
        return;
    }
    if (s_air_id != h.from_id) {
        bool first = s_air_id == 0;
        if (!first && (lock || t - s_air_last_ms < AIR_SWITCH_MS)) {
            return;                     /* another air unit on the channel: keep the one we have */
        }
        reset_receiver();
        s_air_id = h.from_id;
        if (lock && !want) {
            take();
            s_cfg.air_id = h.from_id;   /* locked to the first heard */
            give();
        }
    }
    s_air_last_ms = t;
    note_rssi(sl->rssi);
    if (s_k_over) {
        if (h.index < s_k_over) {
            on_message(NULL, data, h.size, false);     /* a data packet as it came; parity is dropped */
        }
        return;
    }
    fpv_rx_feed(&s_rx, &h, data);
}

/* --- the receive task: channel search --- */

static uint8_t current_channel(void)
{
    take();
    uint8_t c = s_cfg.channel;
    give();
    return c;
}

static void scan_note(found_t *f, size_t *nf, uint8_t ch, const slot_t *sl)
{
    fpv_pkt_hdr_t h;
    const uint8_t *data;
    if (fpv_frame_parse(sl->data, sl->len, &h, &data) != FPV_FRAME_OK) {
        return;
    }
    found_t *e = NULL;
    for (size_t i = 0; i < *nf; i++) {
        if (f[i].channel == ch && f[i].air_id == h.from_id) {
            e = &f[i];
            break;
        }
    }
    if (!e) {
        if (*nf >= SRP_FPV_FOUND_MAX) {
            return;
        }
        e = &f[(*nf)++];
        memset(e, 0, sizeof(*e));
        e->channel = ch;
        e->air_id = h.from_id;
        e->rssi = -127;
        e->resolution = 0xFF;
    }
    if (e->packets < 0xFFFF) {
        e->packets++;
    }
    if (sl->rssi > e->rssi) {
        e->rssi = sl->rssi;
    }
    /* Data packets hold whole messages: read the owner and the resolution from them. */
    fpv_a2g_t m;
    if (h.index < FPV_FEC_K_DEFAULT && fpv_a2g_parse(data, h.size, &m) == FPV_A2G_OK) {
        e->gs_id = m.gs_id;
        if (m.type == FPV_A2G_VIDEO) {
            e->resolution = m.resolution;
        }
    }
}

static void run_scan(void)
{
    take();
    srp_fpv_scan_t sc = s_scan;
    s_scan_req = false;
    give();
    uint8_t chans[64];
    size_t nch = srp_fpv_scan_channels(sc.bands, chans, sizeof(chans));
    found_t *f = calloc(SRP_FPV_FOUND_MAX, sizeof(found_t));
    size_t nf = 0;
    if (f) {
        for (size_t c = 0; c < nch && !s_stop; c++) {
            if (esp_wifi_set_channel(chans[c], WIFI_SECOND_CHAN_NONE) != ESP_OK) {
                continue;
            }
            /* Frames queued before the switch belong to the old channel. */
            uint8_t i;
            while (xQueueReceive(s_full_q, &i, 0) == pdTRUE) {
                xQueueSend(s_free_q, &i, 0);
            }
            uint32_t until = now_ms() + sc.dwell_ms;
            while (!s_stop && (int32_t)(until - now_ms()) > 0) {
                if (xQueueReceive(s_full_q, &i, pdMS_TO_TICKS(10)) == pdTRUE) {
                    scan_note(f, &nf, chans[c], &s_slots[i]);
                    xQueueSend(s_free_q, &i, 0);
                }
            }
        }
        /* Strongest first. */
        for (size_t a = 1; a < nf; a++) {
            for (size_t b = a; b > 0 && f[b].rssi > f[b - 1].rssi; b--) {
                found_t t = f[b];
                f[b] = f[b - 1];
                f[b - 1] = t;
            }
        }
    }
    srp_fpv_found_t out[SRP_FPV_FOUND_MAX];
    for (size_t i = 0; i < nf; i++) {
        out[i] = (srp_fpv_found_t){.channel = f[i].channel, .air_id = f[i].air_id, .gs_id = f[i].gs_id,
                                   .packets = f[i].packets, .rssi = f[i].rssi, .resolution = f[i].resolution};
    }
    free(f);
    uint8_t buf[1 + SRP_FPV_FOUND_MAX * SRP_FPV_FOUND_LEN];
    size_t n = srp_fpv_found_put(buf, sizeof(buf), out, nf);
    esp_wifi_set_channel(current_channel(), WIFI_SECOND_CHAN_NONE);
    uint8_t i;
    while (xQueueReceive(s_full_q, &i, 0) == pdTRUE) {
        xQueueSend(s_free_q, &i, 0);
    }
    s_air_id = 0;
    reset_receiver();
    for (int tries = 0; n && tries < 100 && !s_stop; tries++) {
        if (queue_event(SRP_T_FPV_SCAN, buf, n, NULL, 0, 0)) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_scanning = false;
}

static void rx_task(void *arg)
{
    (void)arg;
    while (!s_stop) {
        take();
        bool scan = s_scan_req;
        give();
        if (scan) {
            run_scan();
            continue;
        }
        if (s_cfg_changed) {
            s_cfg_changed = false;
            uint8_t i;
            while (xQueueReceive(s_full_q, &i, 0) == pdTRUE) {
                xQueueSend(s_free_q, &i, 0);
            }
            s_air_id = 0;
            reset_receiver();
        }
        uint8_t i;
        if (xQueueReceive(s_full_q, &i, pdMS_TO_TICKS(20)) == pdTRUE) {
            take_frame(&s_slots[i]);
            xQueueSend(s_free_q, &i, 0);
        }
        maybe_send_air();
    }
    xSemaphoreGive(s_rx_done);
    vTaskDelete(NULL);
}

/* --- handlers, on the link task --- */

static int h_config(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (!c5r_mode_running(SRP_MODE_FPV)) {
        return SRP_ERR_MODE;
    }
    srp_fpv_config_t c;
    if (!srp_fpv_config_get(req->payload, req->len, &c)) {
        return bad_req(s, "config: channel, flags 0-7, air ID, max fps");
    }
    if (!srp_fpv_channel_ok(c.channel)) {
        return bad_req(s, "no such channel");
    }
    if (s_scanning) {
        svc_err_text(s, "a channel search is running");
        return SRP_ERR_BUSY;
    }
    take();
    srp_fpv_config_t old = s_cfg;
    give();
    if (c.channel != old.channel) {
        esp_err_t e = esp_wifi_set_channel(c.channel, WIFI_SECOND_CHAN_NONE);
        if (e != ESP_OK) {
            char why[48];
            snprintf(why, sizeof(why), "driver refused channel: %.20s", esp_err_to_name(e));
            return bad_req(s, why);
        }
    }
    bool lock_changed = (c.flags & SRP_FPV_F_LOCK) != (old.flags & SRP_FPV_F_LOCK) || c.air_id != old.air_id;
    take();
    if ((c.flags & SRP_FPV_F_LOCK) && c.air_id == 0 && !lock_changed) {
        c.air_id = old.air_id;          /* keep the air unit already locked to */
    }
    s_cfg = c;
    if (c.channel != old.channel || (lock_changed && c.air_id && c.air_id != s_air_id)) {
        s_cfg_changed = true;
    }
    if ((c.flags & SRP_FPV_F_AIR) && !(old.flags & SRP_FPV_F_AIR)) {
        s_air_dirty = true;             /* send what is known at once */
    }
    srp_fpv_config_t applied = s_cfg;
    give();
    *rsp_len = srp_fpv_config_put(rsp, cap, &applied);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_stat(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    (void)req;
    if (!c5r_mode_running(SRP_MODE_FPV)) {
        return SRP_ERR_MODE;
    }
    take();
    srp_fpv_config_t c = s_cfg;
    give();
    /* fpv_rx and fpv_seq counters are written by the receive task; 32-bit reads are whole. */
    srp_fpv_stat_t st = {
        .frames = load(&s_st.frames),
        .bad = load(&s_st.bad),
        .other_version = load(&s_st.other_version),
        .dropped = load(&s_st.dropped),
        .blocks_ok = s_rx.st.blocks_ok,
        .blocks_fec = s_rx.st.blocks_fec,
        .blocks_lost = s_rx.st.blocks_lost,
        .vframes_seen = s_seq.st.seen,
        .vframes_sent = s_seq.st.sent,
        .vframes_skipped = s_seq.st.skipped,
        .vframes_broken = s_seq.st.broken,
        .bytes_sent = load(&s_st.bytes_sent),
        .air_id = s_air_id,
        .gs_id = s_gs_id,
        .rssi = s_rssi_acc ? rssi_now() : 0,
        .channel = c.channel,
        .version_seen = s_version_seen,
        .fec_k = s_k_over ? 0 : s_rx.k,
        .scanning = s_scanning,
        .flags = c.flags,
        .queue_kb = (uint16_t)(s_txq_size / 1024),
    };
    *rsp_len = srp_fpv_stat_put(rsp, cap, &st);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_scan(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (!c5r_mode_running(SRP_MODE_FPV)) {
        return SRP_ERR_MODE;
    }
    srp_fpv_scan_t sc;
    if (!srp_fpv_scan_get(req->payload, req->len, &sc)) {
        return bad_req(s, "scan: bands 1-3, dwell 50-2000 ms");
    }
    if (s_scanning) {
        svc_err_text(s, "a channel search is running");
        return SRP_ERR_BUSY;
    }
    uint8_t chans[64];
    size_t n = srp_fpv_scan_channels(sc.bands, chans, sizeof(chans));
    if (cap < 1) {
        return SRP_ERR_INTERNAL;
    }
    take();
    s_scan = sc;
    s_scan_req = true;
    give();
    s_scanning = true;
    rsp[0] = (uint8_t)n;
    *rsp_len = 1;
    return SRP_OK;
}

/* --- lifecycle --- */

static void free_all(void)
{
    if (s_free_q) {
        vQueueDelete(s_free_q);
        s_free_q = NULL;
    }
    if (s_full_q) {
        vQueueDelete(s_full_q);
        s_full_q = NULL;
    }
    if (s_txq) {
        vRingbufferDelete(s_txq);
        s_txq = NULL;
    }
    free(s_slots);
    s_slots = NULL;
    free(s_rx_mem);
    s_rx_mem = NULL;
    s_txq_size = 0;
}

/* Undo whatever start() got as far as; also what stop() does. Safe at any stage. The tasks end
 * first: during a channel search the receive task sets channels, which must not overlap
 * esp_wifi_stop()/deinit(). The promiscuous callback only touches the queues, which live until
 * free_all(). */
static void teardown(void)
{
    s_stop = true;
    bool gone = true;
    if (s_rx_up) {
        gone &= xSemaphoreTake(s_rx_done, pdMS_TO_TICKS(STOP_WAIT_MS)) == pdTRUE;
        s_rx_up = false;
    }
    if (s_tx_up) {
        gone &= xSemaphoreTake(s_tx_done, pdMS_TO_TICKS(STOP_WAIT_MS)) == pdTRUE;
        s_tx_up = false;
    }
    if (s_prom_on) {
        esp_wifi_set_promiscuous(false);
        esp_wifi_set_promiscuous_rx_cb(NULL);
        s_prom_on = false;
    }
    if (s_wifi_started) {
        esp_wifi_stop();
        s_wifi_started = false;
    }
    if (s_wifi_inited) {
        esp_wifi_deinit();
        s_wifi_inited = false;
    }
    if (gone) {
        free_all();
    } else {
        ESP_LOGE(TAG, "FPV task did not end");
        s_wedged = true;
    }
    s_scanning = false;
    s_queued = 0;
}

#if CONFIG_C5R_FPV_FAIL_STAGE
/* Debug only (off unless CONFIG_C5R_FPV_FAIL_STAGE is set): fail the start after stage n, to
 * exercise the unwind from there. */
#define FORCE_FAIL(n) \
    do { \
        if (!why && CONFIG_C5R_FPV_FAIL_STAGE == (n)) { \
            why = "forced failure (C5R_FPV_FAIL_STAGE)"; \
        } \
    } while (0)
#else
#define FORCE_FAIL(n) ((void)0)
#endif

/* The send queue's size in KB for stat; 0 when the mode is not running (free_all() clears it). */
uint16_t c5r_fpv_queue_kb(void)
{
    return (uint16_t)(s_txq_size / 1024);
}

static int start(svc_t *s)
{
    s_svc = s;
    if (s_wedged) {
        return fail(s, "FPV task stuck; restart the C5");
    }
    if (!s_once) {
        /* The netif layer and the default event loop cannot be undone; another Wi-Fi mode may
         * have made them already. */
        if (esp_netif_init() != ESP_OK) {
            return fail(s, "the network stack would not start");
        }
        esp_err_t e = esp_event_loop_create_default();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
            return fail(s, "the event loop would not start");
        }
        /* Each is made only if a failed earlier try has not made it already, so a retry does not
         * leak the ones that worked. */
        if (!s_mx) {
            s_mx = xSemaphoreCreateMutex();
        }
        if (!s_rx_done) {
            s_rx_done = xSemaphoreCreateBinary();
        }
        if (!s_tx_done) {
            s_tx_done = xSemaphoreCreateBinary();
        }
        if (!s_mx || !s_rx_done || !s_tx_done) {
            return fail(s, "no memory");
        }
        s_once = true;
    }

    memset(&s_st, 0, sizeof(s_st));
    memset(&s_air, 0, sizeof(s_air));
    s_air_dirty = false;
    s_cfg = (srp_fpv_config_t){.channel = SRP_FPV_CHANNEL_DEFAULT, .flags = SRP_FPV_F_AIR};
    s_cfg_changed = false;
    s_scan_req = false;
    s_scanning = false;
    s_air_id = 0;
    s_gs_id = 0;
    s_rssi_acc = 0;
    s_version_seen = 0;
    s_air_last_ms = 0;
    s_last_start_ms = 0;
    s_air_sent_ms = 0;
    s_queued = 0;
    s_stop = false;
    s_k_over = 0;
    const uint32_t heap_before = (uint32_t)esp_get_free_heap_size();
    xSemaphoreTake(s_rx_done, 0);
    xSemaphoreTake(s_tx_done, 0);
    fpv_seq_init(&s_seq);

    /* Memory first, while the heap is whole: slots, block storage, then as much send queue as
     * fits up to the configured size (the Wi-Fi driver needs what is left). */
    char why_buf[64];
    const char *why = NULL;
    s_nslots = CONFIG_C5R_FPV_RX_SLOTS;
    s_slots = calloc(s_nslots, sizeof(slot_t));
    s_rx_mem = calloc(1, fpv_rx_mem_size(CONFIG_C5R_FPV_K_MAX));
    s_free_q = xQueueCreate(s_nslots, sizeof(uint8_t));
    s_full_q = xQueueCreate(s_nslots, sizeof(uint8_t));
    if (!s_slots || !s_rx_mem || !s_free_q || !s_full_q ||
        !fpv_rx_init(&s_rx, CONFIG_C5R_FPV_K_MAX, s_rx_mem, on_message, NULL)) {
        why = "no memory for the receive buffers";
    }
    for (uint8_t i = 0; !why && i < s_nslots; i++) {
        xQueueSend(s_free_q, &i, 0);
    }
    for (size_t kb = CONFIG_C5R_FPV_TXBUF_KB; !why && kb >= 8; kb = fpv_txq_next_kb(kb)) {
        s_txq = xRingbufferCreate(kb * 1024, RINGBUF_TYPE_NOSPLIT);
        if (s_txq) {
            s_txq_size = kb * 1024;
            break;
        }
    }
    if (!why && !s_txq) {
        why = "no memory for the send queue";
    }
    FORCE_FAIL(1);
    if (!why && xTaskCreate(tx_task, "c5r_fpvtx", TX_STACK, NULL, TX_PRIO, NULL) == pdPASS) {
        s_tx_up = true;
    } else if (!why) {
        why = "no memory for the send task";
    }
    if (!why && xTaskCreate(rx_task, "c5r_fpvrx", RX_STACK, NULL, RX_PRIO, NULL) == pdPASS) {
        s_rx_up = true;
    } else if (!why) {
        why = "no memory for the receive task";
    }
    FORCE_FAIL(2);

    /* Wi-Fi with no interface: nothing to transmit, ever. Country US keeps the driver's channel
     * list to North America (it adds nothing to receiving). */
    if (!why) {
        wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
        ic.nvs_enable = 0;
        esp_err_t err = esp_wifi_init(&ic);
        if (err != ESP_OK) {
            snprintf(why_buf, sizeof(why_buf), "Wi-Fi driver init failed: %.24s", esp_err_to_name(err));
            why = why_buf;
        } else {
            s_wifi_inited = true;
        }
    }
    FORCE_FAIL(3);
    if (!why && (esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_NULL) != ESP_OK ||
                 esp_wifi_set_country_code("US", false) != ESP_OK)) {
        why = "the Wi-Fi driver refused its settings";
    }
    if (!why) {
        esp_err_t err = esp_wifi_start();
        if (err != ESP_OK) {
            snprintf(why_buf, sizeof(why_buf), "Wi-Fi driver start failed: %.24s", esp_err_to_name(err));
            why = why_buf;
        } else {
            s_wifi_started = true;
        }
    }
    FORCE_FAIL(4);
#if CONFIG_SOC_WIFI_SUPPORT_5G
    if (!why) {
        esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    }
#endif
    if (!why) {
        wifi_promiscuous_filter_t pf = {.filter_mask = WIFI_PROMIS_FILTER_MASK_DATA};
        if (esp_wifi_set_promiscuous_filter(&pf) != ESP_OK || esp_wifi_set_promiscuous_rx_cb(on_promisc) != ESP_OK ||
            esp_wifi_set_promiscuous(true) != ESP_OK) {
            why = "promiscuous receive refused";
        } else {
            s_prom_on = true;
        }
    }
    FORCE_FAIL(5);
    if (!why && esp_wifi_set_channel(SRP_FPV_CHANNEL_DEFAULT, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
        why = "the Wi-Fi driver would not take the channel";
    }
    if (why) {
        ESP_LOGE(TAG, "start failed: %s", why);
        teardown();
        /* Nothing start() took is held now, so the heap is back to heap_before except what the
         * netif layer, event loop and Wi-Fi driver keep once made. A figure that falls on every
         * failed start is a leak: see the device check in the PR that added this line. */
        ESP_LOGE(TAG, "after the failed start: heap %u, before it %u", (unsigned)esp_get_free_heap_size(),
                 (unsigned)heap_before);
        return fail(s, why);
    }
    ESP_LOGI(TAG, "FPV receive on channel %u, send queue %u KB, %u slots, heap %u", (unsigned)SRP_FPV_CHANNEL_DEFAULT,
             (unsigned)(s_txq_size / 1024), (unsigned)s_nslots, (unsigned)esp_get_free_heap_size());
    return SRP_OK;
}

static void stop(svc_t *s)
{
    (void)s;
    teardown();
    ESP_LOGI(TAG, "FPV receive off");
}

static void init(svc_t *s)
{
    s_svc = s;
    svc_register(s, SRP_T_FPV_CONFIG, h_config);
    svc_register(s, SRP_T_FPV_STAT, h_stat);
    svc_register(s, SRP_T_FPV_SCAN, h_scan);
    /* SRP_T_FPV_FRAME and SRP_T_FPV_AIR are events only: a request of those types is SRP_ERR_UNKNOWN. */
}

const c5r_mode_t c5r_mode_fpv = {SRP_MODE_FPV, SRP_CAP_FPV, init, start, stop};

#endif /* CONFIG_C5R_MODE_FPV */
