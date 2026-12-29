/*
 * USB Ethernet adapters (CDC-ECM, CDC-NCM) on USB-A: a USB host client and an esp_netif.
 *
 * Tasks and contexts:
 *   eth-cli   pumps usb_host_client_handle_events(); every transfer callback runs here
 *   eth       the worker: probes new devices, learns configurations, brings an adapter up
 *             and down, recovers halted endpoints, follows the link. Everything that blocks
 *             (control transfers, reading configuration descriptors) happens here, never in
 *             eth-cli, which must keep running for those to complete.
 *   tcpip     calls eth_transmit() for every outgoing frame; it never waits
 *   any other task may send a frame of its own with net_eth_send_raw(), through the same transfers.
 *   An app's receive hook (net_eth_set_rx_hook) runs in eth-cli, with no lock held
 * One adapter is used at a time; others are left alone.
 *
 * Callbacks hand work to the worker through flags (new device addresses, "our device is
 * gone", the latest link state, "an endpoint halted") and a task notification: nothing is
 * queued, so nothing can be dropped while the worker is busy.
 *
 * Teardown order (device gone or bring-up failed): under s_lock mark the adapter down so
 * transmit submits nothing more, halt and flush its endpoints so every transfer in flight
 * completes (NO_DEVICE or CANCELED), wait for the in-flight count to reach zero, then release
 * the interfaces, free the transfers and close the device. If transfers never complete, the
 * driver stops for good (until restart) rather than free memory the host still owns.
 *
 * An endpoint error (transaction error, overflow, STALL) leaves IDF's pipe halted, and it
 * refuses new transfers until cleared: the worker halts and flushes all endpoints, clears
 * them on both sides (usb_host_endpoint_clear, CLEAR_FEATURE(ENDPOINT_HALT)) and restarts the
 * transfers. Too many recoveries in a short time take the adapter down.
 */
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "mdns.h"
#include "usb/usb_host.h"
#include "eth_proto.h"
#include "net_priv.h"
#include "sapp_console.h"
#include "sapp_net.h"
#include "sapp_net_eth.h"
#include "sapp_settings.h"

static const char *TAG = "eth";

#define RX_ECM_N        4
#define RX_NCM_N        3
#define NCM_IN_SIZE     4096        /* NTB we ask for; small keeps internal DMA RAM low */
#define NCM_IN_MAX      16384       /* largest NTB we accept if the adapter insists */
#define TX_N            10
#define TX_SIZE         1664        /* one frame (ECM) or one frame in an NTB16 (NCM) */
#define CTRL_SIZE       (8 + 256)
#define CTRL_WAIT_MS    3000        /* IDF 5.4 does not time control transfers out itself */
#define LINK_ASSUME_MS  2500        /* no link notification by then: assume the link is up */
#define MAX_LEARNED     8
#define RECOVER_LIMIT   10          /* endpoint recoveries per minute before giving up */
#define BUSY_TRIES      5           /* more tries, a second apart, when another driver has the adapter's interfaces */
#define BUSY_WAIT_US    1000000

/* CDC class requests */
#define REQ_SET_ETH_PACKET_FILTER   0x43
#define REQ_GET_NTB_PARAMETERS      0x80
#define REQ_SET_NTB_INPUT_SIZE      0x86
#define FILTER_PROMISCUOUS          0x01
#define FILTER_ALL_MULTICAST        0x02
#define FILTER_DIRECTED             0x04
#define FILTER_BROADCAST            0x08
#define NCM_CAP_NTB_INPUT_SIZE_8    0x20    /* SetNtbInputSize takes 8 bytes */
/* CDC notifications */
#define NOTIF_NETWORK_CONNECTION    0x00
#define NOTIF_SPEED_CHANGE          0x2A

typedef struct {
    uint16_t vid, pid;
    uint8_t cfg;
} learned_t;

static usb_host_client_handle_t s_client;
static TaskHandle_t s_worker;
static SemaphoreHandle_t s_lock;        /* s_up / s_paused and submitting OUT transfers */
static SemaphoreHandle_t s_ctrl_done;
static QueueHandle_t s_tx_free;

/* callback -> worker */
static portMUX_TYPE s_ev_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_new_mask[4];          /* USB addresses 0..127 that arrived */
static atomic_bool s_gone;              /* the adapter in use went away */
static atomic_int s_link_ev = -1;       /* latest link notification: 0, 1, or -1 none */
static volatile bool s_need_recover;    /* an endpoint halted */

static learned_t s_learned[MAX_LEARNED];
static int s_nlearned;
static portMUX_TYPE s_learn_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_broken;                   /* transfers or EP0 got stuck: stop until restart */
static bool s_ctrl_stuck;               /* a control transfer is still with the host */

/* the adapter in use */
static usb_device_handle_t volatile s_dev;
static ethp_func_t s_f;
static ethp_ntb_params_t s_ntb;
static bool s_claimed_ctrl, s_claimed_data;
static usb_transfer_t *s_rx[RX_ECM_N > RX_NCM_N ? RX_ECM_N : RX_NCM_N];
static int s_nrx;
static usb_transfer_t *s_tx[TX_N];
static usb_transfer_t *s_notif, *s_ctrl;
static atomic_int s_inflight;
static volatile bool s_up;              /* running: transfers may be submitted */
static volatile bool s_paused;          /* endpoints being recovered: submit nothing */
static volatile bool s_link;
static bool s_link_known;
static bool s_busy;                     /* the last bring_up() failed because an interface was taken */
static uint8_t s_retry_addr;
static int s_retry_left;
static volatile bool s_adapter_taken;            /* the device at s_retry_addr is an adapter that another driver has */
static int64_t s_retry_us;
static int64_t s_link_deadline;
static uint16_t s_seq;
static int64_t s_recover_window;
static int s_recover_count;

