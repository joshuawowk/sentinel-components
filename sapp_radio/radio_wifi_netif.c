/*
 * The C5's Wi-Fi bridge as an esp_netif (sapp_radio_wifi_netif.h).
 *
 * Tasks and contexts:
 *   tcpip   tx(): copies the frame into a free slot and queues it; never waits (no slot: drop)
 *   c5net   sends queued frames with radio_wifi_send(), brings the interface up and down,
 *           checks the C5's state every POLL_MS while up or while a join is wanted (a restarted
 *           C5, or one moved to another mode, sends no state event), and carries out join() and
 *           leave() (sapp_net's second Wi-Fi radio), joining again after the C5 restarted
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
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "sapp_radio.h"
#include "sapp_radio_wifi.h"
#include "sapp_radio_wifi_netif.h"
#include "radio_priv.h"
#include "radio_wifi_priv.h"

static const char *TAG = "c5net";

#define TX_SLOTS     32         /* about 48 KB of PSRAM: a TCP window's worth at the link's rate */
#define POLL_MS      3000
#define BUSY_TRIES   3          /* SRP_ERR_BUSY: the C5's own queue is full for a moment */
#define BUSY_WAIT    (pdMS_TO_TICKS(2) ? pdMS_TO_TICKS(2) : 1)
#define FAILS_DOWN   5          /* sends in a row that found no link or no Wi-Fi mode */
#define POLLS_DOWN   2          /* state checks in a row that got no answer */
#define DEFAULT_PRIO 90
#define TASK_STACK   4096
#define TASK_PRIO    12

enum { EV_TX = 1, EV_STATE = 2, EV_JOIN = 4 };

typedef struct {
    uint16_t len;
    uint8_t data[SRP_WIFI_ETH_MAX];
} slot_t;

static esp_netif_t *s_netif;
static esp_netif_ip_info_t s_fixed;     /* under s_mux; address 0: DHCP */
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
static SemaphoreHandle_t s_scan_done;   /* given by the scan-done event */
static SemaphoreHandle_t s_scan_one;    /* one radio_wifi_netif_scan() at a time */

/* join() and leave(): the wanted network, under s_mux. s_jgen counts requests; c5net has carried
 * out s_jdone (its own). */
static bool s_jwant;
static uint32_t s_jgen;
static srp_wifi_connect_t s_jreq;
static uint32_t s_jdone;                /* c5net only */
static bool s_jsent;                    /* c5net only: the C5 took the current join */

static uint8_t phy_gen(uint8_t phy);
static uint8_t station_mhz(const srp_wifi_status_t *st, uint8_t gen);

/* On a link sapp_net opened (radio_init_shared), every step that drives the C5 holds the share
 * lock, and none runs once the app has claimed the C5 (sapp_radio.h, "Sharing the C5"). On the
 * app's own link (the app registered the bridge itself) the bridge drives the C5 as before. */
static bool net_link(void)
{
    return radio_shared() || radio_share_lost();
}

static bool drive_begin(void)
{
    return !net_link() || radio_share_begin();
}

static void drive_end(void)
{
    if (net_link()) {
        radio_share_end();
    }
}

void radio_wifi_netif_wake(void)
{
    if (atomic_load(&s_started)) {
        xTaskNotify(s_task, EV_JOIN, eSetBits);
    }
}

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

