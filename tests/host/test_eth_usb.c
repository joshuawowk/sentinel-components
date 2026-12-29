/*
 * sapp_net's USB Ethernet driver (eth_usb.c, included) with a made-up ECM and a made-up NCM adapter: what a diagnostic
 * app gets from it. The receive hook sees every frame as it came and with no lock held, raw sending shares lwIP's
 * transfers and never waits, and the counters, the MAC address and the link's times are right through unplugging and
 * replugging. All addresses are made up (locally administered MACs, RFC 5737 IPv4).
 */
#include <setjmp.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "t.h"
#include "../../sapp_net/eth_usb.c"

/* ---- time, FreeRTOS: one thread. A lock taken twice, or a wait for something nobody gives, is a hang on the Tab5. */
static int64_t s_now_us = 1000000;
static int s_crit;
int64_t esp_timer_get_time(void) { CHECK(s_crit <= 1); return s_now_us; }
void fake_crit(int by) { s_crit += by; CHECK(s_crit == 0 || s_crit == 1); }
static SemaphoreHandle_t new_sem(int count) { SemaphoreHandle_t s = calloc(1, sizeof(*s)); s->count = count; return s; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return new_sem(1); }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return new_sem(0); }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    CHECK(s_crit == 0);
    if (!s->count) {
        if (wait == portMAX_DELAY) {
            printf("FAIL: a lock is taken twice\n");
            exit(1);
        }
        return pdFALSE;
    }
    s->count = 0;
    return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { s->count = 1; return pdTRUE; }
static bool locks_free(void) { return s_lock->count == 1 && s_tell_lock->count == 1 && s_crit == 0; }

struct fake_queue { unsigned cap, n; void *item[32]; };
QueueHandle_t xQueueCreate(unsigned n, unsigned size)
{
    CHECK(size == sizeof(void *) && n <= 32);
    QueueHandle_t q = calloc(1, sizeof(*q));
    q->cap = n;
    return q;
}
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    CHECK(wait == 0);
    if (q->n == q->cap) {
        return pdFALSE;
    }
    memcpy(&q->item[q->n++], item, sizeof(void *));
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    CHECK(wait == 0);
    if (!q->n) {
        return pdFALSE;
    }
    memcpy(item, &q->item[0], sizeof(void *));
    memmove(&q->item[0], &q->item[1], --q->n * sizeof(void *));
    return pdTRUE;
}
static void (*s_worker_fn)(void *);
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, unsigned prio, TaskHandle_t *out)
{
    (void)stack, (void)arg, (void)prio;
    if (!strcmp(name, "eth")) {
        s_worker_fn = fn;
    }
    if (out) {
        *out = &s_worker_fn;
    }
    return pdPASS;
}
void vTaskDelay(TickType_t t) { s_now_us += (int64_t)t * 1000; }
void xTaskNotifyGive(TaskHandle_t t) { (void)t; }
/* One turn of the worker's endless loop: the second wait leaves it. */
static jmp_buf s_turn;
static int s_waits;
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait)
{
    (void)clear, (void)wait;
    if (s_waits++) {
        longjmp(s_turn, 1);
    }
    return 1;
}
static void worker(void)
{
    s_waits = 0;
    if (!setjmp(s_turn)) {
        s_worker_fn(NULL);
    }
    CHECK(locks_free());
}