static esp_netif_t *s_netif;
static esp_netif_driver_base_t s_base;
static bool s_netif_started, s_mdns_registered;
static bool s_told_up;                  /* what net.c was last told */
static SemaphoreHandle_t s_tell_lock;
static uint8_t s_mac[6];
static volatile net_eth_state_t s_state;
static char s_ip[16];
static char s_name[64];
static volatile int s_mbps;
static volatile uint32_t s_rx_frames, s_tx_frames, s_tx_drops, s_rx_bad, s_recoveries, s_link_changes;
static volatile bool s_link_assumed;     /* the link is up because the adapter never said anything about it */
static portMUX_TYPE s_diag_mux = portMUX_INITIALIZER_UNLOCKED;  /* what other tasks set and read as a whole: */
static net_eth_rx_hook_t s_hook;        /* net_eth_set_rx_hook() */
static void *s_hook_ctx;
static int64_t s_link_us;               /* when s_link last changed */

net_eth_state_t net_eth_state(void) { return s_state; }
const char *net_eth_name(void) { return s_name; }
int net_eth_mbps(void) { return s_mbps; }
void net_eth_ip(char out[16]) { strlcpy(out, s_state == NET_ETH_UP ? s_ip : "", 16); }
esp_netif_t *net_eth_netif(void) { return s_netif; }

void net_eth_mac(uint8_t mac[6])
{
    portENTER_CRITICAL(&s_diag_mux);
    memcpy(mac, s_mac, 6);
    portEXIT_CRITICAL(&s_diag_mux);
}

static void set_mac(const uint8_t mac[6])
{
    portENTER_CRITICAL(&s_diag_mux);
    memcpy(s_mac, mac, 6);
    portEXIT_CRITICAL(&s_diag_mux);
}

void net_eth_counters(net_eth_counters_t *out)
{
    *out = (net_eth_counters_t){.rx_frames = s_rx_frames, .tx_frames = s_tx_frames, .tx_drops = s_tx_drops,
                                .rx_bad = s_rx_bad, .recoveries = s_recoveries,
                                .adapter_taken = s_adapter_taken, .needs_restart = s_broken};
    portENTER_CRITICAL(&s_diag_mux);
    out->link_changes = s_link_changes;
    out->link_changed_us = s_link_us;
    out->link_assumed = s_link_assumed;
    portEXIT_CRITICAL(&s_diag_mux);
}

void net_eth_set_rx_hook(net_eth_rx_hook_t hook, void *ctx)
{
    portENTER_CRITICAL(&s_diag_mux);
    s_hook = hook;
    s_hook_ctx = ctx;
    portEXIT_CRITICAL(&s_diag_mux);
}

static void wake(void)
{
    if (s_worker) {
        xTaskNotifyGive(s_worker);
    }
}

/* Tell net.c (once per change) whether Ethernet is usable. Posted under a lock, so two tasks
 * cannot deliver their news out of order, and remembered only once posted: a full event queue
 * loses nothing, because the worker calls this every cycle with the real state. */
static void tell(bool up)
{
    if (!s_tell_lock) {
        return;
    }
    xSemaphoreTake(s_tell_lock, portMAX_DELAY);
    if (s_told_up != up && net_post_eth(up)) {
        s_told_up = up;
    }
    xSemaphoreGive(s_tell_lock);
}

/* ------------------------------------------------------------ remembered configurations */

static void learned_load(void)
{
    char buf[MAX_LEARNED * 16];
    s_nlearned = 0;
    if (!cfg_get_str("eth_cfgs", buf, sizeof(buf))) {
        return;
    }
    char *save = NULL;
    for (char *tok = strtok_r(buf, " ", &save); tok && s_nlearned < MAX_LEARNED; tok = strtok_r(NULL, " ", &save)) {
        unsigned v, p, c;
        if (sscanf(tok, "%x:%x:%u", &v, &p, &c) == 3 && c > 0 && c < 256) {
            s_learned[s_nlearned++] = (learned_t){.vid = (uint16_t)v, .pid = (uint16_t)p, .cfg = (uint8_t)c};
        }
    }
}

static int learned_find(uint16_t vid, uint16_t pid)
{
    int cfg = 0;
    portENTER_CRITICAL(&s_learn_mux);
    for (int i = 0; i < s_nlearned; i++) {
        if (s_learned[i].vid == vid && s_learned[i].pid == pid) {
            cfg = s_learned[i].cfg;
        }
    }
    portEXIT_CRITICAL(&s_learn_mux);
    return cfg;
}

static void learned_add(uint16_t vid, uint16_t pid, uint8_t cfg)
{
    learned_t copy[MAX_LEARNED];
    int n;
    portENTER_CRITICAL(&s_learn_mux);
    if (s_nlearned == MAX_LEARNED) {
        memmove(&s_learned[0], &s_learned[1], sizeof(s_learned[0]) * (MAX_LEARNED - 1));
        s_nlearned--;
    }
    s_learned[s_nlearned++] = (learned_t){.vid = vid, .pid = pid, .cfg = cfg};
    n = s_nlearned;
    memcpy(copy, s_learned, sizeof(copy));
    portEXIT_CRITICAL(&s_learn_mux);
    char buf[MAX_LEARNED * 16] = "";
    for (int i = 0; i < n; i++) {
        char one[16];
        snprintf(one, sizeof(one), "%s%04x:%04x:%u", i ? " " : "", copy[i].vid, copy[i].pid, copy[i].cfg);
        strlcat(buf, one, sizeof(buf));
    }
    cfg_set_str("eth_cfgs", buf);
}

void net_eth_init(void)
{
    learned_load();
}

bool net_eth_enum_filter(const usb_device_desc_t *dd, uint8_t *bConfigurationValue)
{
    int cfg = learned_find(dd->idVendor, dd->idProduct);
    if (cfg > 0 && cfg <= dd->bNumConfigurations) {
        *bConfigurationValue = (uint8_t)cfg;
    }
    return true;            /* enumerate everything */
}

/* ------------------------------------------------------------ netif glue */

static void rx_free(void *h, void *buffer)
{
    (void)h;
    heap_caps_free(buffer);
}

static esp_err_t eth_transmit(void *h, void *buffer, size_t len);

