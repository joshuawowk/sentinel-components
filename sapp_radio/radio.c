/* sapp_radio: the link to the C5 radio service, over a UART or USB (sapp_radio.h). */
#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "gfx.h"
#include "gfx_theme.h"
#include "lvgl.h"
#include "radio_priv.h"
#include "radio_route.h"
#include "radio_share.h"
#include "radio_wifi_priv.h"
#include "radio_txlog.h"
#include "sapp_console.h"
#include "sapp_radio.h"
#include "sapp_radio_wifi.h"
#include "sapp_settings.h"
#include "sapp_usbserial.h"
#include "srp_client.h"

static const char *TAG = "radio";

#define CONNECT_RETRY_MS 2000u
#define LOCK_SLACK_MS    200u
#define FAILS_TO_DROP    2
#define USB_RETRY_MS     500u   /* how often a closed USB link looks for the C5 */
#define USB_RX_BUF       8192u
#define ROUTE_TASK_STACK 6144u  /* the searching link task also opens ports and saves a setting */
#define GROVE_UART       1      /* the Grove port: UART1, TX G53, RX G54 */
#define GROVE_TX_GPIO    53
#define GROVE_RX_GPIO    54

static srp_client_t *s_cl;
static SemaphoreHandle_t s_lock;
static radio_cfg_t s_cfg;
static volatile bool s_up;
static volatile bool s_restarted;   /* the C5 announced a start */
static srp_hello_t s_hello;
static volatile uint32_t s_caps;       /* s_hello.caps, read without the lock (radio_caps()) */
static radio_event_cb_t s_cb;
static void *s_cb_ctx;
static char s_err[64];
static int s_fails;
static uint32_t s_last_tx;
static volatile int s_want;             /* tasks waiting for the lock: the link task steps aside */
static TaskHandle_t s_holder;           /* who holds the lock (events run inside it) */
static uint8_t s_region_want = SRP_REGION_US_CA;   /* from the settings (radio_region) */
static bool s_sold;                     /* the launcher marks the unit as sold (radio_sold) */
static volatile uint8_t s_region;       /* in force on the C5, as last set or reported */
static volatile uint32_t s_link_gen;    /* connects so far (radio_priv.h) */
static bool s_banner_timer;
static lv_obj_t *s_banner;              /* RADIO_LAB_BANNER, on LVGL's system layer */
/* Sharing the C5 with sapp_net (radio_share.h). s_share changes under s_share_lock, which sapp_net's
 * side also holds around each step that drives the C5 (radio_share_begin()), so an app's claim
 * waits for that step and the app's own mode comes after it. */
static rshare_t s_share;
static SemaphoreHandle_t s_share_lock;
static void (*s_claim_cb)(void *ctx);
static void *s_claim_ctx;
/* The route (radio_init_route()). s_search: the link task looks for the C5 (radio_route.h) and
 * opens and closes the links itself, under s_lock. */
static volatile bool s_search;
static rroute_in_t s_in;
static uint32_t s_want_baud;
static volatile uint8_t s_tried;        /* RROUTE_BIT()s of the last finished look that found no C5 */
static volatile uint8_t s_found;        /* radio_route_t while the C5 answers under s_search */
static bool s_uart_open;
static uint8_t s_usb_addr;              /* 0: any adapter with s_cfg's VID:PID */
static int64_t s_usb_from_ms;           /* the search's USB host started (the wait for adapters) */
static bool s_usb_failed;               /* it did not: not tried again */
static rroute_quiet_t s_quiet;          /* link task only */
static volatile bool s_quiet_reset;     /* the user picked a route */
static bool s_grove_ok, s_no_mbus;      /* as radio_init_route() was told */
static bool s_for_share;                /* radio_init_shared(): the app may ask for a search later */
static radio_route_t read_setting(int old, bool *store, radio_route_t *ignored);

static bool take_lock(TickType_t wait)
{
    if (s_holder == xTaskGetCurrentTaskHandle()) {
        return false;                   /* from an event callback: it already holds the lock */
    }
    __atomic_add_fetch(&s_want, 1, __ATOMIC_SEQ_CST);
    bool ok = xSemaphoreTake(s_lock, wait) == pdTRUE;
    __atomic_sub_fetch(&s_want, 1, __ATOMIC_SEQ_CST);
    if (ok) {
        s_holder = xTaskGetCurrentTaskHandle();
    }
    return ok;
}

static void give_lock(void)
{
    s_holder = NULL;
    xSemaphoreGive(s_lock);
}

static bool flow_wired(void)
{
    return s_cfg.link == RADIO_LINK_UART && s_cfg.rts_gpio >= 0 && s_cfg.cts_gpio >= 0;
}

static bool on_usb(void)
{
    return s_cfg.link == RADIO_LINK_USB;
}

/* The C5's own USB-Serial-JTAG (303a:1001) has no line rate. A USB-UART bridge in front of the
 * C5's UART0 (the Waveshare kit's CH343, say) does: there the link changes rate as on the UART,
 * the bridge's line coding following the C5's. */
static volatile bool s_usb_open;
static usbser_port_t s_usb_port;
static uint32_t s_usb_token;            /* names our open of sapp_usbserial's one port */

static bool usb_is_jtag(void)
{
    /* With RADIO_USB_ANY the port found decides; before one is open, a bridge is assumed. */
    uint16_t vid = s_usb_open ? s_usb_port.vid : s_cfg.usb_vid, pid = s_usb_open ? s_usb_port.pid : s_cfg.usb_pid;
    return vid == 0x303a && pid == 0x1001;
}

static bool has_rate(void)
{
    return !on_usb() || !usb_is_jtag();
}

/* --- USB: the C5's USB-Serial-JTAG through sapp_usbserial --- */
static StreamBufferHandle_t s_usb_rx;   /* written by the USB driver's task, read under s_lock */
static volatile bool s_usb_lost;        /* set by the driver; the reader closes the port */
static uint32_t s_usb_next_try;
static uint32_t s_usb_dropped;

static void usb_rx(const uint8_t *data, size_t len, void *arg)
{
    (void)arg;
    size_t n = xStreamBufferSend(s_usb_rx, data, len, 0);
    s_usb_dropped += (uint32_t)(len - n);
}

static void usb_lost(void *arg)
{
    (void)arg;
    s_usb_lost = true;
}

static uint32_t io_now(void *ctx);

/* Closes the port if it is still ours; the app's own is left open. */
static void usb_drop(void)
{
    if (usbser_lock_token(s_usb_token)) {
        usbser_close();
        usbser_unlock();
    }
    s_usb_open = false;
}