/* ---- the rest of ESP-IDF, sapp_core and net.c */
static bool s_no_mem;
void *heap_caps_malloc_prefer(size_t size, size_t n, ...) { (void)n; CHECK(s_crit == 0); return s_no_mem ? NULL : malloc(size); }
void heap_caps_free(void *p) { free(p); }
esp_err_t esp_read_mac(uint8_t *mac, int type)
{
    CHECK(type == ESP_MAC_ETH);
    memcpy(mac, "\x02\x00\x00\x00\x00\xee", 6);
    return ESP_OK;
}
static void (*s_on_ip)(void *, esp_event_base_t, int32_t, void *);
esp_err_t esp_event_handler_register(esp_event_base_t b, int32_t id, void (*fn)(void *, esp_event_base_t, int32_t, void *), void *arg)
{
    (void)b, (void)id, (void)arg;
    s_on_ip = fn;
    return ESP_OK;
}
struct esp_netif_obj { esp_netif_driver_ifconfig_t drv; uint8_t mac[6]; int connected; };
static struct esp_netif_obj s_fake_netif;
esp_netif_t *esp_netif_new(const esp_netif_config_t *c) { CHECK(c->base->route_prio == 150); return &s_fake_netif; }
esp_err_t esp_netif_attach(esp_netif_t *n, void *d) { return ((esp_netif_driver_base_t *)d)->post_attach(n, d); }
esp_err_t esp_netif_set_driver_config(esp_netif_t *n, const esp_netif_driver_ifconfig_t *c) { n->drv = *c; return ESP_OK; }
esp_err_t esp_netif_set_hostname(esp_netif_t *n, const char *h) { (void)n, (void)h; return ESP_OK; }
esp_err_t esp_netif_set_mac(esp_netif_t *n, uint8_t *mac) { memcpy(n->mac, mac, 6); return ESP_OK; }
void esp_netif_action_start(void *n, const char *b, int32_t id, void *d) { (void)n, (void)b, (void)id, (void)d; }
void esp_netif_action_connected(void *n, const char *b, int32_t id, void *d)
{
    (void)b, (void)id, (void)d;
    CHECK(locks_free());        /* it waits for lwIP's thread, which may be in eth_transmit() */
    ((esp_netif_t *)n)->connected = 1;
}
void esp_netif_action_disconnected(void *n, const char *b, int32_t id, void *d)
{
    (void)b, (void)id, (void)d;
    CHECK(locks_free());
    ((esp_netif_t *)n)->connected = 0;
}
esp_err_t mdns_register_netif(esp_netif_t *n) { (void)n; return ESP_OK; }
esp_err_t mdns_netif_action(esp_netif_t *n, int a) { (void)n, (void)a; return ESP_OK; }
bool cfg_get_str(const char *key, char *out, size_t len) { (void)key, (void)len; out[0] = 0; return false; }
esp_err_t cfg_set_str(const char *key, const char *val) { (void)key, (void)val; return ESP_OK; }
const char *net_mode(void) { return "auto"; }
const char *net_hostname(void) { return "tab5"; }
bool net_post_eth(bool up) { (void)up; return true; }
static char s_con[512];
static console_fn_t s_cmd;
void console_register(const char *name, const char *help, console_fn_t fn) { (void)name, (void)help; s_cmd = fn; }
static void con(const char *fmt, va_list ap) { size_t n = strlen(s_con); vsnprintf(s_con + n, sizeof(s_con) - n, fmt, ap); }
void console_ok(const char *fmt, ...) { va_list ap; va_start(ap, fmt); con(fmt, ap); va_end(ap); }
void console_line(const char *fmt, ...) { va_list ap; va_start(ap, fmt); con(fmt, ap); va_end(ap); }

/* ---- the adapters and the USB host library */
#define EP_IN 0x81
#define EP_OUT 0x02
#define EP_NOTIFY 0x83
#define CFG(sub, extra_total, ...) { 9, 2, 71 + (extra_total), 0, 2, 1, 0, 0x80, 50, \
    9, 4, 0, 0, 1, 2, sub, 0, 0,   5, 0x24, 6, 0, 1,   13, 0x24, 0x0f, 4, 0, 0, 0, 0, 0xea, 5, 0, 0, 0, __VA_ARGS__ \
    7, 5, EP_NOTIFY, 3, 16, 0, 9, \
    9, 4, 1, 0, 0, 0x0a, 0, 0, 0,   9, 4, 1, 1, 2, 0x0a, 0, 0, 0,   7, 5, EP_IN, 2, 0, 2, 0,   7, 5, EP_OUT, 2, 0, 2, 0 }