static esp_err_t post_attach(esp_netif_t *netif, void *args)
{
    esp_netif_driver_base_t *base = args;
    base->netif = netif;
    const esp_netif_driver_ifconfig_t ifc = {
        .handle = base,
        .transmit = eth_transmit,
        .driver_free_rx_buffer = rx_free,
    };
    return esp_netif_set_driver_config(netif, &ifc);
}

static void mdns_action(mdns_event_actions_t a)
{
    if (!s_mdns_registered && mdns_register_netif(s_netif) == ESP_OK) {
        s_mdns_registered = true;
    }
    if (s_mdns_registered) {
        mdns_netif_action(s_netif, a);
    }
}

void net_eth_mdns_ready(void)
{
    if (s_netif && s_state == NET_ETH_UP) {
        mdns_action(MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4);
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
    if (id == IP_EVENT_ETH_GOT_IP) {
        /* Under s_lock, which teardown and link_set take to change s_up / s_link / s_state:
         * a got-IP that was already queued when the link or adapter went cannot mark it up. */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool live = s_up && s_link;
        if (live) {
            snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
            s_state = NET_ETH_UP;
        }
        xSemaphoreGive(s_lock);
        if (!live) {
            return;
        }
        ESP_LOGI(TAG, "address %s", s_ip);
        mdns_action(MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4);
        tell(true);
    } else if (id == IP_EVENT_ETH_LOST_IP) {
        ESP_LOGI(TAG, "address lost");
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_ip[0] = 0;
        if (s_state == NET_ETH_UP) {
            s_state = s_link ? NET_ETH_DHCP : (s_up ? NET_ETH_NO_LINK : NET_ETH_NONE);
        }
        xSemaphoreGive(s_lock);
        if (s_mdns_registered) {
            mdns_netif_action(s_netif, MDNS_EVENT_DISABLE_IP4);
        }
        tell(false);
    }
}

static esp_err_t netif_ensure(void)
{
    if (s_netif) {
        return ESP_OK;
    }
    esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_ETH();
    base.if_key = "ETH_USB";
    base.if_desc = "usb-eth";
    base.route_prio = 150;      /* above Wi-Fi (100): wired wins while both have an address */
    esp_netif_config_t cfg = {.base = &base, .driver = NULL, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH};
    s_netif = esp_netif_new(&cfg);
    if (!s_netif) {
        return ESP_ERR_NO_MEM;
    }
    s_base.post_attach = post_attach;
    esp_err_t e = esp_netif_attach(s_netif, &s_base);
    if (e != ESP_OK) {
        return e;
    }
    esp_netif_set_hostname(s_netif, net_hostname());
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_ip, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, on_ip, NULL);
    return ESP_OK;
}

static void link_set(bool up)
{
    if (up == s_link) {
        return;
    }
    /* The state under s_lock (see on_ip); the netif calls outside it: they wait for lwIP's
     * thread, which may be waiting for s_lock in eth_transmit. */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_link = up;
    portENTER_CRITICAL(&s_diag_mux);
    s_link_changes++;
    s_link_us = esp_timer_get_time();
    portEXIT_CRITICAL(&s_diag_mux);
    if (up) {
        s_state = NET_ETH_DHCP;
    } else {
        s_ip[0] = 0;
        s_state = s_up ? NET_ETH_NO_LINK : NET_ETH_NONE;
    }
    xSemaphoreGive(s_lock);
    if (up) {
        ESP_LOGI(TAG, "link up%s", s_mbps ? "" : " (speed not reported)");
        esp_netif_action_connected(s_netif, NULL, 0, NULL);
    } else {
        ESP_LOGI(TAG, "link down");
        esp_netif_action_disconnected(s_netif, NULL, 0, NULL);
        if (s_mdns_registered) {
            mdns_netif_action(s_netif, MDNS_EVENT_DISABLE_IP4);
        }
        tell(false);            /* now, not after esp_netif's two-minute lost-IP timer */
    }
}

/* ------------------------------------------------------------ transfers */