/* One port of the list, for rshare_usb_open(). */
static rshare_open_t usb_open_port(int i, void *ctx)
{
    const usbser_port_t *p = (const usbser_port_t *)ctx + i;
    const usbser_cfg_t uc = {.rx = usb_rx, .lost = usb_lost, .dtr = false, .rts = false};
    xStreamBufferReset(s_usb_rx);
    s_usb_lost = false;
    esp_err_t err;
    if (s_search) {
        err = usbser_open_if_free(p, &USBSER_LINE_8N1(SRP_BOOT_BAUD), &uc, &s_usb_token);
        if (err == ESP_ERR_INVALID_STATE) {
            return RSHARE_STOP;     /* the app has its own port open: looking for the C5 never takes that */
        }
    } else {
        err = usbser_open(p, &USBSER_LINE_8N1(SRP_BOOT_BAUD), &uc);
        s_usb_token = usbser_token();
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "C5 USB port %04x:%04x: %s", p->vid, p->pid, esp_err_to_name(err));
    }
    return err == ESP_OK ? RSHARE_OPENED : err == ESP_ERR_NOT_FOUND ? RSHARE_STOP : RSHARE_NEXT;
}

/* Opens the C5's port if it is closed and present. Called with the lock held. */
static bool usb_ready(void)
{
    if (s_search && s_usb_open) {
        if (usbser_lock_token(s_usb_token)) {
            usbser_unlock();
        } else {
            s_usb_open = false;         /* the app opened or closed the port: it is the app's now */
            s_usb_addr = 0;
            s_up = false;
        }
    }
    if (s_usb_open && s_usb_lost) {
        usb_drop();
        s_usb_addr = 0;         /* plugged back in, it has another address */
        s_up = false;
        ESP_LOGW(TAG, "C5 USB port gone");
    }
    if (s_usb_open) {
        return true;
    }
    uint32_t now = io_now(NULL);
    if ((int32_t)(now - s_usb_next_try) < 0) {
        return false;
    }
    s_usb_next_try = now + USB_RETRY_MS;
    usbser_port_t ports[USBSER_MAX_PORTS];
    rshare_usb_id_t ids[USBSER_MAX_PORTS];
    int n = usbser_list(ports, USBSER_MAX_PORTS), m = 0;
    for (int i = 0; i < n; i++) {
        if (s_usb_addr && ports[i].addr != s_usb_addr) {
            continue;               /* looking for the C5: the adapter whose turn it is, not its twin */
        }
        ports[m] = ports[i];
        ids[m++] = (rshare_usb_id_t){.vid = ports[i].vid, .pid = ports[i].pid};
    }
    int i = rshare_usb_open(s_cfg.usb_vid, s_cfg.usb_pid, ids, m, usb_open_port, ports);
    if (i < 0) {
        return false;
    }
    s_usb_port = ports[i];
    s_usb_open = true;
    if (usb_is_jtag()) {
        s_cfg.baud = SRP_BOOT_BAUD;     /* the C5's own USB has no rate */
    }
    if (s_cl && has_rate()) {
        /* The bridge starts at the boot rate; the C5 may still be at the last one (connect() looks). */
        s_cl->baud = SRP_BOOT_BAUD;
        s_cl->rtscts = false;
    }
    if (!s_search || s_up) {            /* not at every look for the C5 */
        ESP_LOGI(TAG, "C5 USB port open: %s (%s)", ports[i].id, ports[i].name);
    }
    return true;
}

static int usb_write(const uint8_t *data, size_t len)
{
    if (!usb_ready()) {
        return -1;
    }
    if (!s_search) {
        return usbser_send(data, len, 200) == ESP_OK ? (int)len : -1;
    }
    if (!usbser_lock_token(s_usb_token)) {
        return -1;
    }
    esp_err_t e = usbser_send(data, len, 200);
    usbser_unlock();
    return e == ESP_OK ? (int)len : -1;
}

static int usb_read(uint8_t *buf, size_t cap, uint32_t timeout_ms)
{
    TickType_t t = pdMS_TO_TICKS(timeout_ms);
    if (!usb_ready()) {
        vTaskDelay(t ? t : 1);
        return 0;
    }
    return (int)xStreamBufferReceive(s_usb_rx, buf, cap, t ? t : 1);
}

/* --- the UART under srp_client --- */
static uint32_t io_now(void *ctx)
{
    (void)ctx;
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static int io_write(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    s_last_tx = io_now(NULL);
    if (on_usb()) {
        return usb_write(data, len);
    }
    if (!s_uart_open) {
        return -1;
    }
    return uart_write_bytes(s_cfg.uart_port, data, len) == (int)len ? (int)len : -1;
}

static int io_read(void *ctx, uint8_t *buf, size_t cap, uint32_t timeout_ms)
{
    (void)ctx;
    if (on_usb()) {
        return usb_read(buf, cap, timeout_ms);
    }
    if (!s_uart_open) {
        return -1;
    }
    uart_port_t port = s_cfg.uart_port;
    size_t avail = 0;
    uart_get_buffered_data_len(port, &avail);
    if (avail == 0) {
        TickType_t t = pdMS_TO_TICKS(timeout_ms);
        int n = uart_read_bytes(port, buf, 1, t ? t : 1);
        if (n <= 0) {
            return n < 0 ? -1 : 0;
        }
        uart_get_buffered_data_len(port, &avail);
        size_t more = avail < cap - 1 ? avail : cap - 1;
        int m = more ? uart_read_bytes(port, buf + 1, more, 0) : 0;
        return 1 + (m > 0 ? m : 0);
    }
    int n = uart_read_bytes(port, buf, avail < cap ? avail : cap, 0);
    return n < 0 ? -1 : n;
}

static int io_set_baud(void *ctx, uint32_t baud, bool rtscts)
{
    (void)ctx;
    if (on_usb()) {
        if (usb_is_jtag()) {
            return 0;           /* no rate on the C5's own USB: connect() and `radio rate` never ask */
        }
        /* A bridge: its line coding follows the C5's UART (no RTS/CTS on these). */
        if (!usb_ready() || !usbser_lock_token(s_usb_token)) {
            return -1;
        }
        esp_err_t e = usbser_set_baud(baud);
        usbser_unlock();
        if (e != ESP_OK) {
            return -1;
        }
        xStreamBufferReset(s_usb_rx);
        return 0;
    }
    if (!s_uart_open) {
        return -1;
    }
    uart_port_t port = s_cfg.uart_port;
    uart_wait_tx_done(port, pdMS_TO_TICKS(200));
    if (uart_set_baudrate(port, baud) != ESP_OK) {
        return -1;
    }
    uart_set_hw_flow_ctrl(port, (rtscts && flow_wired()) ? UART_HW_FLOWCTRL_CTS_RTS : UART_HW_FLOWCTRL_DISABLE, 96);
    uart_flush_input(port);
    return 0;
}

static void io_sleep(void *ctx, uint32_t ms)
{
    (void)ctx;
    vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1);
}

static void on_event(void *ctx, const srp_frame_t *f)
{
    (void)ctx;
    if (f->type == SRP_T_HELLO) {
        s_restarted = true;
    }
    if (s_cb) {
        s_cb(s_cb_ctx, f);
    } else if (s_share.shared) {
        radio_wifi_handle_event(f);     /* sapp_net's bridge, while the app takes no events */
    }
}

/* --- the region --- */