static const uint8_t ECM_CFG[] = CFG(6, 4, );
static const uint8_t NCM_CFG[] = CFG(0x0d, 10, 6, 0x24, 0x1a, 0, 1, 0,);
struct fake_dev { usb_device_desc_t dd; const uint8_t *cfg; const char *mac; };
static struct fake_dev s_ecm = {{0x1234, 1, 0, 1}, ECM_CFG, "020000000001"};
static struct fake_dev s_ncm = {{0x1234, 2, 0, 1}, NCM_CFG, "020000000002"};
static struct fake_dev s_nomac = {{0x1234, 3, 0, 1}, ECM_CFG, "zz"};
static struct fake_dev *s_plugged;
static int s_open;                                  /* devices open */
static int s_filter = -1, s_alt = -1, s_live;       /* the packet filter, the alternate setting, transfers allocated */
static usb_transfer_t *s_pend[64];
static int s_npend;
static int pending(uint8_t ep) { int n = 0; for (int i = 0; i < s_npend; i++) { n += s_pend[i]->bEndpointAddress == ep; } return n; }

esp_err_t usb_host_client_register(const usb_host_client_config_t *c, usb_host_client_handle_t *out) { (void)c; *out = &s_plugged; return ESP_OK; }
esp_err_t usb_host_client_handle_events(usb_host_client_handle_t c, TickType_t w) { (void)c, (void)w; return ESP_OK; }
esp_err_t usb_host_lib_set_root_port_power(bool on) { (void)on; return ESP_OK; }
esp_err_t usb_host_device_addr_list_fill(int n, uint8_t *l, int *out) { CHECK(n >= 1); l[0] = 5; *out = s_plugged != NULL; return ESP_OK; }
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t a, usb_device_handle_t *out) { (void)c, (void)a; *out = s_plugged; s_open += s_plugged != NULL; return s_plugged ? ESP_OK : ESP_FAIL; }
esp_err_t usb_host_device_close(usb_host_client_handle_t c, usb_device_handle_t d) { (void)c, (void)d; CHECK(s_npend == 0); s_open--; return ESP_OK; }
esp_err_t usb_host_device_info(usb_device_handle_t d, usb_device_info_t *out) { (void)d; out->str_desc_product = NULL; return ESP_OK; }
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out) { *out = &d->dd; return ESP_OK; }
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out) { *out = (const void *)d->cfg; return ESP_OK; }
esp_err_t usb_host_get_config_desc(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t n, const usb_config_desc_t **out) { (void)c, (void)d, (void)n, (void)out; return ESP_FAIL; }
esp_err_t usb_host_free_config_desc(const usb_config_desc_t *d) { (void)d; return ESP_OK; }
static int s_taken, s_taken_itf, s_claims;      /* another driver has interface s_taken_itf for the next s_taken claims */
esp_err_t usb_host_interface_claim(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t i, uint8_t a)
{
    (void)c, (void)d, (void)a;
    if (s_taken && i == s_taken_itf) {
        s_taken--;
        s_claims++;
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}
esp_err_t usb_host_interface_release(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t i) { (void)c, (void)d, (void)i; return ESP_OK; }
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d, uint8_t ep) { (void)d, (void)ep; return ESP_OK; }
static int s_refused;
esp_err_t usb_host_endpoint_clear(usb_device_handle_t d, uint8_t ep)
{
    /* the driver is between two states here (recovering or going down): a raw frame is refused, without a wait */
    static const uint8_t f[60];
    (void)d, (void)ep;
    s_refused += net_eth_send_raw(f, sizeof(f)) != ESP_OK;
    CHECK(pending(EP_OUT) == 0);
    return ESP_OK;
}
esp_err_t usb_host_transfer_alloc(size_t size, int isoc, usb_transfer_t **out)
{
    (void)isoc;
    *out = calloc(1, sizeof(**out));
    (*out)->data_buffer = malloc(size);
    (*out)->data_buffer_size = size;
    s_live++;
    return ESP_OK;
}
esp_err_t usb_host_transfer_free(usb_transfer_t *t)
{
    if (t) {
        for (int i = 0; i < s_npend; i++) {
            CHECK(s_pend[i] != t);
        }
        free(t->data_buffer);
        free(t);
        s_live--;
    }
    return ESP_OK;
}
esp_err_t usb_host_transfer_submit(usb_transfer_t *t) { s_pend[s_npend++] = t; return ESP_OK; }
/* The oldest transfer on an endpoint, off the list; NULL when there is none. */
static usb_transfer_t *take(uint8_t ep)
{
    for (int i = 0; i < s_npend; i++) {
        usb_transfer_t *t = s_pend[i];
        if (t->bEndpointAddress == ep) {
            memmove(&s_pend[i], &s_pend[i + 1], (size_t)(--s_npend - i) * sizeof(s_pend[0]));
            return t;
        }
    }
    return NULL;
}
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d, uint8_t ep)
{
    (void)d;
    for (usb_transfer_t *t; (t = take(ep));) {
        t->status = USB_TRANSFER_STATUS_CANCELED;
        t->callback(t);
    }
    return ESP_OK;
}
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t c, usb_transfer_t *t)
{
    (void)c;
    usb_setup_packet_t sp;
    memcpy(&sp, t->data_buffer, sizeof(sp));
    uint8_t *d = t->data_buffer + 8;
    t->status = USB_TRANSFER_STATUS_COMPLETED;
    t->actual_num_bytes = 8;
    if (sp.bRequest == USB_B_REQUEST_GET_DESCRIPTOR) {
        const char *m = s_plugged->mac;
        d[0] = (uint8_t)(2 + 2 * strlen(m));
        d[1] = 3;
        for (size_t i = 0; m[i]; i++) {
            d[2 + 2 * i] = (uint8_t)m[i];
            d[3 + 2 * i] = 0;
        }
        t->actual_num_bytes += d[0];
    } else if (sp.bRequest == REQ_GET_NTB_PARAMETERS) {
        static const uint8_t P[28] = {28, 0, 1, 0, 0, 8, 0, 0, 4, 0, 0, 0, 4, 0, 0, 0, 0, 8, 0, 0, 4, 0, 2, 0, 4, 0, 0, 0};
        memcpy(d, P, sizeof(P));                /* blocks of 2048 bytes each way; frames at 4n + 2 */
        t->actual_num_bytes += (int)sizeof(P);
    } else if (sp.bRequest == REQ_SET_ETH_PACKET_FILTER) {
        s_filter = sp.wValue;
    } else if (sp.bRequest == USB_B_REQUEST_SET_INTERFACE) {
        s_alt = sp.wValue;
    }
    t->callback(t);
    return ESP_OK;
}