static void deliver(const uint8_t *frame, size_t len, void *ctx)
{
    (void)ctx;
    if (len < 14 || len > 1600) {
        s_rx_bad++;
        return;
    }
    portENTER_CRITICAL(&s_diag_mux);
    net_eth_rx_hook_t hook = s_hook;
    void *hook_ctx = s_hook_ctx;
    portEXIT_CRITICAL(&s_diag_mux);
    if (hook) {
        hook(frame, len, hook_ctx);
    }
    /* PSRAM when there is some: internal RAM is what the H.264 encoder runs short of */
    void *p = heap_caps_malloc_prefer(len, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
    if (!p) {
        s_rx_bad++;
        return;
    }
    memcpy(p, frame, len);
    s_rx_frames++;
    esp_netif_receive(s_netif, p, len, NULL);       /* takes the buffer, also on error */
}

static bool is_ep_error(usb_transfer_status_t st)
{
    return st != USB_TRANSFER_STATUS_COMPLETED && st != USB_TRANSFER_STATUS_NO_DEVICE &&
           st != USB_TRANSFER_STATUS_CANCELED;
}

/* Resubmit an IN transfer after it completed, or retire it. An endpoint error halts the pipe
 * (IDF refuses new transfers on it), so the worker has to recover it. */
static void in_done(usb_transfer_t *t)
{
    if (t->status == USB_TRANSFER_STATUS_COMPLETED && s_up && !s_paused && usb_host_transfer_submit(t) == ESP_OK) {
        return;
    }
    if (s_up && is_ep_error(t->status)) {
        s_need_recover = true;
        wake();
    }
    atomic_fetch_sub(&s_inflight, 1);
}

static void rx_cb(usb_transfer_t *t)
{
    if (t->status == USB_TRANSFER_STATUS_COMPLETED && s_up) {
        if (s_f.proto == ETHP_ECM) {
            deliver(t->data_buffer, (size_t)t->actual_num_bytes, NULL);
        } else if (t->actual_num_bytes > 0 && ethp_ncm_parse(t->data_buffer, (size_t)t->actual_num_bytes, deliver, NULL) < 0) {
            s_rx_bad++;
        }
    }
    in_done(t);
}

static void notif_cb(usb_transfer_t *t)
{
    const uint8_t *d = t->data_buffer;
    if (t->status == USB_TRANSFER_STATUS_COMPLETED && t->actual_num_bytes >= 8 && d[0] == 0xA1) {
        if (d[1] == NOTIF_NETWORK_CONNECTION) {
            atomic_store(&s_link_ev, (d[2] | d[3] << 8) != 0);
            wake();
        } else if (d[1] == NOTIF_SPEED_CHANGE && t->actual_num_bytes >= 16) {
            uint32_t down = (uint32_t)d[8] | (uint32_t)d[9] << 8 | (uint32_t)d[10] << 16 | (uint32_t)d[11] << 24;
            s_mbps = (int)(down / 1000000u);
        }
    }
    in_done(t);
}

static void tx_cb(usb_transfer_t *t)
{
    if (t->status != USB_TRANSFER_STATUS_COMPLETED) {
        s_tx_drops++;
        if (s_up && is_ep_error(t->status)) {
            s_need_recover = true;
            wake();
        }
    }
    xQueueSend(s_tx_free, &t, 0);           /* back in the pool before it stops counting */
    atomic_fetch_sub(&s_inflight, 1);
}

static esp_err_t eth_transmit(void *h, void *buffer, size_t len)
{
    (void)h;
    usb_transfer_t *t = NULL;
    esp_err_t ret = ESP_FAIL;
    /* Never wait here: this is lwIP's thread. With every transfer busy the frame is dropped
     * (TCP resends); s_tx_drops counts it. */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_up || s_paused || !s_link || xQueueReceive(s_tx_free, &t, 0) != pdTRUE) {
        goto out;
    }
    size_t n = 0;
    if (s_f.proto == ETHP_ECM) {
        if (len <= (size_t)t->data_buffer_size) {
            memcpy(t->data_buffer, buffer, len);
            n = len;
        }
    } else {
        n = ethp_ncm_build(t->data_buffer, (size_t)t->data_buffer_size, buffer, len, s_seq++, &s_ntb);
    }
    if (!n) {
        xQueueSend(s_tx_free, &t, 0);
        goto out;
    }
    t->num_bytes = (int)n;
    /* a transfer that ends on a packet boundary needs a zero-length packet to end it */
    t->flags = (n % s_f.out_mps) == 0 ? USB_TRANSFER_FLAG_ZERO_PACK : 0;
    atomic_fetch_add(&s_inflight, 1);
    if (usb_host_transfer_submit(t) != ESP_OK) {
        atomic_fetch_sub(&s_inflight, 1);
        xQueueSend(s_tx_free, &t, 0);
        goto out;
    }
    s_tx_frames++;
    ret = ESP_OK;
out:
    xSemaphoreGive(s_lock);
    if (ret != ESP_OK) {
        s_tx_drops++;
    }
    return ret;
}

esp_err_t net_eth_send_raw(const uint8_t *frame, size_t len)
{
    if (!frame || len < 14 || len > 1514) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (!s_lock || !s_up || !s_link) {
        return ESP_ERR_INVALID_STATE;
    }
    /* eth_transmit copies the frame into a transfer and drops it when none is free */
    return eth_transmit(NULL, (void *)frame, len);
}

static void ctrl_cb(usb_transfer_t *t)
{
    (void)t;
    xSemaphoreGive(s_ctrl_done);
}