/* Ask the C5 for the region the settings want; a sold unit falls back to US/Canada when Licensed
 * Laboratory is refused. Called with the lock held. A negative result is a link failure. */
static int apply_region(uint8_t now_on_c5)
{
    uint8_t want = s_region_want;
    s_err[0] = 0;
    int rc = srp_set_region(s_cl, want, s_sold);
    if (rc == SRP_ERR_DENIED && want != SRP_REGION_US_CA) {
        strlcpy(s_err, s_cl->err_text, sizeof(s_err));
        ESP_LOGW(TAG, "%s refused (%s): US/Canada", srp_region_str(want), s_err);
        want = SRP_REGION_US_CA;
        rc = srp_set_region(s_cl, want, s_sold);
    }
    if (rc == SRP_OK) {
        s_region = want;
    } else {
        s_region = now_on_c5;           /* refused: it keeps the one it had */
        if (rc > 0) {
            strlcpy(s_err, s_cl->err_text, sizeof(s_err));
            ESP_LOGW(TAG, "region %s not set: %s %s", srp_region_str(want), srp_err_str(rc), s_err);
        }
    }
    s_hello.region = s_region;
    return rc;
}

static void region_from_settings(void)
{
    char v[16];
    s_region_want = cfg_get_str("radio_region", v, sizeof(v)) && !strcmp(v, "lab") ? SRP_REGION_LAB : SRP_REGION_US_CA;
    s_sold = cfg_get_shared("radio_sold", v, sizeof(v)) && v[0] && strcmp(v, "0") != 0;
}

/* On the UI task: the banner while Licensed Laboratory is in force. The system layer is above
 * every screen and dialog and outside the keyboard's focus scopes (sapp_gfx kbd.c). */