/* ---- what the tests do to an adapter */
static void plug(struct fake_dev *d)
{
    s_plugged = d;
    client_cb(&(usb_host_client_event_msg_t){.event = USB_HOST_CLIENT_EVENT_NEW_DEV, .new_dev = {5}}, NULL);
    worker();
}
static void unplug(void)
{
    client_cb(&(usb_host_client_event_msg_t){.event = USB_HOST_CLIENT_EVENT_DEV_GONE, .dev_gone = {s_plugged}}, NULL);
    worker();
    s_plugged = NULL;
    CHECK(s_live == 0 && s_npend == 0);
}
static void arrives(uint8_t ep, const uint8_t *data, size_t len)
{
    usb_transfer_t *t = take(ep);
    CHECK(t != NULL);
    if (t) {
        CHECK(len <= t->data_buffer_size);
        memcpy(t->data_buffer, data, len);
        t->actual_num_bytes = (int)len;
        t->status = USB_TRANSFER_STATUS_COMPLETED;
        t->callback(t);
    }
}
static void link_says(int up)
{
    const uint8_t n[8] = {0xA1, NOTIF_NETWORK_CONNECTION, (uint8_t)up};
    arrives(EP_NOTIFY, n, sizeof(n));
    worker();
}
static net_eth_counters_t counters(void) { net_eth_counters_t c; net_eth_counters(&c); return c; }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void fill(uint8_t *f, size_t len, uint8_t seed) { for (size_t i = 0; i < len; i++) { f[i] = (uint8_t)(seed + i * 7); } }

