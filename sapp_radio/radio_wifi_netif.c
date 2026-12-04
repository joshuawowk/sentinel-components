/*
 * The C5's Wi-Fi bridge as an esp_netif (sapp_radio_wifi_netif.h).
 *
 * Tasks and contexts:
 *   tcpip   tx(): copies the frame into a free slot and queues it; never waits (no slot: drop)
 *   c5net   sends queued frames with radio_wifi_send(), brings the interface up and down, and
 *           checks the C5's state every POLL_MS while up (a restarted C5, or one moved to another
 *           mode, sends no state event)
 *   link    (sapp_radio's task, via radio_wifi.c) the state hook copies the state and wakes c5net;
 *           the data hook copies the frame into a new buffer and gives it to lwIP, which queues it
 *   event   the got-IP and lost-IP handlers
 * Nothing that lwIP's thread can wait for takes the radio link, so the two never wait on each
 * other.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "sapp_radio.h"
#include "sapp_radio_wifi.h"
#include "sapp_radio_wifi_netif.h"
#include "radio_wifi_priv.h"

static const char *TAG = "c5net";

#define TX_SLOTS     32         /* about 48 KB of PSRAM: a TCP window's worth at the link's rate */
#define POLL_MS      3000
#define BUSY_TRIES   3          /* SRP_ERR_BUSY: the C5's own queue is full for a moment */
#define BUSY_WAIT    (pdMS_TO_TICKS(2) ? pdMS_TO_TICKS(2) : 1)
#define FAILS_DOWN   5          /* sends in a row that found no link or no Wi-Fi mode */
#define POLLS_DOWN   2          /* state checks in a row that got no answer */
#define DEFAULT_PRIO 90

enum { EV_TX = 1, EV_STATE = 2 };

typedef struct {
    uint16_t len;
    uint8_t data[SRP_WIFI_ETH_MAX];
} slot_t;

static esp_netif_t *s_netif;
static esp_netif_driver_base_t s_base;
static radio_wifi_netif_cfg_t s_cfg;
static TaskHandle_t s_task;
static QueueHandle_t s_free, s_ready;   /* slot indexes */
static slot_t *s_slots;

static atomic_bool s_started;
static atomic_bool s_want;              /* the C5's latest state: connected in bridge mode */
static atomic_bool s_pass;              /* frames may flow (the interface is connected) */
static atomic_bool s_up;                /* has an IPv4 address */
static bool s_linked, s_netif_started;  /* c5net only */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static srp_wifi_status_t s_st;          /* under s_mux */
static bool s_have_st;

static atomic_uint s_tx, s_tx_drops, s_tx_errors, s_rx, s_rx_drops;

static bool bridged(const srp_wifi_status_t *st)
{
    return st->state == SRP_WIFI_ST_CONNECTED && (st->flags & SRP_WIFI_STF_BRIDGE);
}

static void keep_state(const srp_wifi_status_t *st)
{
    taskENTER_CRITICAL(&s_mux);
    s_st = *st;
    s_have_st = true;
    taskEXIT_CRITICAL(&s_mux);
    atomic_store(&s_want, bridged(st));
}

/* ------------------------------------------------------------ hooks from radio_wifi.c */

void radio_wifi_netif_on_state(const srp_wifi_status_t *st)
{
    if (!atomic_load(&s_started)) {
        return;
    }
    keep_state(st);
    xTaskNotify(s_task, EV_STATE, eSetBits);
}