static void banner_tick(lv_timer_t *t)
{
    (void)t;
    bool show = s_region == SRP_REGION_LAB;
    if (show && !s_banner) {
        s_banner = lv_label_create(lv_layer_sys());
        lv_label_set_text(s_banner, RADIO_LAB_BANNER);
#if LV_FONT_MONTSERRAT_16
        lv_obj_set_style_text_font(s_banner, &lv_font_montserrat_16, 0);
#endif
        lv_obj_set_style_text_color(s_banner, lv_color_hex(GFX_C_ACCENT_FG), 0);
        lv_obj_set_style_bg_color(s_banner, lv_color_hex(GFX_C_BAD), 0);
        lv_obj_set_style_bg_opa(s_banner, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(s_banner, 6, 0);
        lv_obj_set_style_pad_hor(s_banner, 10, 0);
        lv_obj_set_style_pad_ver(s_banner, 5, 0);
        lv_obj_remove_flag(s_banner, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(s_banner, LV_ALIGN_TOP_MID, 0, 6);
    } else if (!show && s_banner) {
        lv_obj_delete(s_banner);
        s_banner = NULL;
    }
}

/* From the link task, without the link held. */
static void banner_start(void)
{
    if (!s_banner_timer && gfx_ready()) {
        gfx_lock();
        lv_timer_create(banner_tick, 500, NULL);
        gfx_unlock();
        s_banner_timer = true;
    }
}

uint32_t radio_link_gen(void)
{
    return s_link_gen;
}

uint8_t radio_region(void)
{
    return s_region;
}

const char *radio_region_banner(void)
{
    return s_region == SRP_REGION_LAB ? RADIO_LAB_BANNER : NULL;
}

/* --- connecting --- */
static void go_rate(uint32_t baud, bool rtscts)
{
    io_set_baud(NULL, baud, rtscts);
    s_cl->baud = baud;
    s_cl->rtscts = rtscts;
    s_cl->parser.n = 0;
}

/* Find the C5 and bring the link to the configured rate. Called with the lock held. */
static int connect(void)
{
    srp_hello_t h;
    /* A search opens a USB port afresh each time, which takes three hellos (rroute_hello()). */
    bool fresh_usb = s_search && on_usb();
    int rc = rroute_hello(s_cl, &h, on_usb() ? RROUTE_HELLO_MS : 150, fresh_usb ? RROUTE_HELLOS : 1);
    /* where the C5 waits after a start or a quiet spell, then where the last app may have left it */
    const uint32_t rates[] = {SRP_BOOT_BAUD, s_cfg.baud};
    for (size_t i = 0; i < 2 && rc != SRP_OK && has_rate(); i++) {
        if (rates[i] == s_cl->baud && (i > 0 || fresh_usb)) {
            continue;
        }
        go_rate(rates[i], i > 0 && flow_wired());
        rc = rroute_hello(s_cl, &h, RROUTE_HELLO_MS, 1);
    }
    if (rc != SRP_OK) {
        return rc;
    }
    if (h.proto_major != SRP_PROTO_MAJOR) {
        ESP_LOGW(TAG, "C5 speaks protocol %u.%u; this app needs %u.x", h.proto_major, h.proto_minor,
                 (unsigned)SRP_PROTO_MAJOR);
        return SRP_E_REPLY;
    }
    uint32_t want = s_cfg.baud < h.max_baud ? s_cfg.baud : h.max_baud;
    if (has_rate() && want != s_cl->baud) {
        rc = srp_set_baud(s_cl, want, flow_wired());
        if (rc != SRP_OK) {
            ESP_LOGW(TAG, "%u bit/s failed (%s); staying at %u bit/s", (unsigned)want, srp_err_str(rc),
                     (unsigned)s_cl->baud);
            if (rc == SRP_E_TIMEOUT) {
                return rc;
            }
        }
    }
    s_hello = h;
    s_caps = h.caps;
    rc = apply_region(h.region);        /* every connect: the C5 keeps what the last app set */
    if (rc < 0) {
        return rc;
    }
    s_fails = 0;
    s_restarted = false;
    s_link_gen++;
    s_up = true;
    ESP_LOGI(TAG, "C5 radio service %s (protocol %u.%u) on %s, %u bit/s, MAC %02x:%02x:%02x:%02x:%02x:%02x, "
             "region %s", h.fw_version, h.proto_major, h.proto_minor,
             !on_usb() ? "the UART" : usb_is_jtag() ? "USB" : "a USB-UART bridge", (unsigned)radio_baud(), h.mac[0],
             h.mac[1], h.mac[2], h.mac[3], h.mac[4], h.mac[5], srp_region_str(s_region));
    return SRP_OK;
}

/* --- the route: looking for the C5 (radio_route.h). On the link task, without the link held, except
 * where a step takes it. --- */
static esp_err_t uart_open(void);

/* Ends a UART link and stops driving its pins. Called with the lock held. */
static void uart_close(void)
{
    if (!s_uart_open) {
        return;
    }
    s_uart_open = false;
    uart_wait_tx_done(s_cfg.uart_port, pdMS_TO_TICKS(50));
    uart_driver_delete(s_cfg.uart_port);
    const int pins[] = {s_cfg.tx_gpio, s_cfg.rx_gpio, s_cfg.rts_gpio, s_cfg.cts_gpio};
    for (size_t i = 0; i < 4; i++) {
        if (pins[i] >= 0) {
            gpio_set_direction(pins[i], GPIO_MODE_DISABLE);
        }
    }
}

/* Closes whichever link is open. Called with the lock held. */
static void link_close(void)
{
    uart_close();
    if (s_usb_open) {
        usb_drop();
    }
    s_usb_addr = 0;
}

/* One hello exchange on the link s_cfg names, just opened. Called with the lock held. */
static bool answers(void)
{
    s_cl->baud = SRP_BOOT_BAUD;
    s_cl->rtscts = false;
    s_cl->parser.n = 0;
    return connect() == SRP_OK;
}

static bool try_uart(radio_route_t place)
{
    take_lock(portMAX_DELAY);
    link_close();
    s_cfg.link = RADIO_LINK_UART;
    s_cfg.baud = s_want_baud;
    if (place == RADIO_ROUTE_GROVE) {
        s_cfg.uart_port = GROVE_UART;
        s_cfg.tx_gpio = GROVE_TX_GPIO;
        s_cfg.rx_gpio = GROVE_RX_GPIO;
        s_cfg.rts_gpio = s_cfg.cts_gpio = -1;
    } else {
        s_cfg.uart_port = CONFIG_SAPP_RADIO_UART_PORT;
        s_cfg.tx_gpio = CONFIG_SAPP_RADIO_TX_GPIO;
        s_cfg.rx_gpio = CONFIG_SAPP_RADIO_RX_GPIO;
        s_cfg.rts_gpio = CONFIG_SAPP_RADIO_RTS_GPIO;
        s_cfg.cts_gpio = CONFIG_SAPP_RADIO_CTS_GPIO;
    }
    bool ok = false;
    /* A UART something else in the app drives is left alone. */
    if (!uart_is_driver_installed(s_cfg.uart_port) && uart_open() == ESP_OK) {
        ok = answers();
        if (!ok) {
            uart_close();
        }
    }
    give_lock();
    return ok;
}

static int usb_adapters(rroute_adapter_t out[USBSER_MAX_PORTS])
{
    usbser_port_t ports[USBSER_MAX_PORTS];
    rroute_adapter_t all[USBSER_MAX_PORTS];
    int n = usbser_list(ports, USBSER_MAX_PORTS);
    for (int i = 0; i < n; i++) {
        all[i] = (rroute_adapter_t){.addr = ports[i].addr, .vid = ports[i].vid, .pid = ports[i].pid};
    }
    return rroute_adapters(&s_in, all, n, out);
}

static bool usb_start_for_route(void);

static bool try_usb(void)
{
    /* The USB host starts when the search first gets here: a C5 that answers on the wiring costs
     * none of it. It is not stopped again (sapp_usbserial has no way to). */
    if (!s_usb_rx) {
        if (s_usb_failed || !usb_start_for_route()) {
            s_usb_failed = true;
            return false;
        }
        s_usb_from_ms = esp_timer_get_time() / 1000;
    }
    /* The app has the one USB serial port open for something else (usbser_open_if_free() has the
     * last word; this only spares the wait). */
    if (!s_usb_open && usbser_state() != USBSER_CLOSED) {
        return false;
    }
    rroute_adapter_t a[USBSER_MAX_PORTS];
    int64_t until = s_usb_from_ms + rroute_usb_wait_ms(&s_in);
    int n = usb_adapters(a);
    if (n == 0 && esp_timer_get_time() / 1000 < until) {
        while (n == 0 && esp_timer_get_time() / 1000 < until) {
            vTaskDelay(pdMS_TO_TICKS(100));
            n = usb_adapters(a);
        }
        if (n > 0) {
            vTaskDelay(pdMS_TO_TICKS(RROUTE_SETTLE_MS));
            n = usb_adapters(a);
        }
    }
    bool ok = false;
    if (s_quiet_reset) {
        s_quiet_reset = false;
        memset(&s_quiet, 0, sizeof(s_quiet));
    }
    rroute_present(&s_quiet, a, n);
    for (int i = 0; i < n && !ok; i++) {
        if (!rroute_due(&s_quiet, &s_in, &a[i], io_now(NULL))) {
            continue;
        }
        take_lock(portMAX_DELAY);
        link_close();
        s_cfg.link = RADIO_LINK_USB;
        s_cfg.baud = s_want_baud;
        s_cfg.rts_gpio = s_cfg.cts_gpio = -1;
        s_cfg.usb_vid = a[i].vid;
        s_cfg.usb_pid = a[i].pid;
        s_usb_addr = a[i].addr;
        s_usb_next_try = io_now(NULL);
        if (usb_ready()) {
            ok = answers();
            if (!ok) {
                link_close();
            }
        }
        if (ok) {
            rroute_heard(&s_quiet, &a[i]);
        } else if (usbser_state() == USBSER_CLOSED) {   /* not when the app has the port */
            rroute_silent(&s_quiet, &a[i], io_now(NULL));
        }
        give_lock();
    }
    return ok;
}

static bool try_place(void *ctx, radio_route_t place)
{
    (void)ctx;
    s_found = (uint8_t)place;       /* read only once s_up says that it answered */
    return place == RADIO_ROUTE_USB ? try_usb() : try_uart(place);
}

static void search(void)
{
    unsigned tried = 0;
    radio_route_t r = rroute_search(&s_in, try_place, NULL, &tried);
    if (r == RADIO_ROUTE_AUTO) {
        if (tried != s_tried) {
            char text[RADIO_ABSENT_TEXT];
            rroute_absent_text(tried, text, sizeof(text));
            ESP_LOGW(TAG, "%s", text);
        }
        s_tried = (uint8_t)tried;
        return;
    }
    s_tried = 0;
    if (s_in.setting == RADIO_ROUTE_AUTO && r != s_in.last) {
        s_in.last = r;
        esp_err_t e = cfg_set_str(RADIO_SET_LAST, radio_route_key(r));
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "%s not saved: %s", RADIO_SET_LAST, esp_err_to_name(e));
        }
    }
}

static void link_task(void *arg)
{
    (void)arg;
    uint32_t next_try = 0;
    for (;;) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_holder = xTaskGetCurrentTaskHandle();
        uint32_t now = io_now(NULL);
        bool look = false;
        if (s_restarted && s_up) {
            ESP_LOGW(TAG, "C5 restarted");
            s_up = false;
            next_try = 0;
        }
        if (!s_up) {
            if ((int32_t)(now - next_try) >= 0) {
                if (s_search) {
                    look = true;        /* below, without the link held */
                } else if (connect() != SRP_OK) {
                    next_try = io_now(NULL) + CONNECT_RETRY_MS;
                    s_tried = (uint8_t)RROUTE_BIT(on_usb() ? RADIO_ROUTE_USB :
                                                  s_cfg.tx_gpio == GROVE_TX_GPIO ? RADIO_ROUTE_GROVE : RADIO_ROUTE_MBUS);
                }
            } else if (!s_search) {
                srp_pump(s_cl, 20);
            }
        } else if (has_rate() && s_cl->baud != SRP_BOOT_BAUD && now - s_last_tx >= SRP_KEEPALIVE_MS) {
            if (srp_ping(s_cl, NULL, 0, 300) == SRP_OK) {
                s_fails = 0;
            } else if (++s_fails >= FAILS_TO_DROP) {
                ESP_LOGW(TAG, "C5 stopped answering");
                s_up = false;
            }
        } else {
            srp_pump(s_cl, 20);
        }
        give_lock();
        if (look) {
            search();
            next_try = io_now(NULL) + CONNECT_RETRY_MS;
        } else if (s_search && !s_up) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        txlog_tick();
        banner_start();
        if (s_want) {
            vTaskDelay(1);      /* a mutex is not handed over: let the waiting caller take it */
        } else {
            taskYIELD();
        }
    }
}