/* ---- the hook and lwIP: what each got, and in which order */
static struct { uint8_t f[1600]; size_t len; int n, order; void *ctx; } s_hooked, s_lwip;
static int s_order;
static bool s_unhook_inside;
static void hook(const uint8_t *frame, size_t len, void *ctx)
{
    CHECK(locks_free());        /* an app's own lock, or a call back into this API, must not deadlock */
    if (s_unhook_inside) {
        net_eth_set_rx_hook(NULL, NULL);
    }
    memcpy(s_hooked.f, frame, len);
    s_hooked.len = len;
    s_hooked.ctx = ctx;
    s_hooked.n++;
    s_hooked.order = ++s_order;
}
esp_err_t esp_netif_receive(esp_netif_t *n, void *buffer, size_t len, void *eb)
{
    (void)eb;
    CHECK(locks_free());
    memcpy(s_lwip.f, buffer, len);
    s_lwip.len = len;
    s_lwip.n++;
    s_lwip.order = ++s_order;
    n->drv.driver_free_rx_buffer(n->drv.handle, buffer);
    return ESP_OK;
}

static void test_before_an_adapter(void)
{
    uint8_t f[60] = {0}, mac[6];
    CHECK(net_eth_send_raw(f, sizeof(f)) == ESP_ERR_INVALID_STATE);     /* also before net_eth_start() */
    CHECK(net_eth_netif() == NULL);
    net_eth_mac(mac);
    CHECK(!memcmp(mac, "\0\0\0\0\0\0", 6));
    CHECK(counters().link_changes == 0 && counters().link_changed_us == 0 && !counters().link_assumed);
    CHECK(net_eth_start() == ESP_OK);
    CHECK(net_eth_send_raw(f, sizeof(f)) == ESP_ERR_INVALID_STATE);
    CHECK(counters().tx_drops == 0);
}

static void test_link(void)
{
    uint8_t f[60] = {0}, mac[6];
    plug(&s_ecm);
    CHECK(net_eth_state() == NET_ETH_NO_LINK && net_eth_netif() == &s_fake_netif);
    CHECK(s_filter == (FILTER_DIRECTED | FILTER_BROADCAST | FILTER_ALL_MULTICAST) && s_alt == 1);
    net_eth_mac(mac);
    CHECK(!memcmp(mac, "\x02\0\0\0\0\x01", 6) && !memcmp(s_fake_netif.mac, mac, 6));
    CHECK(net_eth_send_raw(f, sizeof(f)) == ESP_ERR_INVALID_STATE);     /* no link */
    CHECK(counters().link_changes == 0);
    s_now_us = 5000000;
    link_says(1);
    CHECK(net_eth_state() == NET_ETH_DHCP && s_fake_netif.connected);
    CHECK(counters().link_changes == 1 && counters().link_changed_us == 5000000 && !counters().link_assumed);
    s_now_us = 9000000;
    link_says(1);                       /* said again, as CDC adapters do: nothing changed */
    CHECK(counters().link_changes == 1 && counters().link_changed_us == 5000000);
    link_says(0);
    CHECK(net_eth_state() == NET_ETH_NO_LINK && counters().link_changes == 2 && counters().link_changed_us == 9000000);
    s_now_us = 9500000;
    link_says(1);
    CHECK(counters().link_changes == 3 && counters().link_changed_us == 9500000);
    ip_event_got_ip_t ip = {{{0x0a0200c0}}, &s_fake_netif};             /* 192.0.2.10 */
    s_on_ip(NULL, IP_EVENT, IP_EVENT_ETH_GOT_IP, &ip);
    CHECK(net_eth_state() == NET_ETH_UP);
}