void radio_wifi_netif_on_scan_done(void)
{
    if (atomic_load(&s_started)) {
        xSemaphoreGive(s_scan_done);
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

/* The address to come up with. The interface is down here. */
static void address(void)
{
    taskENTER_CRITICAL(&s_mux);
    esp_netif_ip_info_t ip = s_fixed;
    taskEXIT_CRITICAL(&s_mux);
    if (!ip.ip.addr) {
        esp_netif_dhcpc_start(s_netif);     /* off after a fixed address; else an error that says that it is on */
    } else if (esp_netif_dhcpc_stop(s_netif), esp_netif_set_ip_info(s_netif, &ip) != ESP_OK) {
        ESP_LOGE(TAG, "the fixed address was not set");
        esp_netif_dhcpc_start(s_netif);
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
        address();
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
        if (!drive_begin()) {
            return SRP_ERR_MODE;        /* the app claimed the C5 */
        }
        rc = radio_wifi_send(s->data, s->len);
        drive_end();
    }
    return rc;
}

static bool join_wanted(srp_wifi_connect_t *req)
{
    taskENTER_CRITICAL(&s_mux);
    bool want = s_jwant;
    if (want && req) {
        *req = s_jreq;
    }
    taskEXIT_CRITICAL(&s_mux);
    return want;
}

/* The C5 is not where join() asked: not in Wi-Fi mode (restarted, or another app moved it),
 * idle, joined without the bridge, or joined to another network. */
static bool join_lost(int rc, const srp_wifi_status_t *st)
{
    srp_wifi_connect_t req;
    if (!s_jsent || !join_wanted(&req)) {
        return false;
    }
    bool lost = rc == SRP_ERR_MODE ||
                (rc == SRP_OK && (st->state == SRP_WIFI_ST_IDLE ||
                                  ((st->state == SRP_WIFI_ST_CONNECTED || st->state == SRP_WIFI_ST_GOT_IP) &&
                                   !(st->flags & SRP_WIFI_STF_BRIDGE)) ||
                                  (st->state != SRP_WIFI_ST_DISCONNECTED &&
                                   (st->ssid_len != req.ssid_len || memcmp(st->ssid, req.ssid, req.ssid_len)))));
    memset(&req, 0, sizeof(req));
    return lost;
}

/* A restarted C5, one moved to another mode, or a dropped link sends no state event. */
static void poll_state(int *misses)
{
    srp_wifi_status_t st = {0};
    if (!drive_begin()) {
        return;                         /* the app claimed the C5: task() takes the interface down */
    }
    int rc = radio_wifi_state(&st);
    drive_end();
    if (join_lost(rc, &st)) {
        ESP_LOGI(TAG, "the C5 dropped the join; asking again");
        s_jsent = false;
    }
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

/* Carry out the latest join() or leave(). A join waits for the C5 (no link, or it refused) and is
 * tried again at the next poll. */
static void join_step(void)
{
    srp_wifi_connect_t req;
    taskENTER_CRITICAL(&s_mux);
    bool want = s_jwant;
    uint32_t gen = s_jgen;
    if (want) {
        req = s_jreq;
    }
    taskEXIT_CRITICAL(&s_mux);
    if (gen != s_jdone) {
        s_jdone = gen;
        s_jsent = false;
        if (!want && drive_begin()) {
            radio_wifi_disconnect();    /* no C5: nothing to leave */
            drive_end();
        }
        if (!want) {
            atomic_store(&s_want, false);
            link_set(false);
        }
    }
    if (want && !s_jsent) {
        srp_hello_t h;
        int rc = SRP_E_BUSY;
        if (drive_begin()) {
            if (!radio_info(&h)) {
                rc = SRP_E_BUSY;
            } else if (!(h.caps & SRP_CAP_WIFI)) {
                rc = SRP_ERR_MODE;      /* not the radio service with Wi-Fi: no join, ever */
                static bool told;
                if (!told) {
                    told = true;
                    ESP_LOGW(TAG, "the C5 has no Wi-Fi mode (caps 0x%08lx): no join", (unsigned long)h.caps);
                }
            } else {
                rc = h.mode == SRP_MODE_WIFI ? SRP_OK : radio_set_mode_raw(SRP_MODE_WIFI);
                if (rc == SRP_OK) {
                    rc = radio_wifi_connect(&req);
                }
            }
            drive_end();
        }
        if (rc == SRP_OK) {
            s_jsent = true;
            ESP_LOGI(TAG, "the C5 joins \"%.*s\" (bridge)", req.ssid_len, (const char *)req.ssid);
        }
    }
    if (want) {
        memset(&req, 0, sizeof(req));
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
        if (radio_share_lost()) {
            /* The app claimed the C5: down for good, and no radio calls from here on. */
            link_set(false);
            drop_queued();
            xTaskNotifyWait(0, UINT32_MAX, &bits, portMAX_DELAY);
            continue;
        }
        bool polling = s_linked || join_wanted(NULL);
        xTaskNotifyWait(0, UINT32_MAX, &bits, polling ? pdMS_TO_TICKS(POLL_MS) : portMAX_DELAY);
        if (bits & EV_JOIN) {
            join_step();
        }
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
            if (!join_wanted(NULL)) {
                continue;
            }
        }
        int64_t now = esp_timer_get_time();
        if (now >= next_poll) {
            next_poll = now + (int64_t)POLL_MS * 1000;
            poll_state(&misses);
            join_step();        /* a join the C5 has not taken yet, or dropped */
        }
    }
}

/*
 * On the link sapp_net opened, the stack is in PSRAM (internal RAM is scarce, issue 128). A task with
 * such a stack must not touch the flash: no settings, no NVS. This one does not, because it runs no
 * code of the app there: on_change is sapp_net's, and an app gets the C5's events only once it has
 * claimed the C5, after which this task makes no radio call (a call hands on the events that arrive
 * meanwhile). On a link the app opened, both are the app's: internal RAM, as for the link task.
 */
static bool start_task(void)
{
    if (radio_shared() && xTaskCreateWithCaps(task, "c5net", TASK_STACK, NULL, TASK_PRIO, &s_task,
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
        return true;
    }
    return xTaskCreate(task, "c5net", TASK_STACK, NULL, TASK_PRIO, &s_task) == pdPASS;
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
    s_scan_done = xSemaphoreCreateBinary();
    s_scan_one = xSemaphoreCreateMutex();
    if (!s_scan_done || !s_scan_one) {
        return ESP_ERR_NO_MEM;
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
    if (!start_task()) {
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
    /* The link to the Tab5 sets what the bridge carries: its rate on UART; USB has none to give. */
    char link[24];
    uint32_t baud = radio_baud();
    if (baud) {
        snprintf(link, sizeof(link), "UART %lu kbit/s", (unsigned long)(baud / 1000));
    } else {
        snprintf(link, sizeof(link), "USB");
    }
    snprintf(out, len, "%s %s ch %u, %s %u MHz, %d dBm, link %s", ssid, st.channel > 14 ? "5 GHz" : "2.4 GHz",
             st.channel, srp_wifi_phy_str(st.phy), station_mhz(&st, phy_gen(st.phy)), st.rssi, link);
}

/* ------------------------------------------------------------ sapp_net's second Wi-Fi radio */

bool radio_wifi_netif_join(void *ctx, const char *ssid, const char *pass)
{
    (void)ctx;
    size_t sl = ssid ? strlen(ssid) : 0, pl = pass ? strlen(pass) : 0;
    if (!atomic_load(&s_started) || sl < 1 || sl > SRP_WIFI_SSID_MAX || (pl && (pl < 8 || pl > SRP_WIFI_PASS_MAX))) {
        return false;
    }
    srp_wifi_connect_t r = {.flags = SRP_WIFI_CONN_BRIDGE, .ssid_len = (uint8_t)sl, .pass_len = (uint8_t)pl};
    memcpy(r.ssid, ssid, sl);
    if (pl) {
        memcpy(r.pass, pass, pl);
    }
    taskENTER_CRITICAL(&s_mux);
    s_jreq = r;
    s_jwant = true;
    s_jgen++;
    taskEXIT_CRITICAL(&s_mux);
    memset(&r, 0, sizeof(r));
    xTaskNotify(s_task, EV_JOIN, eSetBits);
    return true;
}

void radio_wifi_netif_fixed(void *ctx, const esp_netif_ip_info_t *ip)
{
    (void)ctx;
    taskENTER_CRITICAL(&s_mux);
    s_fixed = ip ? *ip : (esp_netif_ip_info_t){0};
    taskEXIT_CRITICAL(&s_mux);
}

void radio_wifi_netif_leave(void *ctx)
{
    (void)ctx;
    if (!atomic_load(&s_started)) {
        return;
    }
    taskENTER_CRITICAL(&s_mux);
    s_jwant = false;
    s_jgen++;
    memset(&s_jreq, 0, sizeof(s_jreq));
    taskEXIT_CRITICAL(&s_mux);
    xTaskNotify(s_task, EV_JOIN, eSetBits);
}

int radio_wifi_netif_scan(void *ctx, radio_wifi_netif_add_t add, void *arg, uint32_t timeout_ms)
{
    (void)ctx;
    if (!atomic_load(&s_started) || !add || xSemaphoreTake(s_scan_one, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return -1;
    }
    int rc = SRP_E_BUSY;
    if (drive_begin()) {
        srp_hello_t h;
        if (radio_info(&h) && (h.caps & SRP_CAP_WIFI)) {
            rc = h.mode == SRP_MODE_WIFI ? SRP_OK : radio_set_mode_raw(SRP_MODE_WIFI);
            if (rc == SRP_OK) {
                xSemaphoreTake(s_scan_done, 0);     /* a stale one */
                const srp_wifi_scan_req_t req = {0};    /* both bands, active, default dwell */
                rc = radio_wifi_scan(&req);
            }
        }
        drive_end();
    }
    int count = -1;
    int64_t t0 = esp_timer_get_time();
    bool done = rc == SRP_OK && xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
    if (rc != SRP_OK) {
        ESP_LOGW(TAG, "scan: not started (%s)", srp_err_str(rc));
    } else if (!done) {
        ESP_LOGW(TAG, "scan: no result from the C5 within %u ms", (unsigned)timeout_ms);
    } else {
        ESP_LOGI(TAG, "scan: the C5 took %u ms", (unsigned)((esp_timer_get_time() - t0) / 1000));
    }
    if (done) {
        srp_wifi_ap_t *page = heap_caps_malloc(8 * sizeof(*page), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        uint16_t off = 0, total = 0;
        size_t n = 0;
        count = 0;
        while (page && radio_wifi_scan_get(off, 8, page, 8, &total, &n) == SRP_OK && n > 0) {
            for (size_t i = 0; i < n; i++) {
                char ssid[SRP_WIFI_SSID_MAX + 1];
                size_t sl = page[i].ssid_len < SRP_WIFI_SSID_MAX ? page[i].ssid_len : SRP_WIFI_SSID_MAX;
                memcpy(ssid, page[i].ssid, sl);
                ssid[sl] = 0;
                if (sl) {
                    add(arg, ssid, page[i].rssi, page[i].channel, page[i].authmode != 0);
                    count++;
                }
            }
            off += (uint16_t)n;
            if (off >= total) {
                break;
            }
        }
        heap_caps_free(page);
    }
    xSemaphoreGive(s_scan_one);
    return count;
}

/* The 802.11 generation of a SRP_WIFI_PHY_* set (the C5 reports one bit for the association). */
static uint8_t phy_gen(uint8_t phy)
{
    return phy & SRP_WIFI_PHY_11AX ? 6 : phy & SRP_WIFI_PHY_11AC ? 5 : phy & SRP_WIFI_PHY_11N ? 4 :
           phy & SRP_WIFI_PHY_11G ? 3 : phy & SRP_WIFI_PHY_11A ? 2 : phy & SRP_WIFI_PHY_11B ? 1 : 0;
}

/* The station's width: the C5 does 802.11ac and ax at 20 MHz, 802.11n at 20 or 40 (the state
 * carries the access point's width, so 40 is a guess that the station followed it). */
static uint8_t station_mhz(const srp_wifi_status_t *st, uint8_t gen)
{
    if (!gen) {
        return 0;
    }
    return gen == 4 && st->bandwidth >= 2 ? 40 : 20;
}

bool radio_wifi_netif_assoc(void *ctx, uint8_t *channel, uint8_t *bandwidth, uint8_t *wifi_gen, int8_t *rssi)
{
    (void)ctx;
    srp_wifi_status_t st;
    bool have;
    taskENTER_CRITICAL(&s_mux);
    st = s_st;
    have = s_have_st;
    taskEXIT_CRITICAL(&s_mux);
    if (!have || !bridged(&st)) {
        return false;
    }
    uint8_t gen = phy_gen(st.phy);
    *channel = st.channel;
    *wifi_gen = gen;
    *bandwidth = station_mhz(&st, gen);
    *rssi = st.rssi;
    return true;
}
