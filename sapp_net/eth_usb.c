/*
 * USB Ethernet adapters (CDC-ECM, CDC-NCM) on USB-A: a USB host client and an esp_netif.
 *
 * Tasks and contexts:
 *   eth-cli   pumps usb_host_client_handle_events(); every transfer callback runs here
 *   eth       the worker: probes new devices, learns configurations, brings an adapter up
 *             and down, follows the link. Everything that blocks (control transfers,
 *             reading configuration descriptors) happens here, never in eth-cli, which must
 *             keep running for those to complete.
 *   tcpip     calls eth_transmit() for every outgoing frame
 * One adapter is used at a time; others are left alone.
 *
 * Teardown order (device gone or bring-up failed): under s_lock mark the adapter down so
 * transmit submits nothing more, halt and flush its endpoints so every transfer in flight
 * completes (NO_DEVICE or CANCELED), wait for the in-flight count to reach zero, then release
 * the interfaces, free the transfers and close the device.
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
#define TX_N            6
#define TX_SIZE         2048        /* one frame (ECM) or one frame in an NTB (NCM) */
#define CTRL_SIZE       (8 + 256)
#define LINK_ASSUME_MS  2500        /* no link notification by then: assume the link is up */
#define MAX_LEARNED     8

/* CDC class requests */
#define REQ_SET_ETH_PACKET_FILTER   0x43
#define REQ_GET_NTB_PARAMETERS      0x80
#define REQ_SET_NTB_INPUT_SIZE      0x86
#define FILTER_PROMISCUOUS          0x01
#define FILTER_ALL_MULTICAST        0x02
#define FILTER_DIRECTED             0x04
#define FILTER_BROADCAST            0x08
/* CDC notifications */
#define NOTIF_NETWORK_CONNECTION    0x00
#define NOTIF_SPEED_CHANGE          0x2A

typedef enum { EV_NEW_DEV, EV_DEV_GONE, EV_LINK } ev_type_t;
typedef struct {
    ev_type_t type;
    uint8_t addr;
    int link;
    usb_device_handle_t dev;
} ev_t;

typedef struct {
    uint16_t vid, pid;
    uint8_t cfg;
} learned_t;

static usb_host_client_handle_t s_client;
static QueueHandle_t s_q;
static SemaphoreHandle_t s_lock;        /* s_up and submitting OUT transfers */
static SemaphoreHandle_t s_ctrl_done;
static QueueHandle_t s_tx_free;

static learned_t s_learned[MAX_LEARNED];
static int s_nlearned;
static portMUX_TYPE s_learn_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_cycled;                   /* re-enumerated USB-A once this boot already */

/* the adapter in use */
static usb_device_handle_t s_dev;
static ethp_func_t s_f;
static ethp_ntb_params_t s_ntb;
static bool s_claimed_ctrl, s_claimed_data;
static usb_transfer_t *s_rx[RX_ECM_N > RX_NCM_N ? RX_ECM_N : RX_NCM_N];
static int s_nrx;
static usb_transfer_t *s_tx[TX_N];
static usb_transfer_t *s_notif, *s_ctrl;
static atomic_int s_inflight;
static volatile bool s_up;
static volatile bool s_link;
static bool s_link_known;
static int64_t s_link_deadline;
static uint16_t s_seq;
static int s_rx_errs;

static esp_netif_t *s_netif;
static esp_netif_driver_base_t s_base;
static bool s_netif_started, s_mdns_registered;
static uint8_t s_mac[6];
static volatile net_eth_state_t s_state;
static char s_ip[16];
static char s_name[64];
static volatile int s_mbps;
static volatile uint32_t s_rx_frames, s_tx_frames, s_tx_drops, s_rx_bad;

net_eth_state_t net_eth_state(void) { return s_state; }
const char *net_eth_name(void) { return s_name; }
int net_eth_mbps(void) { return s_mbps; }
void net_eth_ip(char out[16]) { strlcpy(out, s_state == NET_ETH_UP ? s_ip : "", 16); }

/* ------------------------------------------------------------ remembered configurations */