static void test_hook(void)
{
    static const size_t LEN[] = {14, 15, 60, 64, 511, 512, 513, 1024, 1514, 1518, 1522, 1536};
    static uint8_t f[1700];
    int ctx;
    net_eth_counters_t c0 = counters();
    net_eth_set_rx_hook(hook, &ctx);
    for (unsigned i = 0; i < sizeof(LEN) / sizeof(LEN[0]); i++) {
        fill(f, LEN[i], (uint8_t)i);
        arrives(EP_IN, f, LEN[i]);
        CHECK(s_hooked.n == (int)i + 1 && s_hooked.ctx == &ctx);
        CHECK(s_hooked.len == LEN[i] && !memcmp(s_hooked.f, f, LEN[i]));
        CHECK(s_lwip.n == (int)i + 1 && s_lwip.len == LEN[i] && !memcmp(s_lwip.f, f, LEN[i]));
        CHECK(s_hooked.order < s_lwip.order);                           /* before lwIP */
    }
    CHECK(counters().rx_frames == c0.rx_frames + 12 && counters().rx_bad == c0.rx_bad);
    CHECK(pending(EP_IN) == RX_ECM_N);                                  /* every transfer went back */
    /* too short or too long to be a frame: neither sees it */
    int n = s_hooked.n;
    arrives(EP_IN, f, 0);
    arrives(EP_IN, f, 13);
    deliver(f, 1601, NULL);
    CHECK(s_hooked.n == n && s_lwip.n == n && counters().rx_bad == c0.rx_bad + 3);
    /* no memory for lwIP's copy: the hook has the frame all the same */
    s_no_mem = true;
    arrives(EP_IN, f, 60);
    s_no_mem = false;
    CHECK(s_hooked.n == n + 1 && s_lwip.n == n && counters().rx_bad == c0.rx_bad + 4);
    /* a flood: every frame once, no transfer lost */
    for (int i = 0; i < 5000; i++) {
        arrives(EP_IN, f, 60);
    }
    CHECK(s_hooked.n == n + 5001 && s_lwip.n == n + 5000 && pending(EP_IN) == RX_ECM_N);
    /* taken off from inside, then not called again */
    s_unhook_inside = true;
    arrives(EP_IN, f, 60);
    s_unhook_inside = false;
    arrives(EP_IN, f, 60);
    CHECK(s_hooked.n == n + 5002 && s_lwip.n == n + 5002);
}

static void test_send(void)
{
    uint8_t f[1600];
    net_eth_counters_t c0 = counters();
    CHECK(net_eth_send_raw(NULL, 60) == ESP_ERR_INVALID_SIZE && net_eth_send_raw(f, 13) == ESP_ERR_INVALID_SIZE &&
          net_eth_send_raw(f, 1515) == ESP_ERR_INVALID_SIZE);
    static const size_t LEN[] = {14, 60, 512, 1024, 1514};
    for (unsigned i = 0; i < sizeof(LEN) / sizeof(LEN[0]); i++) {
        uint8_t want[1600];
        fill(f, LEN[i], (uint8_t)i);
        memcpy(want, f, LEN[i]);
        CHECK(net_eth_send_raw(f, LEN[i]) == ESP_OK);
        memset(f, 0xEE, sizeof(f));                                     /* the frame was copied */
        usb_transfer_t *t = take(EP_OUT);
        CHECK(t && t->num_bytes == (int)LEN[i] && !memcmp(t->data_buffer, want, LEN[i]));
        CHECK((t->flags & USB_TRANSFER_FLAG_ZERO_PACK) == (LEN[i] % 512 ? 0 : USB_TRANSFER_FLAG_ZERO_PACK));
        t->status = USB_TRANSFER_STATUS_COMPLETED;
        t->callback(t);
    }
    CHECK(counters().tx_frames == c0.tx_frames + 5 && counters().tx_drops == c0.tx_drops);
    /* lwIP and the app share the transfers: with all in use a frame is dropped and counted, at once */
    for (int i = 0; i < TX_N; i++) {
        CHECK((i % 2 ? net_eth_send_raw(f, 60) : s_fake_netif.drv.transmit(NULL, f, 60)) == ESP_OK);
    }
    int64_t t0 = s_now_us;
    CHECK(net_eth_send_raw(f, 60) == ESP_FAIL && s_fake_netif.drv.transmit(NULL, f, 60) == ESP_FAIL && s_now_us == t0);
    CHECK(counters().tx_drops == c0.tx_drops + 2 && pending(EP_OUT) == TX_N);
    usb_transfer_t *t = take(EP_OUT);
    t->status = USB_TRANSFER_STATUS_COMPLETED;
    t->callback(t);
    CHECK(net_eth_send_raw(f, 60) == ESP_OK);
    /* a halted endpoint: nothing is sent until the worker has restarted the transfers, then both ways work */
    net_eth_set_rx_hook(hook, NULL);
    int n = s_hooked.n;
    t = take(EP_IN);
    t->status = USB_TRANSFER_STATUS_ERROR;
    t->callback(t);
    s_refused = 0;
    worker();
    CHECK(s_refused == 3);
    CHECK(counters().recoveries == c0.recoveries + 1 && pending(EP_OUT) == 0 && pending(EP_IN) == RX_ECM_N);
    arrives(EP_IN, f, 60);
    CHECK(s_hooked.n == n + 1 && net_eth_send_raw(f, 60) == ESP_OK);
}