/* A control transfer on endpoint 0 of dev (worker task only). IN data goes to data. */
static esp_err_t ctrl(usb_device_handle_t dev, uint8_t type, uint8_t req, uint16_t value, uint16_t index, void *data,
                      uint16_t len, size_t *got)
{
    if (!s_ctrl || 8 + len > CTRL_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    usb_setup_packet_t *sp = (usb_setup_packet_t *)s_ctrl->data_buffer;
    sp->bmRequestType = type;
    sp->bRequest = req;
    sp->wValue = value;
    sp->wIndex = index;
    sp->wLength = len;
    if (!(type & 0x80) && len) {
        memcpy(s_ctrl->data_buffer + 8, data, len);
    }
    s_ctrl->num_bytes = 8 + len;
    s_ctrl->device_handle = dev;
    s_ctrl->bEndpointAddress = 0;
    s_ctrl->callback = ctrl_cb;
    s_ctrl->context = NULL;
    s_ctrl->timeout_ms = 0;
    xSemaphoreTake(s_ctrl_done, 0);
    if (usb_host_transfer_submit_control(s_client, s_ctrl) != ESP_OK) {
        return ESP_FAIL;
    }
    if (xSemaphoreTake(s_ctrl_done, pdMS_TO_TICKS(CTRL_WAIT_MS)) != pdTRUE) {
        /* The device keeps NAKing: the host still owns the transfer, so it can be neither
         * freed nor reused, and the device cannot be closed. Stop for good. */
        ESP_LOGE(TAG, "control request 0x%02x never completed: USB Ethernet is off until restart", req);
        s_ctrl = NULL;
        s_ctrl_stuck = true;        /* teardown must not close the device: IDF asserts */
        s_broken = true;
        return ESP_ERR_TIMEOUT;
    }
    if (s_ctrl->status != USB_TRANSFER_STATUS_COMPLETED) {
        return ESP_FAIL;
    }
    size_t n = s_ctrl->actual_num_bytes > 8 ? (size_t)s_ctrl->actual_num_bytes - 8 : 0;
    if (type & 0x80) {
        memcpy(data, s_ctrl->data_buffer + 8, n < len ? n : len);
    }
    if (got) {
        *got = n;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------ adapter lifecycle */

static void free_transfers(void)
{
    for (int i = 0; i < s_nrx; i++) {
        usb_host_transfer_free(s_rx[i]);
        s_rx[i] = NULL;
    }
    s_nrx = 0;
    usb_transfer_t *t;
    while (xQueueReceive(s_tx_free, &t, 0) == pdTRUE) {
    }
    for (int i = 0; i < TX_N; i++) {
        if (s_tx[i]) {
            usb_host_transfer_free(s_tx[i]);
            s_tx[i] = NULL;
        }
    }
    if (s_notif) {
        usb_host_transfer_free(s_notif);
        s_notif = NULL;
    }
    if (s_ctrl) {
        usb_host_transfer_free(s_ctrl);
        s_ctrl = NULL;
    }
}

/* Halt and flush the adapter's endpoints and wait until nothing is in flight. False if
 * transfers are still out after two seconds. */
static bool quiesce(void)
{
    const uint8_t eps[3] = {s_f.in_ep, s_f.out_ep, s_f.notify_ep};
    for (int i = 0; i < 3; i++) {
        if (eps[i] && (i < 2 ? s_claimed_data : s_claimed_ctrl)) {
            usb_host_endpoint_halt(s_dev, eps[i]);
            usb_host_endpoint_flush(s_dev, eps[i]);
        }
    }
    for (int i = 0; i < 200 && atomic_load(&s_inflight) > 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return atomic_load(&s_inflight) == 0;
}

static void clear_eps(bool device_side)
{
    const uint8_t eps[3] = {s_f.in_ep, s_f.out_ep, s_f.notify_ep};
    for (int i = 0; i < 3; i++) {
        if (eps[i] && (i < 2 ? s_claimed_data : s_claimed_ctrl)) {
            usb_host_endpoint_clear(s_dev, eps[i]);
            if (device_side) {
                /* CLEAR_FEATURE(ENDPOINT_HALT): resets a stalled endpoint and its data toggle */
                ctrl(s_dev, 0x02, USB_B_REQUEST_CLEAR_FEATURE, 0, eps[i], NULL, 0, NULL);
            }
        }
    }
}

static void teardown(void)
{
    if (!s_dev) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_up = false;
    s_state = NET_ETH_NONE;
    xSemaphoreGive(s_lock);
    if (s_link) {
        link_set(false);
    }
    tell(false);
    s_link_known = false;
    s_link_assumed = false;
    s_paused = false;
    s_need_recover = false;
    atomic_store(&s_link_ev, -1);
    if (!quiesce()) {
        /* Should not happen. Freeing a transfer the host still owns would corrupt memory, and
         * releasing or closing would fail with transfers out: keep everything and stop. */
        ESP_LOGE(TAG, "%d transfers did not complete: USB Ethernet is off until restart", atomic_load(&s_inflight));
        s_broken = true;
        s_dev = NULL;
        s_name[0] = 0;
        return;
    }
    clear_eps(false);
    /* IDF counts an endpoint's transfers done only after their callbacks have returned, a
     * moment after s_inflight reached zero: retry a refused release briefly. */
    for (int i = 0; i < 20 && (s_claimed_data || s_claimed_ctrl); i++) {
        if (s_claimed_data && usb_host_interface_release(s_client, s_dev, s_f.data_if) == ESP_OK) {
            s_claimed_data = false;
        }
        if (s_claimed_ctrl && usb_host_interface_release(s_client, s_dev, s_f.ctrl_if) == ESP_OK) {
            s_claimed_ctrl = false;
        }
        if (s_claimed_data || s_claimed_ctrl) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    free_transfers();
    if (s_ctrl_stuck || s_claimed_data || s_claimed_ctrl) {
        /* A control transfer still with the host (closing would trip an assert in IDF), or an
         * interface that would not let go: leave the device open and stop. */
        ESP_LOGE(TAG, "the adapter cannot be closed cleanly: USB Ethernet is off until restart");
        s_broken = true;
    } else {
        esp_err_t e = ESP_FAIL;
        for (int i = 0; i < 20 && (e = usb_host_device_close(s_client, s_dev)) != ESP_OK; i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "closing the adapter: %s", esp_err_to_name(e));
        }
    }
    s_claimed_data = s_claimed_ctrl = false;
    s_dev = NULL;
    atomic_store(&s_gone, false);
    s_name[0] = 0;
    s_mbps = 0;
    ESP_LOGI(TAG, "adapter released");
}

static void submit_in(void)
{
    for (int i = 0; i < s_nrx; i++) {
        atomic_fetch_add(&s_inflight, 1);
        if (usb_host_transfer_submit(s_rx[i]) != ESP_OK) {
            atomic_fetch_sub(&s_inflight, 1);
        }
    }
    if (s_notif) {
        atomic_fetch_add(&s_inflight, 1);
        if (usb_host_transfer_submit(s_notif) != ESP_OK) {
            atomic_fetch_sub(&s_inflight, 1);
        }
    }
}

/* An endpoint halted: restart all of them. */
static void recover(void)
{
    s_need_recover = false;
    if (!s_up || !s_dev) {
        return;
    }
    int64_t now = esp_timer_get_time();
    if (now - s_recover_window > 60 * 1000000LL) {
        s_recover_window = now;
        s_recover_count = 0;
    }
    if (++s_recover_count > RECOVER_LIMIT) {
        ESP_LOGE(TAG, "the adapter keeps failing transfers: taking it down (replug to try again)");
        teardown();
        return;
    }
    s_recoveries++;
    ESP_LOGW(TAG, "endpoint error: restarting the adapter's transfers");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_paused = true;
    xSemaphoreGive(s_lock);
    if (!quiesce()) {
        teardown();
        return;
    }
    clear_eps(true);
    if (s_broken) {
        teardown();
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_paused = false;
    xSemaphoreGive(s_lock);
    submit_in();
}

static esp_err_t alloc_in(usb_transfer_t **t, size_t size, uint8_t ep, usb_transfer_cb_t cb)
{
    if (usb_host_transfer_alloc(size, 0, t) != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }
    (*t)->device_handle = s_dev;
    (*t)->bEndpointAddress = ep;
    (*t)->callback = cb;
    (*t)->num_bytes = (int)size;
    (*t)->timeout_ms = 0;
    return ESP_OK;
}

static void product_name(usb_device_handle_t dev, char *out, size_t cap)
{
    usb_device_info_t info;
    out[0] = 0;
    if (usb_host_device_info(dev, &info) != ESP_OK || !info.str_desc_product) {
        return;
    }
    size_t n = 0;
    for (int i = 0; i < info.str_desc_product->bLength / 2 - 1 && n + 1 < cap; i++) {
        uint16_t c = info.str_desc_product->wData[i];
        out[n++] = c >= 32 && c < 127 ? (char)c : '?';
    }
    out[n] = 0;
}

static bool bring_up(usb_device_handle_t dev, const usb_device_desc_t *dd)
{
    s_dev = dev;
    s_nrx = 0;
    atomic_store(&s_inflight, 0);
    s_seq = 0;
    s_mbps = 0;
    s_recover_count = 0;
    char prod[40];
    product_name(dev, prod, sizeof(prod));
    snprintf(s_name, sizeof(s_name), "%04x:%04x %s %s", dd->idVendor, dd->idProduct, s_f.proto == ETHP_ECM ? "ECM" : "NCM",
             prod);
    ESP_LOGI(TAG, "adapter %s: config %u, interfaces %u/%u alt %u, bulk 0x%02x/0x%02x (%u), notify 0x%02x", s_name,
             s_f.config_value, s_f.ctrl_if, s_f.data_if, s_f.data_alt, s_f.in_ep, s_f.out_ep, s_f.in_mps, s_f.notify_ep);

    if (usb_host_transfer_alloc(CTRL_SIZE, 0, &s_ctrl) != ESP_OK) {
        goto fail;
    }
    if (usb_host_interface_claim(s_client, dev, s_f.ctrl_if, 0) != ESP_OK) {
        s_busy = true;
        goto fail;
    }
    s_claimed_ctrl = true;
    if (usb_host_interface_claim(s_client, dev, s_f.data_if, s_f.data_alt) != ESP_OK) {
        s_busy = true;
        goto fail;
    }
    s_claimed_data = true;

    /* The adapter's own address: in ECM and NCM the host uses the device's MAC as its own,
     * and the adapter's filter passes frames for it. */
    bool own_mac = false;
    uint8_t mac[6];
    if (s_f.mac_str) {
        uint8_t sd[64];
        size_t got = 0;
        if (ctrl(dev, 0x80, USB_B_REQUEST_GET_DESCRIPTOR, (uint16_t)(USB_W_VALUE_DT_STRING << 8 | s_f.mac_str), 0x0409, sd,
                 sizeof(sd), &got) == ESP_OK) {
            own_mac = ethp_parse_mac(sd, got, mac);
        }
    }
    if (s_broken) {
        goto fail;
    }
    if (!own_mac) {
        esp_read_mac(mac, ESP_MAC_ETH);
        ESP_LOGW(TAG, "no MAC address from the adapter: using " MACSTR " and a promiscuous filter", MAC2STR(mac));
    }
    set_mac(mac);

    size_t in_size = 1536;      /* ECM: one frame per transfer, a multiple of 512 */
    if (s_f.proto == ETHP_NCM) {
        uint8_t p[28];
        size_t got = 0;
        if (ctrl(dev, 0xA1, REQ_GET_NTB_PARAMETERS, 0, s_f.ctrl_if, p, sizeof(p), &got) != ESP_OK ||
            !ethp_parse_ntb_params(p, got, &s_ntb)) {
            ESP_LOGE(TAG, "NCM: no usable NTB parameters");
            goto fail;
        }
        if (s_ntb.in_max < 2048 || (s_ntb.out_max && s_ntb.out_max < 1514 + 64)) {
            ESP_LOGE(TAG, "NCM: unusable block sizes (in %u, out %u)", (unsigned)s_ntb.in_max, (unsigned)s_ntb.out_max);
            goto fail;
        }
        in_size = s_ntb.in_max;
        if (in_size > NCM_IN_SIZE) {
            /* dwNtbInMaxSize, and wNtbInMaxDatagrams (0: no limit) for adapters that take 8 bytes */
            uint8_t sz[8] = {NCM_IN_SIZE & 0xFF, NCM_IN_SIZE >> 8, 0, 0, 0, 0, 0, 0};
            uint16_t n = (s_f.ncm_caps & NCM_CAP_NTB_INPUT_SIZE_8) ? 8 : 4;
            if (ctrl(dev, 0x21, REQ_SET_NTB_INPUT_SIZE, 0, s_f.ctrl_if, sz, n, NULL) == ESP_OK) {
                in_size = NCM_IN_SIZE;
            } else if (s_broken || in_size > NCM_IN_MAX) {
                ESP_LOGE(TAG, "NCM: the adapter wants %u-byte blocks", (unsigned)in_size);
                goto fail;
            }
        }
        in_size = (in_size + s_f.in_mps - 1) / s_f.in_mps * s_f.in_mps;
        ESP_LOGI(TAG, "NCM: in %u, out max %u, divisor %u/%u, align %u", (unsigned)in_size, (unsigned)s_ntb.out_max,
                 s_ntb.out_divisor, s_ntb.out_remainder, s_ntb.out_align);
    }
    uint16_t filter = FILTER_DIRECTED | FILTER_BROADCAST | FILTER_ALL_MULTICAST | (own_mac ? 0 : FILTER_PROMISCUOUS);
    if (ctrl(dev, 0x21, REQ_SET_ETH_PACKET_FILTER, filter, s_f.ctrl_if, NULL, 0, NULL) != ESP_OK) {
        if (s_broken) {
            goto fail;
        }
        ESP_LOGW(TAG, "the adapter refused the packet filter (carrying on)");
    }
    /* Selecting the data interface's alternate setting starts the function; NCM parameters
     * must be set before it. */
    if (ctrl(dev, 0x01, USB_B_REQUEST_SET_INTERFACE, s_f.data_alt, s_f.data_if, NULL, 0, NULL) != ESP_OK) {
        ESP_LOGE(TAG, "SET_INTERFACE %u alt %u failed", s_f.data_if, s_f.data_alt);
        goto fail;
    }

    s_nrx = s_f.proto == ETHP_ECM ? RX_ECM_N : RX_NCM_N;
    for (int i = 0; i < s_nrx; i++) {
        if (alloc_in(&s_rx[i], in_size, s_f.in_ep, rx_cb) != ESP_OK) {
            s_nrx = i;
            goto fail;
        }
    }
    for (int i = 0; i < TX_N; i++) {
        if (usb_host_transfer_alloc(TX_SIZE, 0, &s_tx[i]) != ESP_OK) {
            goto fail;
        }
        s_tx[i]->device_handle = dev;
        s_tx[i]->bEndpointAddress = s_f.out_ep;
        s_tx[i]->callback = tx_cb;
        s_tx[i]->timeout_ms = 0;
        xQueueSend(s_tx_free, &s_tx[i], 0);
    }
    if (s_f.notify_ep) {
        /* at least the 16 bytes of a speed notification, in whole packets */
        size_t n = (16 + s_f.notify_mps - 1) / s_f.notify_mps * s_f.notify_mps;
        if (alloc_in(&s_notif, n, s_f.notify_ep, notif_cb) != ESP_OK) {
            goto fail;
        }
    }

    if (netif_ensure() != ESP_OK) {
        goto fail;
    }
    esp_netif_set_mac(s_netif, s_mac);
    if (!s_netif_started) {
        esp_netif_action_start(s_netif, NULL, 0, NULL);
        s_netif_started = true;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_up = true;
    s_paused = false;
    xSemaphoreGive(s_lock);
    s_state = NET_ETH_NO_LINK;
    s_link_known = false;
    s_link_assumed = false;
    s_link_deadline = esp_timer_get_time() + (int64_t)LINK_ASSUME_MS * 1000;
    submit_in();
    ESP_LOGI(TAG, "adapter up, MAC " MACSTR, MAC2STR(s_mac));
    return true;

fail:
    ESP_LOGE(TAG, "could not bring the adapter up%s", s_busy ? ": another driver has it" : "");
    teardown();
    return false;
}

/* Power USB-A's root port off and on again so every device re-enumerates. Power-on is refused
 * until the port has recovered, which waits for every client to close its devices (the
 * capture driver too): keep trying. */
static void reenumerate(void)
{
    if (usb_host_lib_set_root_port_power(false) != ESP_OK) {
        ESP_LOGE(TAG, "could not power USB-A's port off");
        return;
    }
    for (int i = 0; i < 100; i++) {
        vTaskDelay(pdMS_TO_TICKS(i ? 100 : 500));
        if (usb_host_lib_set_root_port_power(true) == ESP_OK) {
            return;
        }
    }
    ESP_LOGE(TAG, "USB-A's port did not power on again: restart the KVM");
}

static void probe(uint8_t addr)
{
    usb_device_handle_t dev;
    if (s_dev || s_broken || usb_host_device_open(s_client, addr, &dev) != ESP_OK) {
        return;             /* one adapter at a time */
    }
    const usb_device_desc_t *dd;
    const usb_config_desc_t *cd;
    if (usb_host_get_device_descriptor(dev, &dd) != ESP_OK || usb_host_get_active_config_descriptor(dev, &cd) != ESP_OK ||
        dd->bDeviceClass == USB_CLASS_HUB) {
        usb_host_device_close(s_client, dev);
        return;
    }
    if (ethp_find_function((const uint8_t *)cd, cd->wTotalLength, &s_f)) {
        bring_up(dev, dd);
        return;
    }
    /* Not in the configuration the device came up in. A vendor-mode adapter may have a
     * standard one among its others: read them. */
    uint16_t vid = dd->idVendor, pid = dd->idProduct;
    uint8_t active = cd->bConfigurationValue;
    int found = 0;
    for (int c = 1; c <= dd->bNumConfigurations && dd->bNumConfigurations > 1 && !found; c++) {
        const usb_config_desc_t *oc;
        if (c == active || usb_host_get_config_desc(s_client, dev, (uint8_t)c, &oc) != ESP_OK) {
            continue;
        }
        ethp_func_t f;
        if (ethp_find_function((const uint8_t *)oc, oc->wTotalLength, &f)) {
            found = oc->bConfigurationValue;
            ESP_LOGI(TAG, "%04x:%04x has %s in configuration %d (it came up in %u)", vid, pid,
                     f.proto == ETHP_ECM ? "CDC-ECM" : "CDC-NCM", found, active);
        }
        usb_host_free_config_desc(oc);
    }
    usb_host_device_close(s_client, dev);
    if (!found) {
        return;             /* not a network adapter we can drive */
    }
    /* Remembered before re-enumerating: if the device comes up in the old configuration again
     * (the filter not in effect), this check stops a loop. */
    if (learned_find(vid, pid) == found) {
        ESP_LOGW(TAG, "%04x:%04x still came up in configuration %u: the enumeration filter is not in effect", vid, pid,
                 active);
        return;
    }
    learned_add(vid, pid, (uint8_t)found);
    ESP_LOGW(TAG, "re-enumerating USB-A so %04x:%04x comes up in configuration %d (once per adapter model)", vid, pid,
             found);
    vTaskDelay(pdMS_TO_TICKS(200));
    reenumerate();
}

/* A device that has just arrived. When another USB driver of the app has the adapter's interfaces (a serial driver that
 * tried every device, say), it may let go of them: look again a few times instead of waiting for a replug. */
static void probe_new(uint8_t addr)
{
    s_busy = false;
    probe(addr);
    if (s_busy) {
        s_adapter_taken = true;
        s_retry_addr = addr;
        s_retry_left = BUSY_TRIES;
        s_retry_us = esp_timer_get_time() + BUSY_WAIT_US;
    }
}

/* The device was closed again, so nobody tells when it leaves: look for it on the list. */
static void check_taken(void)
{
    uint8_t addrs[16];
    int n = 0;
    if (!s_adapter_taken || usb_host_device_addr_list_fill(sizeof(addrs), addrs, &n) != ESP_OK) {
        return;
    }
    s_adapter_taken = !s_dev && memchr(addrs, s_retry_addr, (size_t)n) != NULL;
}

static void probe_again(void)
{
    if (s_retry_left <= 0 || esp_timer_get_time() < s_retry_us) {
        return;
    }
    s_retry_left--;
    s_busy = false;
    probe(s_retry_addr);            /* does nothing when the device has left or another adapter is in use */
    s_retry_us = esp_timer_get_time() + BUSY_WAIT_US;
    if (!s_busy) {
        s_retry_left = 0;
    } else if (!s_retry_left) {
        ESP_LOGE(TAG, "another driver keeps the adapter: replug it to try again");
    }
}

static void client_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        uint8_t a = msg->new_dev.address & 0x7F;
        portENTER_CRITICAL(&s_ev_mux);
        s_new_mask[a >> 5] |= 1u << (a & 31);
        portEXIT_CRITICAL(&s_ev_mux);
    } else if (msg->dev_gone.dev_hdl == s_dev) {
        atomic_store(&s_gone, true);    /* only devices this client opened report: ours, or a probe */
    }
    wake();
}

static void client_task(void *arg)
{
    (void)arg;
    while (1) {
        usb_host_client_handle_events(s_client, portMAX_DELAY);
    }
}

static void worker_task(void *arg)
{
    (void)arg;
    while (1) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        /* exchange, not read-then-clear: a gone event arriving in between must not be lost */
        if (atomic_exchange(&s_gone, false) && s_dev) {
            ESP_LOGI(TAG, "adapter unplugged");
            teardown();
        }
        for (int w = 0; w < 4; w++) {
            uint32_t m;
            portENTER_CRITICAL(&s_ev_mux);
            m = s_new_mask[w];
            s_new_mask[w] = 0;
            portEXIT_CRITICAL(&s_ev_mux);
            for (int b = 0; m; b++, m >>= 1) {
                if (m & 1) {
                    probe_new((uint8_t)(w * 32 + b));
                }
            }
        }
        probe_again();
        check_taken();
        if (s_need_recover) {
            recover();
        }
        int l = atomic_exchange(&s_link_ev, -1);
        if (l >= 0 && s_up) {
            s_link_known = true;
            s_link_assumed = false;
            link_set(l != 0);
        }
        if (s_up && !s_link_known && esp_timer_get_time() > s_link_deadline) {
            s_link_known = true;    /* some adapters never notify: assume a link */
            s_link_assumed = true;
            link_set(true);
        }
        tell(s_state == NET_ETH_UP);    /* re-sends what a full event queue may have dropped */
    }
}

esp_err_t net_eth_start(void)
{
    if (!strcmp(net_mode(), "wifi")) {
        ESP_LOGI(TAG, "net is wifi: USB Ethernet adapters are ignored");
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutex();
    s_tell_lock = xSemaphoreCreateMutex();
    s_ctrl_done = xSemaphoreCreateBinary();
    s_tx_free = xQueueCreate(TX_N, sizeof(usb_transfer_t *));
    if (!s_lock || !s_tell_lock || !s_ctrl_done || !s_tx_free) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(worker_task, "eth", 4096, NULL, 5, &s_worker) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    usb_host_client_config_t cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 8,
        .async = {.client_event_callback = client_cb, .callback_arg = NULL},
    };
    esp_err_t e = usb_host_client_register(&cfg, &s_client);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "USB client: %s", esp_err_to_name(e));
        return e;
    }
    xTaskCreate(client_task, "eth-cli", 4096, NULL, 6, NULL);
    /* A client hears only of devices that arrive after it registered: look at the ones
     * already there (USB-A is powered before the network starts). Duplicates with arrival
     * events fold together in the address mask. */
    uint8_t addrs[16];
    int n = 0;
    if (usb_host_device_addr_list_fill(sizeof(addrs), addrs, &n) == ESP_OK) {
        portENTER_CRITICAL(&s_ev_mux);
        for (int i = 0; i < n; i++) {
            s_new_mask[(addrs[i] & 0x7F) >> 5] |= 1u << (addrs[i] & 31);
        }
        portEXIT_CRITICAL(&s_ev_mux);
        wake();
    }
    return ESP_OK;
}

/* ------------------------------------------------------------ console */

/* eth                status and counters
 * eth forget         forget the remembered adapter configurations */
static void cmd_eth(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "forget")) {
        portENTER_CRITICAL(&s_learn_mux);
        s_nlearned = 0;
        portEXIT_CRITICAL(&s_learn_mux);
        cfg_set_str("eth_cfgs", "");
        console_ok("eth forgot the remembered configurations");
        return;
    }
    static const char *const names[] = {"none", "no-link", "dhcp", "up"};
    char learned[MAX_LEARNED * 16];
    if (!cfg_get_str("eth_cfgs", learned, sizeof(learned)) || !learned[0]) {
        strcpy(learned, "-");
    }
    console_line("learned %s%s", learned, s_broken ? "  (stopped after a stuck transfer: restart)"
                                        : s_adapter_taken ? "  (another driver has the adapter: replug it)" : "");
    net_eth_counters_t c;
    net_eth_counters(&c);
    console_line("link changes %lu, last %lld s ago%s", (unsigned long)c.link_changes,
                 c.link_changes ? (long long)((esp_timer_get_time() - c.link_changed_us) / 1000000) : -1LL,
                 c.link_assumed ? "  (assumed up: the adapter does not report its link)" : "");
    console_ok("eth %s ip %s mbps %d mac " MACSTR " adapter \"%s\" rx %lu tx %lu tx_drop %lu rx_bad %lu recover %lu",
               names[s_state], s_state == NET_ETH_UP ? s_ip : "-", s_mbps, MAC2STR(s_mac), s_name,
               (unsigned long)s_rx_frames, (unsigned long)s_tx_frames, (unsigned long)s_tx_drops,
               (unsigned long)s_rx_bad, (unsigned long)s_recoveries);
}

void net_eth_register_cmds(void)
{
    console_register("eth", "eth [forget]: USB Ethernet adapter status", cmd_eth);
}