/* --- the API --- */
bool radio_ready(void)
{
    return s_up;
}

bool radio_info(srp_hello_t *out)
{
    if (!s_up || !take_lock(pdMS_TO_TICKS(500))) {
        return false;
    }
    *out = s_hello;
    give_lock();
    return true;
}

uint32_t radio_baud(void)
{
    return s_cl && has_rate() && (!s_search || s_up) ? s_cl->baud : 0;
}

radio_route_t radio_route_found(void)
{
    return s_up ? (radio_route_t)s_found : RADIO_ROUTE_AUTO;
}

void radio_absent_text(char *out, size_t n)
{
    if (s_up) {
        if (n) {
            out[0] = 0;
        }
        return;
    }
    rroute_absent_text(s_tried, out, n);
}

radio_route_t radio_route_setting(void)
{
    bool store;
    radio_route_t ignored;
    return read_setting(RADIO_ROUTE_NONE, &store, &ignored);
}

const char *radio_route_note(void)
{
    bool store;
    radio_route_t ignored;
    read_setting(RADIO_ROUTE_NONE, &store, &ignored);
    return ignored == RADIO_ROUTE_GROVE ? "The shared setting is Grove; this app uses that port, so the route is Auto here." :
           ignored == RADIO_ROUTE_MBUS ? "The shared setting is M-Bus; this app uses those pins, so the route is Auto here." :
           NULL;
}

esp_err_t radio_route_set(radio_route_t r)
{
    if ((unsigned)r > RADIO_ROUTE_GROVE) {
        return ESP_ERR_INVALID_ARG;
    }
    s_quiet_reset = true;           /* silent adapters are asked at the normal pace again */
    return cfg_set_str(RADIO_SET_ROUTE, radio_route_key(r));   /* "auto" too: the earlier setting stays behind */
}

/* ------------------------------------------------------------ sharing the C5 with sapp_net */

static void share_lock_init(void)
{
    if (!s_share_lock) {
        SemaphoreHandle_t m = xSemaphoreCreateMutex();
        if (m) {
            s_share_lock = m;   /* made on the first radio call, from the app's start-up */
        }
    }
}

/* The app claims the C5 (radio_share.h). Waits for a step sapp_net is in the middle of. */
static void claim(const char *why)
{
    share_lock_init();
    if (s_share_lock) {
        xSemaphoreTake(s_share_lock, portMAX_DELAY);
    }
    bool ends = rshare_claim(&s_share);
    if (s_share_lock) {
        xSemaphoreGive(s_share_lock);
    }
    if (ends) {
        ESP_LOGI(TAG, "the app claims the C5 (%s): it is no longer a Wi-Fi radio for sapp_net", why);
        if (s_claim_cb) {
            s_claim_cb(s_claim_ctx);
        }
        radio_wifi_netif_wake();
    }
}