static void test_unplug_and_ncm(void)
{
    uint8_t f[3][1514], ntb[2048] = {0}, mac[6];
    net_eth_counters_t c0 = counters();
    s_now_us = 20000000;
    unplug();
    CHECK(net_eth_state() == NET_ETH_NONE && net_eth_send_raw(f[0], 60) == ESP_ERR_INVALID_STATE);
    CHECK(counters().link_changes == c0.link_changes + 1 && counters().link_changed_us == 20000000);
    CHECK(counters().rx_frames == c0.rx_frames && counters().tx_frames == c0.tx_frames);
    plug(&s_ncm);                       /* the hook stays through a change of adapters */
    link_says(1);
    net_eth_mac(mac);
    CHECK(!memcmp(mac, "\x02\0\0\0\0\x02", 6));
    /* one block with three frames */
    static const size_t L[3] = {60, 700, 61};
    size_t at = 64;
    memcpy(ntb, "NCMH\x0c\0\0\0", 8);
    memcpy(ntb + 12, "NCM0\x18\0\0\0", 8);
    ntb[10] = 12;
    for (int i = 0; i < 3; i++) {
        fill(f[i], L[i], (uint8_t)(50 + i));
        put16(ntb + 20 + 4 * i, (uint16_t)at);
        put16(ntb + 22 + 4 * i, (uint16_t)L[i]);
        memcpy(ntb + at, f[i], L[i]);
        at += (L[i] + 3) & ~(size_t)3;
    }
    put16(ntb + 8, (uint16_t)at);
    int n = s_hooked.n, m = s_lwip.n;
    arrives(EP_IN, ntb, at);
    CHECK(s_hooked.n == n + 3 && s_lwip.n == m + 3 && s_hooked.len == 61 && !memcmp(s_hooked.f, f[2], 61));
    /* broken blocks: cut off anywhere, a wrong signature, a frame that points outside. Never read past the end. */
    uint32_t bad = counters().rx_bad;
    for (size_t cut = 0; cut < at; cut++) {
        uint8_t *exact = malloc(cut ? cut : 1);
        memcpy(exact, ntb, cut);
        ethp_ncm_parse(exact, cut, deliver, NULL);
        free(exact);
    }
    ntb[0] = 'X';
    n = s_hooked.n;
    arrives(EP_IN, ntb, at);
    CHECK(s_hooked.n == n && counters().rx_bad > bad);
    ntb[0] = 'N';
    put16(ntb + 20, 0xfff0);
    arrives(EP_IN, ntb, at);
    CHECK(s_hooked.n <= n + 2);
    /* a raw frame goes out in a block of its own, whole */
    CHECK(net_eth_send_raw(f[1], 700) == ESP_OK);
    usb_transfer_t *t = take(EP_OUT);
    size_t got = 0;
    if (t) {
        size_t off = (size_t)(t->data_buffer[20] | t->data_buffer[21] << 8);
        got = (size_t)(t->data_buffer[22] | t->data_buffer[23] << 8);
        CHECK(off % 4 == 2 && off + got == (size_t)t->num_bytes && !memcmp(t->data_buffer + off, f[1], 700));
        t->status = USB_TRANSFER_STATUS_COMPLETED;
        t->callback(t);
    }
    CHECK(got == 700);
    link_says(0);
    uint32_t ch = counters().link_changes;
    unplug();                           /* the link was down already: not one more change */
    CHECK(counters().link_changes == ch);
}