void radio_wifi_netif_on_data(const uint8_t *frame, size_t len)
{
    if (!atomic_load(&s_started) || !atomic_load(&s_pass)) {
        return;
    }
    /* PSRAM first: internal RAM is scarce. lwIP frees it through rx_free(). */
    void *p = heap_caps_malloc_prefer(len, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
    if (!p) {
        atomic_fetch_add(&s_rx_drops, 1);
        return;
    }
    memcpy(p, frame, len);
    /* Takes the buffer, also on error; queues it for lwIP's thread without waiting. */
    if (esp_netif_receive(s_netif, p, len, NULL) == ESP_OK) {
        atomic_fetch_add(&s_rx, 1);
    } else {
        atomic_fetch_add(&s_rx_drops, 1);
    }
}

/* ------------------------------------------------------------ netif glue */

static void rx_free(void *h, void *buffer)
{
    (void)h;
    heap_caps_free(buffer);
}

static esp_err_t tx(void *h, void *buffer, size_t len)
{
    (void)h;
    uint8_t i;
    if (!atomic_load(&s_pass) || len < SRP_WIFI_ETH_MIN || len > SRP_WIFI_ETH_MAX) {
        atomic_fetch_add(&s_tx_drops, 1);
        return ESP_FAIL;
    }
    if (xQueueReceive(s_free, &i, 0) != pdTRUE) {
        atomic_fetch_add(&s_tx_drops, 1);
        return ESP_ERR_NO_MEM;
    }
    memcpy(s_slots[i].data, buffer, len);
    s_slots[i].len = (uint16_t)len;
    xQueueSend(s_ready, &i, 0);             /* room for every slot: never fails */
    xTaskNotify(s_task, EV_TX, eSetBits);
    return ESP_OK;
}

static esp_err_t post_attach(esp_netif_t *netif, void *args)
{
    esp_netif_driver_base_t *base = args;
    base->netif = netif;
    const esp_netif_driver_ifconfig_t ifc = {
        .handle = base,
        .transmit = tx,
        .driver_free_rx_buffer = rx_free,
    };
    return esp_netif_set_driver_config(netif, &ifc);
}

static void tell(bool up)
{
    if (atomic_exchange(&s_up, up) != up && s_cfg.on_change) {
        s_cfg.on_change(s_cfg.ctx, up);
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    const ip_event_got_ip_t *e = data;
    if (!e || e->esp_netif != s_netif) {
        return;
    }
    if (id == IP_EVENT_ETH_GOT_IP && atomic_load(&s_pass)) {
        ESP_LOGI(TAG, "address " IPSTR, IP2STR(&e->ip_info.ip));
        tell(true);
    } else if (id == IP_EVENT_ETH_LOST_IP) {
        tell(false);
    }
}

/* ------------------------------------------------------------ c5net task */

static void drop_queued(void)
{
    uint8_t i;
    while (xQueueReceive(s_ready, &i, 0) == pdTRUE) {
        xQueueSend(s_free, &i, 0);
        atomic_fetch_add(&s_tx_drops, 1);
    }
}

static void link_set(bool want)
{
    if (want == s_linked) {
        return;
    }
    s_linked = want;
    if (want) {
        uint8_t mac[6];
        taskENTER_CRITICAL(&s_mux);
        memcpy(mac, s_st.mac, sizeof(mac));
        taskEXIT_CRITICAL(&s_mux);
        /* The network knows the C5's station MAC; frames from this interface must carry it. */
        esp_netif_set_mac(s_netif, mac);
        if (!s_netif_started) {
            esp_netif_action_start(s_netif, NULL, 0, NULL);
            s_netif_started = true;
        }
        atomic_store(&s_pass, true);
        esp_netif_action_connected(s_netif, NULL, 0, NULL);
        ESP_LOGI(TAG, "bridge up, MAC %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        atomic_store(&s_pass, false);
        drop_queued();
        esp_netif_action_disconnected(s_netif, NULL, 0, NULL);
        ESP_LOGI(TAG, "bridge down");
        tell(false);            /* now, not after esp_netif's two-minute lost-IP timer */
    }
}

static int send_slot(const slot_t *s)
{
    int rc = SRP_ERR_BUSY;
    for (int t = 0; t < BUSY_TRIES && rc == SRP_ERR_BUSY; t++) {
        if (t) {
            vTaskDelay(BUSY_WAIT);
        }
        rc = radio_wifi_send(s->data, s->len);
    }
    return rc;
}

/* A restarted C5, one moved to another mode, or a dropped link sends no state event. */
static void poll_state(int *misses)
{
    srp_wifi_status_t st;
    int rc = radio_wifi_state(&st);
    if (rc == SRP_OK) {
        *misses = 0;
        keep_state(&st);
        link_set(bridged(&st));
    } else if (rc == SRP_ERR_MODE || ++*misses >= POLLS_DOWN) {
        *misses = 0;
        atomic_store(&s_want, false);
        link_set(false);
    }
}

static void task(void *arg)
{
    (void)arg;
    int fails = 0, misses = 0;
    /* The C5 may already be bridged (the app restarted, the C5 kept its network): no state event
     * will come, so ask once before waiting. */
    poll_state(&misses);
    int64_t next_poll = esp_timer_get_time() + (int64_t)POLL_MS * 1000;
    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, UINT32_MAX, &bits, s_linked ? pdMS_TO_TICKS(POLL_MS) : portMAX_DELAY);
        if (bits & EV_STATE) {
            link_set(atomic_load(&s_want));
        }
        uint8_t i;
        while (s_linked && xQueueReceive(s_ready, &i, 0) == pdTRUE) {
            int rc = send_slot(&s_slots[i]);
            xQueueSend(s_free, &i, 0);
            if (rc == SRP_OK) {
                atomic_fetch_add(&s_tx, 1);
                fails = 0;
                continue;
            }
            atomic_fetch_add(&s_tx_errors, 1);
            if ((rc == SRP_ERR_MODE || rc < 0) && ++fails >= FAILS_DOWN) {
                fails = 0;
                atomic_store(&s_want, false);
                link_set(false);
            }
        }
        if (!s_linked) {
            drop_queued();
            continue;
        }
        int64_t now = esp_timer_get_time();
        if (now >= next_poll) {
            next_poll = now + (int64_t)POLL_MS * 1000;
            poll_state(&misses);
        }
    }
}

/* ------------------------------------------------------------ API */

esp_err_t radio_wifi_netif_start(const radio_wifi_netif_cfg_t *cfg)
{
    if (atomic_load(&s_started)) {
        return ESP_OK;
    }
    if (cfg) {
        s_cfg = *cfg;
    }
    s_slots = heap_caps_calloc(TX_SLOTS, sizeof(slot_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_free = xQueueCreate(TX_SLOTS, sizeof(uint8_t));
    s_ready = xQueueCreate(TX_SLOTS, sizeof(uint8_t));
    if (!s_slots || !s_free || !s_ready) {
        return ESP_ERR_NO_MEM;
    }
    for (uint8_t i = 0; i < TX_SLOTS; i++) {
        xQueueSend(s_free, &i, 0);
    }

    esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_ETH();
    base.if_key = "C5_WIFI";
    base.if_desc = "c5-wifi";
    base.route_prio = s_cfg.route_prio > 0 ? s_cfg.route_prio : DEFAULT_PRIO;
    esp_netif_config_t nc = {.base = &base, .driver = NULL, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH};
    s_netif = esp_netif_new(&nc);
    if (!s_netif) {
        return ESP_ERR_NO_MEM;
    }
    s_base.post_attach = post_attach;
    esp_err_t e = esp_netif_attach(s_netif, &s_base);
    if (e != ESP_OK) {
        return e;
    }
    if (s_cfg.hostname) {
        esp_netif_set_hostname(s_netif, s_cfg.hostname);
    }
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_ip, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, on_ip, NULL);
    if (xTaskCreate(task, "c5net", 4096, NULL, 12, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    atomic_store(&s_started, true);
    ESP_LOGI(TAG, "C5 Wi-Fi interface ready, route priority %d", base.route_prio);
    return ESP_OK;
}

esp_netif_t *radio_wifi_netif(void)
{
    return s_netif;
}

bool radio_wifi_netif_up(void)
{
    return atomic_load(&s_up);
}

void radio_wifi_netif_ip(char out[16])
{
    esp_netif_ip_info_t i;
    out[0] = 0;
    if (atomic_load(&s_up) && esp_netif_get_ip_info(s_netif, &i) == ESP_OK && i.ip.addr) {
        snprintf(out, 16, IPSTR, IP2STR(&i.ip));
    }
}

void radio_wifi_netif_get_stats(radio_wifi_netif_stats_t *out)
{
    out->up = atomic_load(&s_up);
    out->linked = atomic_load(&s_pass);
    out->tx_frames = atomic_load(&s_tx);
    out->tx_drops = atomic_load(&s_tx_drops);
    out->tx_errors = atomic_load(&s_tx_errors);
    out->rx_frames = atomic_load(&s_rx);
    out->rx_drops = atomic_load(&s_rx_drops);
}

void radio_wifi_netif_status(void *ctx, char *out, size_t len)
{
    (void)ctx;
    srp_wifi_status_t st;
    bool have;
    taskENTER_CRITICAL(&s_mux);
    st = s_st;
    have = s_have_st;
    taskEXIT_CRITICAL(&s_mux);
    if (!len) {
        return;
    }
    if (!have) {
        snprintf(out, len, "no state from the C5 yet");
        return;
    }
    if (!bridged(&st)) {
        static const char *const names[] = {"idle", "connecting", "connected", "connected (local mode)", "disconnected"};
        snprintf(out, len, "%s%s", st.state < 5 ? names[st.state] : "?",
                 (st.state == SRP_WIFI_ST_CONNECTED || st.state == SRP_WIFI_ST_GOT_IP) ? ", not bridged" : "");
        return;
    }
    char ssid[SRP_WIFI_SSID_MAX + 1];
    size_t n = st.ssid_len < SRP_WIFI_SSID_MAX ? st.ssid_len : SRP_WIFI_SSID_MAX;
    memcpy(ssid, st.ssid, n);
    ssid[n] = 0;
    snprintf(out, len, "%s %s ch %u, %s, %d dBm", ssid, st.channel > 14 ? "5 GHz" : "2.4 GHz", st.channel,
             srp_wifi_phy_str(st.phy), st.rssi);
}