static void learned_load(void)
{
    char buf[MAX_LEARNED * 16];
    s_nlearned = 0;
    if (!cfg_get_str("eth_cfgs", buf, sizeof(buf))) {
        return;
    }
    for (char *tok = strtok(buf, " "); tok && s_nlearned < MAX_LEARNED; tok = strtok(NULL, " ")) {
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
    portENTER_CRITICAL(&s_learn_mux);
    if (s_nlearned == MAX_LEARNED) {
        memmove(&s_learned[0], &s_learned[1], sizeof(s_learned[0]) * (MAX_LEARNED - 1));
        s_nlearned--;
    }
    s_learned[s_nlearned++] = (learned_t){.vid = vid, .pid = pid, .cfg = cfg};
    portEXIT_CRITICAL(&s_learn_mux);
    char buf[MAX_LEARNED * 16] = "";
    for (int i = 0; i < s_nlearned; i++) {
        char one[16];
        snprintf(one, sizeof(one), "%s%04x:%04x:%u", i ? " " : "", s_learned[i].vid, s_learned[i].pid, s_learned[i].cfg);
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

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == IP_EVENT_ETH_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        if (e->esp_netif != s_netif) {
            return;
        }
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_state = NET_ETH_UP;
        ESP_LOGI(TAG, "address %s", s_ip);
        if (!s_mdns_registered && mdns_register_netif(s_netif) == ESP_OK) {
            s_mdns_registered = true;
        }
        if (s_mdns_registered) {
            mdns_netif_action(s_netif, MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4);
        }
        net_post_eth(true);
    } else if (id == IP_EVENT_ETH_LOST_IP) {
        const ip_event_got_ip_t *e = data;
        if (e && e->esp_netif != s_netif) {
            return;
        }
        s_ip[0] = 0;
        if (s_state == NET_ETH_UP) {
            s_state = s_link ? NET_ETH_DHCP : NET_ETH_NO_LINK;
        }
        if (s_mdns_registered) {
            mdns_netif_action(s_netif, MDNS_EVENT_DISABLE_IP4);
        }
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
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_ip, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, on_ip, NULL);
    return ESP_OK;
}

static void link_set(bool up)
{
    if (up == s_link) {
        return;
    }
    s_link = up;
    if (up) {
        ESP_LOGI(TAG, "link up%s", s_mbps ? "" : " (speed not reported)");
        s_state = NET_ETH_DHCP;
        esp_netif_action_connected(s_netif, NULL, 0, NULL);
    } else {
        ESP_LOGI(TAG, "link down");
        bool had_ip = s_state == NET_ETH_UP;
        s_ip[0] = 0;
        s_state = s_up ? NET_ETH_NO_LINK : NET_ETH_NONE;
        esp_netif_action_disconnected(s_netif, NULL, 0, NULL);
        if (s_mdns_registered) {
            mdns_netif_action(s_netif, MDNS_EVENT_DISABLE_IP4);
        }
        if (had_ip) {
            net_post_eth(false);    /* now, not after esp_netif's two-minute lost-IP timer */
        }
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

/* Resubmit an IN transfer after it completed, or retire it. */
static void in_done(usb_transfer_t *t, bool ok)
{
    bool again = s_up && (ok || (t->status != USB_TRANSFER_STATUS_NO_DEVICE && t->status != USB_TRANSFER_STATUS_CANCELED &&
                                 t->status != USB_TRANSFER_STATUS_STALL && ++s_rx_errs < 50));
    if (ok) {
        s_rx_errs = 0;
    }
    if (again && usb_host_transfer_submit(t) == ESP_OK) {
        return;
    }
    if (s_up && t->status == USB_TRANSFER_STATUS_STALL) {
        ESP_LOGW(TAG, "endpoint 0x%02x stalled", t->bEndpointAddress);
    }
    atomic_fetch_sub(&s_inflight, 1);
}

static void rx_cb(usb_transfer_t *t)
{
    bool ok = t->status == USB_TRANSFER_STATUS_COMPLETED;
    if (ok && s_up) {
        if (s_f.proto == ETHP_ECM) {
            deliver(t->data_buffer, (size_t)t->actual_num_bytes, NULL);
        } else if (t->actual_num_bytes > 0 && ethp_ncm_parse(t->data_buffer, (size_t)t->actual_num_bytes, deliver, NULL) < 0) {
            s_rx_bad++;
        }
    }
    in_done(t, ok);
}

static void notif_cb(usb_transfer_t *t)
{
    bool ok = t->status == USB_TRANSFER_STATUS_COMPLETED;
    const uint8_t *d = t->data_buffer;
    if (ok && t->actual_num_bytes >= 8 && d[0] == 0xA1) {
        if (d[1] == NOTIF_NETWORK_CONNECTION) {
            ev_t ev = {.type = EV_LINK, .link = (d[2] | d[3] << 8) != 0};
            xQueueSend(s_q, &ev, 0);
        } else if (d[1] == NOTIF_SPEED_CHANGE && t->actual_num_bytes >= 16) {
            uint32_t down = (uint32_t)d[8] | (uint32_t)d[9] << 8 | (uint32_t)d[10] << 16 | (uint32_t)d[11] << 24;
            s_mbps = (int)(down / 1000000u);
        }
    }
    in_done(t, ok);
}

static void tx_cb(usb_transfer_t *t)
{
    if (t->status != USB_TRANSFER_STATUS_COMPLETED) {
        s_tx_drops++;
    }
    xQueueSend(s_tx_free, &t, 0);
    atomic_fetch_sub(&s_inflight, 1);
}

static esp_err_t eth_transmit(void *h, void *buffer, size_t len)
{
    (void)h;
    usb_transfer_t *t = NULL;
    esp_err_t ret = ESP_FAIL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_up || !s_link || xQueueReceive(s_tx_free, &t, pdMS_TO_TICKS(2)) != pdTRUE) {
        goto out;           /* no adapter, no link, or every transfer busy: drop (TCP resends) */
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
    s_ctrl->timeout_ms = 1000;
    xSemaphoreTake(s_ctrl_done, 0);
    if (usb_host_transfer_submit_control(s_client, s_ctrl) != ESP_OK) {
        return ESP_FAIL;
    }
    if (xSemaphoreTake(s_ctrl_done, pdMS_TO_TICKS(3000)) != pdTRUE) {
        /* The host library times control transfers out itself, so this means it is wedged;
         * the transfer cannot be reused, so neither can the device. */
        ESP_LOGE(TAG, "control transfer never completed");
        s_ctrl = NULL;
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
    while (s_tx_free && xQueueReceive(s_tx_free, &t, 0) == pdTRUE) {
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

static void teardown(void)
{
    if (!s_dev) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_up = false;
    xSemaphoreGive(s_lock);
    if (s_link) {
        link_set(false);
    }
    s_state = NET_ETH_NONE;
    s_link_known = false;
    /* Complete everything in flight. A gone device completes its transfers by itself; a
     * present one (bring-up failed half way) needs its endpoints halted and flushed. */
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
    if (atomic_load(&s_inflight) > 0) {
        /* Should not happen. Freeing a transfer the host still owns would corrupt memory:
         * leak it instead, and do not reuse this device. */
        ESP_LOGE(TAG, "%d transfers did not complete; leaking them", atomic_load(&s_inflight));
        s_nrx = 0;
        memset(s_tx, 0, sizeof(s_tx));
        s_notif = NULL;
        atomic_store(&s_inflight, 0);
    }
    for (int i = 0; i < 3; i++) {
        if (eps[i] && (i < 2 ? s_claimed_data : s_claimed_ctrl)) {
            usb_host_endpoint_clear(s_dev, eps[i]);
        }
    }
    if (s_claimed_data) {
        usb_host_interface_release(s_client, s_dev, s_f.data_if);
    }
    if (s_claimed_ctrl) {
        usb_host_interface_release(s_client, s_dev, s_f.ctrl_if);
    }
    s_claimed_data = s_claimed_ctrl = false;
    free_transfers();
    usb_host_device_close(s_client, s_dev);
    s_dev = NULL;
    s_name[0] = 0;
    s_mbps = 0;
    ESP_LOGI(TAG, "adapter released");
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
    s_rx_errs = 0;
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
        goto fail;
    }
    s_claimed_ctrl = true;
    if (usb_host_interface_claim(s_client, dev, s_f.data_if, s_f.data_alt) != ESP_OK) {
        goto fail;
    }
    s_claimed_data = true;

    /* The adapter's own address: in ECM and NCM the host uses the device's MAC as its own,
     * and the adapter's filter passes frames for it. */
    bool own_mac = false;
    if (s_f.mac_str) {
        uint8_t sd[64];
        size_t got = 0;
        if (ctrl(dev, 0x80, USB_B_REQUEST_GET_DESCRIPTOR, (uint16_t)(USB_W_VALUE_DT_STRING << 8 | s_f.mac_str), 0x0409, sd,
                 sizeof(sd), &got) == ESP_OK) {
            own_mac = ethp_parse_mac(sd, got, s_mac);
        }
    }
    if (!own_mac) {
        esp_read_mac(s_mac, ESP_MAC_ETH);
        ESP_LOGW(TAG, "no MAC address from the adapter: using " MACSTR " and a promiscuous filter", MAC2STR(s_mac));
    }

    size_t in_size = 1536;      /* ECM: one frame per transfer, a multiple of 512 */
    if (s_f.proto == ETHP_NCM) {
        uint8_t p[28];
        size_t got = 0;
        if (ctrl(dev, 0xA1, REQ_GET_NTB_PARAMETERS, 0, s_f.ctrl_if, p, sizeof(p), &got) != ESP_OK ||
            !ethp_parse_ntb_params(p, got, &s_ntb)) {
            ESP_LOGE(TAG, "NCM: no usable NTB parameters");
            goto fail;
        }
        in_size = s_ntb.in_max;
        if (in_size > NCM_IN_SIZE) {
            uint8_t sz[4] = {NCM_IN_SIZE & 0xFF, NCM_IN_SIZE >> 8, 0, 0};
            if (ctrl(dev, 0x21, REQ_SET_NTB_INPUT_SIZE, 0, s_f.ctrl_if, sz, 4, NULL) == ESP_OK) {
                in_size = NCM_IN_SIZE;
            } else if (in_size > 16384) {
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
        size_t n = s_f.notify_mps < 16 ? 16 : s_f.notify_mps;
        n = (n + s_f.notify_mps - 1) / s_f.notify_mps * s_f.notify_mps;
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
    xSemaphoreGive(s_lock);
    s_state = NET_ETH_NO_LINK;
    s_link_known = false;
    s_link_deadline = esp_timer_get_time() + (int64_t)LINK_ASSUME_MS * 1000;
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
    ESP_LOGI(TAG, "adapter up, MAC " MACSTR, MAC2STR(s_mac));
    return true;

fail:
    ESP_LOGE(TAG, "could not bring the adapter up");
    teardown();
    return false;
}

static void probe(uint8_t addr)
{
    usb_device_handle_t dev;
    if (s_dev || usb_host_device_open(s_client, addr, &dev) != ESP_OK) {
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
    if (learned_find(vid, pid) == found || s_cycled) {
        ESP_LOGW(TAG, "%04x:%04x still came up in configuration %u: the enumeration filter is not in effect", vid, pid,
                 active);
        return;
    }
    learned_add(vid, pid, (uint8_t)found);
    ESP_LOGW(TAG, "re-enumerating USB-A so %04x:%04x comes up in configuration %d (once per adapter model)", vid, pid,
             found);
    s_cycled = true;
    vTaskDelay(pdMS_TO_TICKS(200));
    if (usb_host_lib_set_root_port_power(false) == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(500));
        usb_host_lib_set_root_port_power(true);
    }
}

static void client_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    ev_t ev = {0};
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        ev.type = EV_NEW_DEV;
        ev.addr = msg->new_dev.address;
    } else {
        ev.type = EV_DEV_GONE;
        ev.dev = msg->dev_gone.dev_hdl;
    }
    xQueueSend(s_q, &ev, 0);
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
        ev_t ev;
        if (xQueueReceive(s_q, &ev, pdMS_TO_TICKS(500)) == pdTRUE) {
            if (ev.type == EV_NEW_DEV) {
                probe(ev.addr);
            } else if (ev.type == EV_DEV_GONE) {
                if (s_dev && ev.dev == s_dev) {
                    ESP_LOGI(TAG, "adapter unplugged");
                    teardown();
                }
            } else if (ev.type == EV_LINK && s_up) {
                s_link_known = true;
                link_set(ev.link != 0);
            }
        }
        if (s_up && !s_link_known && esp_timer_get_time() > s_link_deadline) {
            s_link_known = true;    /* some adapters never notify: assume a link */
            link_set(true);
        }
    }
}

esp_err_t net_eth_start(void)
{
    if (!strcmp(net_mode(), "wifi")) {
        ESP_LOGI(TAG, "net is wifi: USB Ethernet adapters are ignored");
        return ESP_OK;
    }
    s_q = xQueueCreate(8, sizeof(ev_t));
    s_lock = xSemaphoreCreateMutex();
    s_ctrl_done = xSemaphoreCreateBinary();
    s_tx_free = xQueueCreate(TX_N, sizeof(usb_transfer_t *));
    if (!s_q || !s_lock || !s_ctrl_done || !s_tx_free) {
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
    xTaskCreate(worker_task, "eth", 4096, NULL, 5, NULL);
    /* A client hears only of devices that arrive after it registered: look at the ones
     * already there (USB-A is powered before the network starts). */
    uint8_t addrs[8];
    int n = 0;
    if (usb_host_device_addr_list_fill(sizeof(addrs), addrs, &n) == ESP_OK) {
        for (int i = 0; i < n; i++) {
            ev_t ev = {.type = EV_NEW_DEV, .addr = addrs[i]};
            xQueueSend(s_q, &ev, 0);
        }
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
    console_line("learned %s", learned);
    console_ok("eth %s ip %s mbps %d mac " MACSTR " adapter \"%s\" rx %lu tx %lu tx_drop %lu rx_bad %lu", names[s_state],
               s_state == NET_ETH_UP ? s_ip : "-", s_mbps, MAC2STR(s_mac), s_name, (unsigned long)s_rx_frames,
               (unsigned long)s_tx_frames, (unsigned long)s_tx_drops, (unsigned long)s_rx_bad);
}

void net_eth_register_cmds(void)
{
    console_register("eth", "eth [forget]: USB Ethernet adapter status", cmd_eth);
}