bool radio_share_begin(void)
{
    if (!s_share_lock || xSemaphoreTake(s_share_lock, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    if (!rshare_net_may_use(&s_share)) {
        xSemaphoreGive(s_share_lock);
        return false;
    }
    return true;
}

void radio_share_end(void)
{
    xSemaphoreGive(s_share_lock);
}

bool radio_shared(void)
{
    return rshare_net_may_use(&s_share);
}

bool radio_share_lost(void)
{
    return rshare_lost(&s_share);
}

bool radio_claimed(void)
{
    return s_share.claimed;
}

bool radio_caps(uint32_t *caps)
{
    *caps = s_caps;
    return s_up;
}

bool radio_wifi_usable(void)
{
    uint32_t caps;
    bool hello = radio_caps(&caps);
    return rshare_wifi_ok(&s_share, hello, caps);
}

bool radio_link_open(void)
{
    if (s_search) {
        return s_up;            /* links that are only being tried don't count */
    }
    return s_cl && (!on_usb() || s_usb_open);
}

void radio_on_claim(void (*cb)(void *ctx), void *ctx)
{
    s_claim_ctx = ctx;
    s_claim_cb = cb;
}

void radio_on_event(radio_event_cb_t cb, void *ctx)
{
    if (cb) {
        claim("radio_on_event");
    }
    s_cb_ctx = ctx;
    s_cb = cb;
}

const char *radio_err_text(void)
{
    return s_err;
}

int radio_refused_here(void)
{
    /* s_lock is NULL until radio_start(): an app may check its arguments before the radio is up. */
    if (s_lock && take_lock(pdMS_TO_TICKS(20))) {
        strlcpy(s_err, "not sent: a value is out of range", sizeof(s_err));
        give_lock();
    }
    return SRP_ERR_BAD_PAYLOAD;
}

int radio_call(uint8_t type, const void *req, size_t req_len, void *rsp, size_t rsp_cap, size_t *rsp_len,
               uint32_t timeout_ms)
{
    if (rsp_len) {
        *rsp_len = 0;
    }
    if (!s_cl || !s_up) {
        return SRP_E_BUSY;
    }
    if (!take_lock(pdMS_TO_TICKS(timeout_ms + LOCK_SLACK_MS))) {
        return SRP_E_BUSY;
    }
    if (s_search && !s_up) {
        give_lock();            /* lost while waiting: the link may be closed or being looked for */
        return SRP_E_BUSY;
    }
    int rc = srp_call(s_cl, type, req, req_len, rsp, rsp_cap, rsp_len, timeout_ms);
    if (rc > 0) {
        strlcpy(s_err, s_cl->err_text, sizeof(s_err));
    } else {
        s_err[0] = 0;
    }
    if (rc == SRP_E_TIMEOUT && ++s_fails >= FAILS_TO_DROP) {
        ESP_LOGW(TAG, "C5 stopped answering");
        s_up = false;
    } else if (rc != SRP_E_TIMEOUT) {
        s_fails = 0;
    }
    give_lock();
    return rc;
}

int radio_status(srp_status_t *out)
{
    uint8_t rsp[SRP_STATUS_LEN + 32];
    size_t n = 0;
    int rc = radio_call(SRP_T_STATUS, NULL, 0, rsp, sizeof(rsp), &n, 500);
    if (rc == SRP_OK && !srp_status_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_set_mode(uint8_t mode)
{
    claim("radio_set_mode");
    return radio_set_mode_raw(mode);
}

int radio_set_mode_raw(uint8_t mode)
{
    uint8_t now = 0;
    size_t n = 0;
    int rc = radio_call(SRP_T_SET_MODE, &mode, 1, &now, 1, &n, 2000);
    if (rc == SRP_OK && n < 1) {
        rc = SRP_E_REPLY;
    }
    /* The mode the C5 reports in force, for radio_info() and the `radio` command: the hello
     * held from the connect would still name the old one. */
    if (rc == SRP_OK && take_lock(pdMS_TO_TICKS(500))) {
        s_hello.mode = now;
        give_lock();
    }
    return rc;
}

/* --- console --- */
static void show_link(void)
{
    if (s_search) {
        console_line("route: %s%s%s", radio_route_key(s_in.setting), s_up ? ", C5 found: " : "",
                     s_up ? radio_route_key((radio_route_t)s_found) : "");
    }
    if (s_search && !s_up) {
        char text[RADIO_ABSENT_TEXT];
        radio_absent_text(text, sizeof(text));
        console_line("link: down. %s", text);
    } else if (on_usb()) {
        char usb[RSHARE_USB_TEXT];
        bool open = s_usb_open;
        rshare_usb_text(s_cfg.usb_vid, s_cfg.usb_pid, open, s_usb_port.vid, s_usb_port.pid, usb);
        if (open) {
            console_line("link: %s, %s, %s (%s)%s", s_up ? "up" : "down", usb, s_usb_port.id, s_usb_port.name,
                         s_usb_dropped ? ", bytes dropped" : "");
        } else {
            console_line("link: down, %s", usb);
        }
    } else {
        console_line("link: %s, UART%d (TX %d, RX %d%s), %u bit/s", s_up ? "up" : "down", s_cfg.uart_port,
                     s_cfg.tx_gpio, s_cfg.rx_gpio, flow_wired() ? ", RTS/CTS" : "", (unsigned)radio_baud());
    }
    srp_hello_t h;
    if (radio_info(&h)) {
        console_line("C5: firmware %s, protocol %u.%u, MAC %02x:%02x:%02x:%02x:%02x:%02x", h.fw_version,
                     h.proto_major, h.proto_minor, h.mac[0], h.mac[1], h.mac[2], h.mac[3], h.mac[4], h.mac[5]);
        console_line("C5: caps 0x%08x, up to %u bit/s, region %s, mode %s", (unsigned)h.caps,
                     (unsigned)h.max_baud, srp_region_str(h.region), srp_mode_str(h.mode));
    }
}

static int parse_mode(const char *name)
{
    for (int m = SRP_MODE_IDLE; m <= SRP_MODE_WIFI_PROMISC; m++) {
        if (strcmp(name, srp_mode_str((uint8_t)m)) == 0) {
            return m;
        }
    }
    return -1;
}

static void cmd_radio(int argc, char **argv)
{
    if (!s_cl) {
        console_err("radio: not started (radio_init)");
        return;
    }
    if (argc < 2) {
        show_link();
        console_ok("radio");
        return;
    }
    const char *sub = argv[1];
    if (strcmp(sub, "ping") == 0) {
        int count = argc > 2 ? atoi(argv[2]) : 10;
        int bytes = argc > 3 ? atoi(argv[3]) : 32;
        if (count < 1 || count > 10000 || bytes < 0 || bytes > (int)SRP_MAX_PAYLOAD) {
            console_err("radio ping [1-10000] [0-%u]", (unsigned)SRP_MAX_PAYLOAD);
            return;
        }
        uint8_t *buf = malloc((size_t)bytes + 1);
        uint8_t *back = malloc((size_t)bytes + 1);
        if (!buf || !back) {
            free(buf);
            free(back);
            console_err("radio ping: out of memory");
            return;
        }
        for (int i = 0; i < bytes; i++) {
            buf[i] = (uint8_t)(i * 13 + 1);
        }
        int ok = 0;
        int64_t min = INT64_MAX, max = 0, sum = 0;
        int last = SRP_OK;
        for (int i = 0; i < count; i++) {
            size_t n = 0;
            int64_t t0 = esp_timer_get_time();
            int rc = radio_call(SRP_T_PING, buf, (size_t)bytes, back, (size_t)bytes + 1, &n, 500);
            int64_t dt = esp_timer_get_time() - t0;
            if (rc == SRP_OK && n == (size_t)bytes && memcmp(buf, back, (size_t)bytes) == 0) {
                ok++;
                sum += dt;
                min = dt < min ? dt : min;
                max = dt > max ? dt : max;
            } else {
                last = rc == SRP_OK ? SRP_E_REPLY : rc;
            }
        }
        free(buf);
        free(back);
        if (ok == 0) {
            console_err("radio ping: %s", srp_err_str(last));
            return;
        }
        console_ok("radio ping: %d of %d, %d bytes, min %lld us, avg %lld us, max %lld us", ok, count, bytes,
                   (long long)min, (long long)(sum / ok), (long long)max);
    } else if (strcmp(sub, "stat") == 0) {
        srp_status_t st;
        int rc = radio_status(&st);
        if (rc != SRP_OK) {
            console_err("radio stat: %s", srp_err_str(rc));
            return;
        }
        console_line("C5 up %u s, heap %u free (lowest %u), reset reason %u", (unsigned)(st.uptime_ms / 1000),
                     (unsigned)st.free_heap, (unsigned)st.min_free_heap, st.reset_reason);
        console_line("C5 received %u frames, %u bad, %u bytes skipped; %u bit/s, mode %s, region %s",
                     (unsigned)st.rx_frames, (unsigned)st.rx_bad, (unsigned)st.rx_skipped, (unsigned)st.baud,
                     srp_mode_str(st.mode), srp_region_str(st.region));
        console_ok("Tab5 received %u frames, %u bad, %u bytes skipped, %u events, %u stray",
                   (unsigned)s_cl->parser.frames, (unsigned)(s_cl->parser.bad_header + s_cl->parser.bad_crc),
                   (unsigned)s_cl->parser.skipped, (unsigned)s_cl->events, (unsigned)s_cl->stray);
    } else if (strcmp(sub, "rate") == 0 && argc > 2) {
        uint32_t baud = (uint32_t)strtoul(argv[2], NULL, 10);
        bool rtscts = argc > 3 && strcmp(argv[3], "rtscts") == 0;
        if (!has_rate()) {
            console_err("radio rate: the C5's own USB has no rate");
            return;
        }
        if (baud < SRP_BOOT_BAUD) {
            console_err("radio rate: %u bit/s or more", (unsigned)SRP_BOOT_BAUD);
            return;
        }
        if (rtscts && !flow_wired()) {
            console_err("radio rate: RTS/CTS pins are not set");
            return;
        }
        if (!s_up) {
            console_err("radio rate: %s", srp_err_str(SRP_E_BUSY));
            return;
        }
        if (!take_lock(portMAX_DELAY)) {
            console_err("radio rate: %s", srp_err_str(SRP_E_BUSY));
            return;
        }
        int rc = srp_set_baud(s_cl, baud, rtscts);
        give_lock();
        if (rc != SRP_OK) {
            console_err("radio rate: %s; at %u bit/s", srp_err_str(rc), (unsigned)radio_baud());
            return;
        }
        s_cfg.baud = baud;      /* reconnects come back to it */
        s_want_baud = baud;
        console_ok("radio rate: %u bit/s%s", (unsigned)baud, rtscts ? ", RTS/CTS" : "");
    } else if (strcmp(sub, "mode") == 0 && argc > 2) {
        int mode = parse_mode(argv[2]);
        if (mode < 0) {
            console_err("radio mode: idle, 802.15.4, thread-rcp, wifi, ble or esp-now");
            return;
        }
        int rc = radio_set_mode((uint8_t)mode);
        if (rc != SRP_OK) {
            console_err("radio mode: %s%s%s", srp_err_str(rc), s_err[0] ? ": " : "", rc > 0 ? s_err : "");
            return;
        }
        console_ok("radio mode: %s", srp_mode_str((uint8_t)mode));
    } else if (strcmp(sub, "region") == 0) {
        if (argc > 2) {
            uint8_t want = strcmp(argv[2], "lab") == 0 ? SRP_REGION_LAB : strcmp(argv[2], "us_ca") == 0 ?
                           SRP_REGION_US_CA : SRP_REGION_NONE;
            if (want == SRP_REGION_NONE) {
                console_err("radio region [us_ca | lab]");
                return;
            }
            if (!s_up || !take_lock(pdMS_TO_TICKS(1000))) {
                console_err("radio region: %s", srp_err_str(SRP_E_BUSY));
                return;
            }
            s_region_want = want;       /* until the app restarts; the setting is radio_region */
            int rc = apply_region(s_region);
            give_lock();
            if (rc != SRP_OK || s_region != want) {
                console_err("radio region: %s%s%s; in force: %s", rc == SRP_OK ? "refused" : srp_err_str(rc),
                            s_err[0] ? ": " : "", s_err, srp_region_str(s_region));
                return;
            }
        }
        console_ok("radio region: %s%s", srp_region_str(s_region), s_sold ? " (sold unit)" : "");
    } else if (strcmp(sub, "txlog") == 0) {
        txlog_print();
    } else if (strcmp(sub, "reboot") == 0) {
        int rc = radio_call(SRP_T_REBOOT, NULL, 0, NULL, 0, NULL, 500);
        if (rc != SRP_OK) {
            console_err("radio reboot: %s", srp_err_str(rc));
            return;
        }
        console_ok("radio reboot: the C5 is restarting");
    } else {
        console_err("radio [ping [COUNT] [BYTES] | stat | rate BIT/S [rtscts] | mode NAME | region [us_ca|lab] | "
                    "txlog | reboot]");
    }
}

/* The protocol client and the link task, over whichever link s_cfg names. */
static esp_err_t start_client(void)
{
    srp_client_t *cl = heap_caps_calloc(1, sizeof(*cl), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    SemaphoreHandle_t lock = xSemaphoreCreateMutex();
    if (!cl || !lock) {
        goto no_mem;
    }
    const srp_io_t io = {
        .write = io_write, .read = io_read, .set_baud = io_set_baud, .now_ms = io_now, .sleep_ms = io_sleep,
    };
    srp_client_init(cl, &io, SRP_BOOT_BAUD, false);
    srp_client_on_event(cl, on_event, NULL);
    s_lock = lock;
    s_cl = cl;
    if (xTaskCreate(link_task, "radio", s_search || s_for_share ? ROUTE_TASK_STACK : 4096, NULL, 5, NULL) != pdPASS) {
        s_cl = NULL;
        s_lock = NULL;
        goto no_mem;
    }
    console_register("radio", "radio [ping [COUNT] [BYTES] | stat | rate BIT/S [rtscts] | mode NAME | "
                     "region [us_ca|lab] | txlog | reboot]: the C5 radio service", cmd_radio);
    return ESP_OK;

no_mem:
    if (lock) {
        vSemaphoreDelete(lock);
    }
    free(cl);
    return ESP_ERR_NO_MEM;
}

static esp_err_t start_usb(void)
{
    if (s_cfg.usb_vid == 0 && s_cfg.usb_pid == 0) {
        s_cfg.usb_vid = 0x303a;
        s_cfg.usb_pid = 0x1001;
    }
    /* The C5's own USB has no rate; a USB-UART bridge moves to s_cfg.baud like the UART. */
    if (usb_is_jtag() || s_cfg.baud < SRP_BOOT_BAUD) {
        s_cfg.baud = SRP_BOOT_BAUD;
    }
    s_cfg.rts_gpio = s_cfg.cts_gpio = -1;
    esp_err_t err = usbser_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB serial: %s", esp_err_to_name(err));
        return err;
    }
    s_usb_rx = xStreamBufferCreate(USB_RX_BUF, 1);
    if (!s_usb_rx) {
        return ESP_ERR_NO_MEM;
    }
    err = start_client();
    if (err != ESP_OK) {
        vStreamBufferDelete(s_usb_rx);
        s_usb_rx = NULL;
    }
    return err;
}

static esp_err_t open_link(const radio_cfg_t *cfg);

esp_err_t radio_init(const radio_cfg_t *cfg)
{
    radio_cfg_t def = RADIO_CFG_DEFAULT();
    const radio_cfg_t *want = cfg ? cfg : &def;
    bool shared = s_share.shared && !s_share.claimed;
    claim("radio_init");
    if (!s_cl) {
        return open_link(want);
    }
    if (!shared) {
        return ESP_ERR_INVALID_STATE;
    }
    /* sapp_net opened the link: the app keeps it when it asks for the same kind. Before a USB port
     * is open the app's own VID:PID narrows the search. */
    if (want->link == RADIO_LINK_USB && s_cfg.link == RADIO_LINK_USB && !s_usb_open) {
        if (take_lock(portMAX_DELAY)) {
            s_cfg.usb_vid = want->usb_vid || want->usb_pid ? want->usb_vid : 0x303a;
            s_cfg.usb_pid = want->usb_vid || want->usb_pid ? want->usb_pid : 0x1001;
            give_lock();
        }
        return ESP_OK;
    }
    uint16_t ov = s_usb_open ? s_usb_port.vid : s_cfg.usb_vid, op = s_usb_open ? s_usb_port.pid : s_cfg.usb_pid;
    if (rshare_same_link(want->link, want->usb_vid, want->usb_pid, want->uart_port, s_cfg.link, ov, op,
                         s_cfg.uart_port)) {
        return ESP_OK;
    }
    ESP_LOGE(TAG, "radio_init: sapp_net has the C5 open on another link; restart the app to use this one");
    return ESP_ERR_INVALID_STATE;
}

esp_err_t radio_init_shared(const radio_cfg_t *cfg)
{
    share_lock_init();
    if (!s_share_lock) {
        return ESP_ERR_NO_MEM;
    }
    if (s_cl || s_share.claimed) {
        return ESP_ERR_INVALID_STATE;   /* the app has the C5 */
    }
    radio_cfg_t def = RADIO_CFG_DEFAULT();
    s_for_share = true;
    esp_err_t e = open_link(cfg ? cfg : &def);
    if (e == ESP_OK) {
        xSemaphoreTake(s_share_lock, portMAX_DELAY);
        s_share.shared = true;
        xSemaphoreGive(s_share_lock);
    }
    return e;
}

static esp_err_t open_link(const radio_cfg_t *cfg)
{
    if (s_cl) {
        return ESP_ERR_INVALID_STATE;
    }
    radio_cfg_t def = RADIO_CFG_DEFAULT();
    s_cfg = cfg ? *cfg : def;
    region_from_settings();
    if (s_cfg.link == RADIO_LINK_USB) {
        return start_usb();
    }
    if (s_cfg.link != RADIO_LINK_UART) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_cfg.tx_gpio < 0 || s_cfg.rx_gpio < 0) {
        ESP_LOGW(TAG, "C5 link pins are not set (menu \"Sentinel radio\")");
        return ESP_ERR_INVALID_ARG;
    }
    if (s_cfg.baud < SRP_BOOT_BAUD) {
        s_cfg.baud = SRP_BOOT_BAUD;
    }
    esp_err_t err = uart_open();
    if (err != ESP_OK) {
        return err;
    }
    err = start_client();
    if (err != ESP_OK) {
        s_uart_open = false;
        uart_driver_delete(s_cfg.uart_port);
    }
    return err;
}

/* Installs the UART driver on s_cfg's port and pins, at the boot rate. */
static esp_err_t uart_open(void)
{
    const uart_config_t uc = {
        .baud_rate = SRP_BOOT_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(s_cfg.uart_port, 8192, 4096, 0, NULL, 0);
    if (err == ESP_OK) {
        err = uart_param_config(s_cfg.uart_port, &uc);
    }
    if (err == ESP_OK) {
        err = uart_set_pin(s_cfg.uart_port, s_cfg.tx_gpio, s_cfg.rx_gpio,
                           s_cfg.rts_gpio >= 0 ? s_cfg.rts_gpio : UART_PIN_NO_CHANGE,
                           s_cfg.cts_gpio >= 0 ? s_cfg.cts_gpio : UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART%d: %s", s_cfg.uart_port, esp_err_to_name(err));
        uart_driver_delete(s_cfg.uart_port);
        return err;
    }
    s_uart_open = true;
    return ESP_OK;
}

/* --- the route --- */
/* The route setting in force for this app; store: carry `old` over; ignored: see rroute_setting(). */
static radio_route_t read_setting(int old, bool *store, radio_route_t *ignored)
{
    char own[8], shared[8];
    bool have = cfg_get_str(RADIO_SET_ROUTE, own, sizeof(own)) && !cfg_is_shared(RADIO_SET_ROUTE);
    bool have_shared = cfg_get_shared(RADIO_SET_ROUTE, shared, sizeof(shared));
    return rroute_setting(have ? own : NULL, have_shared ? shared : NULL, old, s_grove_ok, s_no_mbus, store, ignored);
}

static bool usb_start_for_route(void)
{
    esp_err_t err = usbser_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB serial: %s", esp_err_to_name(err));
        return false;
    }
    if (!s_usb_rx) {
        s_usb_rx = xStreamBufferCreate(USB_RX_BUF, 1);
    }
    return s_usb_rx != NULL;
}

/* The earlier choice is carried over, then the settings the search needs are read. */
static void route_read(const radio_route_cfg_t *cfg, rroute_in_t *in)
{
    char v[16];
    bool store;
    radio_route_t ignored;
    s_grove_ok = cfg->grove;
    s_no_mbus = cfg->no_mbus;
    *in = (rroute_in_t){
        .setting = read_setting(cfg->old_route, &store, &ignored),
        .no_mbus = cfg->no_mbus,
        .last = RADIO_ROUTE_AUTO,
        .mbus = CONFIG_SAPP_RADIO_TX_GPIO >= 0 && CONFIG_SAPP_RADIO_RX_GPIO >= 0,
        .grove_in_auto = cfg->grove,
        .want_vid = cfg->usb_vid || cfg->usb_pid ? cfg->usb_vid : RADIO_USB_ANY,
        .want_pid = cfg->usb_vid || cfg->usb_pid ? cfg->usb_pid : RADIO_USB_ANY,
    };
    if (store && cfg_set_str(RADIO_SET_ROUTE, radio_route_key(in->setting)) != ESP_OK) {
        ESP_LOGW(TAG, "%s not saved", RADIO_SET_ROUTE);    /* carried over again next time */
    }
    if (cfg_get_str(RADIO_SET_LAST, v, sizeof(v))) {
        radio_route_parse(v, &in->last);
    }
    if (cfg_get_shared(RADIO_SET_FLASHED, v, sizeof(v))) {
        rroute_usb_id(v, &in->flashed_vid, &in->flashed_pid);
        char seen[sizeof(v)];
        in->flashed_new = !cfg_get_str(RADIO_SET_SEEN, seen, sizeof(seen)) || strcmp(seen, v) != 0;
        if (in->flashed_new && cfg_set_str(RADIO_SET_SEEN, v) != ESP_OK) {
            ESP_LOGW(TAG, "%s not saved", RADIO_SET_SEEN);
        }
    }
}

esp_err_t radio_init_route(const radio_route_cfg_t *cfg)
{
    const radio_route_cfg_t def = RADIO_ROUTE_CFG_DEFAULT();
    if (!cfg) {
        cfg = &def;
    }
    bool shared = s_share.shared && !s_share.claimed;
    claim("radio_init_route");
    if (s_cl && !shared) {
        return ESP_ERR_INVALID_STATE;
    }
    rroute_in_t in;
    route_read(cfg, &in);
    /* A chosen USB-A route starts the USB host here; under Auto the search does when it gets there. */
    if (in.setting == RADIO_ROUTE_USB && !usb_start_for_route()) {
        return ESP_FAIL;
    }
    in.usb = in.setting == RADIO_ROUTE_AUTO || in.setting == RADIO_ROUTE_USB;
    radio_route_t places[RROUTE_PLACES];
    if (rroute_places(&in, places) == 0) {
        ESP_LOGW(TAG, "C5 link pins are not set (menu \"Sentinel radio\")");
        return ESP_ERR_INVALID_ARG;
    }
    if (s_cl) {
        take_lock(portMAX_DELAY);       /* sapp_net opened the link: it is looked for again */
    } else {
        region_from_settings();
    }
    s_in = in;
    s_want_baud = cfg->baud < SRP_BOOT_BAUD ? SRP_BOOT_BAUD : cfg->baud;
    s_usb_from_ms = esp_timer_get_time() / 1000;
    s_tried = 0;
    s_search = true;
    if (s_cl) {
        link_close();
        s_up = false;
        give_lock();
        return ESP_OK;
    }
    esp_err_t err = start_client();
    if (err != ESP_OK) {
        s_search = false;
    }
    return err;
}