/* An adapter that has no MAC address and never says whether there is a link. */
static void test_silent_adapter(void)
{
    uint8_t mac[6];
    uint32_t ch = counters().link_changes;
    plug(&s_nomac);
    CHECK(s_filter & FILTER_PROMISCUOUS);
    net_eth_mac(mac);
    CHECK(!memcmp(mac, "\x02\0\0\0\0\xee", 6));
    worker();
    CHECK(net_eth_state() == NET_ETH_NO_LINK && !counters().link_assumed);
    s_now_us += (int64_t)LINK_ASSUME_MS * 1000 + 1;
    worker();
    CHECK(net_eth_state() == NET_ETH_DHCP && counters().link_assumed && counters().link_changes == ch + 1);
    s_con[0] = 0;
    net_eth_register_cmds();
    s_cmd(1, NULL);
    CHECK(strstr(s_con, "assumed up") && strstr(s_con, "last 0 s ago") && strstr(s_con, "eth dhcp"));
    link_says(1);                       /* it does speak after all */
    CHECK(!counters().link_assumed && counters().link_changes == ch + 1);
    unplug();
    plug(&s_nomac);
    s_now_us += (int64_t)LINK_ASSUME_MS * 1000 + 1;
    worker();
    CHECK(counters().link_assumed);
    unplug();                           /* without an adapter nothing is assumed */
    s_con[0] = 0;
    s_cmd(1, NULL);
    CHECK(!counters().link_assumed && !strstr(s_con, "assumed") && strstr(s_con, "eth none"));
}

/* Another driver of the app has one of the adapter's interfaces when it arrives. */
static void test_interfaces_taken(void)
{
    for (int itf = 0; itf < 2; itf++) {
        s_taken_itf = itf;
        s_taken = 3;                    /* it lets go after the third look */
        s_claims = 0;
        plug(&s_ecm);
        CHECK(net_eth_state() == NET_ETH_NONE && s_claims == 1 && s_open == 0 && s_live == 0);
        CHECK(counters().adapter_taken && !counters().needs_restart);
        worker();                       /* not before a second has passed */
        CHECK(s_claims == 1);
        for (int i = 0; i < 3; i++) {
            s_now_us += BUSY_WAIT_US;
            worker();
        }
        CHECK(net_eth_state() == NET_ETH_NO_LINK && s_claims == 3 && s_open == 1);
        CHECK(!counters().adapter_taken);
        link_says(1);
        CHECK(net_eth_state() == NET_ETH_DHCP);
        unplug();
        CHECK(s_open == 0);
    }
    s_taken = 1000;                     /* it never lets go: a few tries, then no more */
    s_claims = 0;
    plug(&s_ecm);
    for (int i = 0; i < 30; i++) {
        s_now_us += BUSY_WAIT_US;
        worker();
    }
    CHECK(s_claims == 1 + BUSY_TRIES && s_open == 0 && s_live == 0);
    CHECK(counters().adapter_taken);    /* still, long after the last try */
    s_con[0] = 0;
    s_cmd(1, NULL);
    CHECK(strstr(s_con, "another driver has the adapter"));
    s_plugged = NULL;                   /* pulled: no event tells the driver, it had closed the device */
    worker();
    CHECK(!counters().adapter_taken);
    s_taken = 0;
    plug(&s_ecm);                       /* a replug works again */
    CHECK(net_eth_state() == NET_ETH_NO_LINK);
    unplug();
    s_taken = 1;                        /* the adapter leaves before the second look */
    plug(&s_ecm);
    s_plugged = NULL;
    s_now_us += BUSY_WAIT_US;
    worker();
    s_plugged = &s_ecm;
    s_now_us += BUSY_WAIT_US;
    worker();
    CHECK(net_eth_state() == NET_ETH_NONE && s_open == 0);
    s_plugged = NULL;
}

int main(void)
{
    test_before_an_adapter();
    test_link();
    test_hook();
    test_send();
    test_unplug_and_ncm();
    test_silent_adapter();
    test_interfaces_taken();
    free(s_lock), free(s_tell_lock), free(s_ctrl_done), free(s_tx_free);
    return DONE();
}
