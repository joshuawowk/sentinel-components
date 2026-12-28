/*
 * USB serial adapters on USB-A, see sapp_usbserial.h. Moved here from Serial console and ESP32
 * Flasher, which each had a copy.
 *
 * Tasks:
 *   usb-lib   usb_host_lib_handle_events(): the host library's daemon (not started when the app
 *             installed the library itself)
 *   usb-cli   usb_host_client_handle_events() for our own client (device arrival)
 *   usb-work  every 500 ms (or on a new device) compares the attached devices with what it
 *             knows, reads descriptors of new ones, forgets the gone ones, marks the open port
 *             lost when its device was unplugged. Everything that blocks happens here.
 * The CDC-ACM driver runs its own client task; the data callback runs there and only copies
 * (into the app's callback or the stream buffer), never blocks.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "usb/usb_host.h"
#include "usb/cdc_acm_host.h"
#include "usb/vcp_ftdi.h"
#include "sdkconfig.h"
#include "usb/vcp_cp210x.h"
#include "usb/vcp_ch34x.h"
#include "esp_private/cdc_host_common.h"      /* the handle's functions, as the VCP drivers set them */
#include "board.h"
#include "sapp_usbserial.h"

static const char *TAG = "usbser";

#define VID_FTDI 0x0403
#define VID_SILABS 0x10C4
#define VID_WCH 0x1A86
#define FTDI_OUT 0x40       /* vendor request, device-bound */
#define CP210X_OUT 0x41     /* vendor request, interface-bound; request 0, value 1: enable the interface */
#define RX_BUF 32768

typedef struct {
    bool used;
    uint8_t addr;
    uint16_t vid, pid;
    char chip[12];
    char name[40];
} dev_t_;

static bool s_started;
static usb_host_client_handle_t s_client;
static TaskHandle_t s_work;
static SemaphoreHandle_t s_mux;            /* s_devs and the generation */
static dev_t_ s_devs[USBSER_MAX_PORTS];
static uint32_t s_gen;
static char s_event[64];

static SemaphoreHandle_t s_lock;           /* open, close, line changes */
static SemaphoreHandle_t s_closed;         /* close_task() finished */
static cdc_acm_dev_hdl_t s_hdl;
static usbser_port_t s_port;
static usbser_line_t s_line;
static usbser_cfg_t s_cfg;
static volatile usbser_state_t s_state;
static bool s_dtr, s_rts;
static uint32_t s_open_count;              /* successful opens: names the one that is open (usbser_token) */
static atomic_bool s_gone;

static StreamBufferHandle_t s_sb;
static StaticStreamBuffer_t s_sb_struct;
static atomic_uint s_dropped;

/* ------------------------------------------------------------ device tracking */

static const char *chip_of(uint16_t vid, uint16_t pid)
{
    if (vid == VID_FTDI) {
        return "FTDI";
    }
    if (vid == VID_SILABS && (pid == 0xEA60 || pid == 0xEA70 || pid == 0xEA71)) {
        return "CP210x";
    }
    if (vid == VID_WCH && (pid == 0x7522 || pid == 0x7523 || pid == 0x5523)) {
        return "CH34x";
    }
    return NULL;
}

static bool has_cdc_interface(const usb_config_desc_t *cd)
{
    const uint8_t *p = (const uint8_t *)cd, *end = p + cd->wTotalLength;
    while (p + 2 <= end && p[0] >= 2) {
        if (p[1] == 4 && p + 6 <= end && (p[5] == 0x02 || p[5] == 0x0A)) {      /* interface: CDC comm or data */
            return true;
        }
        p += p[0];
    }
    return false;
}

static void str_from_desc(const usb_str_desc_t *d, char *out, size_t cap)
{
    size_t n = 0;
    out[0] = 0;
    if (!d) {
        return;
    }
    int chars = (d->bLength - 2) / 2;
    for (int i = 0; i < chars && n + 1 < cap; i++) {
        uint16_t c = d->wData[i];
        out[n++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[n] = 0;
}

static void post_event(const char *fmt, const dev_t_ *d)
{
    snprintf(s_event, sizeof(s_event), fmt, d->name[0] ? d->name : d->chip, d->vid, d->pid);
    s_gen++;
}

static void probe(uint8_t addr)
{
    usb_device_handle_t dev;
    if (usb_host_device_open(s_client, addr, &dev) != ESP_OK) {
        return;
    }
    const usb_device_desc_t *dd = NULL;
    const usb_config_desc_t *cd = NULL;
    usb_device_info_t info;
    dev_t_ d = {.used = true, .addr = addr};
    bool ok = usb_host_get_device_descriptor(dev, &dd) == ESP_OK && usb_host_get_active_config_descriptor(dev, &cd) == ESP_OK &&
              usb_host_device_info(dev, &info) == ESP_OK && dd->bDeviceClass != USB_CLASS_HUB;
    if (ok) {
        d.vid = dd->idVendor;
        d.pid = dd->idProduct;
        const char *chip = chip_of(d.vid, d.pid);
        if (!chip && has_cdc_interface(cd)) {
            chip = "CDC-ACM";
        }
        if (chip) {
            snprintf(d.chip, sizeof(d.chip), "%s", chip);
            str_from_desc(info.str_desc_product, d.name, sizeof(d.name));
        } else {
            ok = false;
        }
    }
    usb_host_device_close(s_client, dev);
    if (!ok) {
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    for (int i = 0; i < USBSER_MAX_PORTS; i++) {
        if (!s_devs[i].used) {
            s_devs[i] = d;
            post_event("Connected: %s (%04x:%04x)", &d);
            break;
        }
    }
    xSemaphoreGive(s_mux);
}

static bool in_list(const uint8_t *a, int n, uint8_t addr)
{
    for (int i = 0; i < n; i++) {
        if (a[i] == addr) {
            return true;
        }
    }
    return false;
}

static void rescan(void)
{
    uint8_t addrs[16];
    int n = 0;
    if (usb_host_device_addr_list_fill(sizeof(addrs), addrs, &n) != ESP_OK) {
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    for (int i = 0; i < USBSER_MAX_PORTS; i++) {
        if (s_devs[i].used && !in_list(addrs, n, s_devs[i].addr)) {
            post_event("Removed: %s (%04x:%04x)", &s_devs[i]);
            s_devs[i].used = false;
        }
    }
    xSemaphoreGive(s_mux);
    for (int i = 0; i < n; i++) {
        bool known = false;
        xSemaphoreTake(s_mux, portMAX_DELAY);
        for (int k = 0; k < USBSER_MAX_PORTS; k++) {
            known |= s_devs[k].used && s_devs[k].addr == addrs[i];
        }
        xSemaphoreGive(s_mux);
        if (!known) {
            probe(addrs[i]);
        }
    }
}

int usbser_list(usbser_port_t *out, int max)
{
    int n = 0;
    if (!s_mux) {
        return 0;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    for (int i = 0; i < USBSER_MAX_PORTS && n < max; i++) {
        if (s_devs[i].used) {
            usbser_port_t *p = &out[n];
            memset(p, 0, sizeof(*p));
            snprintf(p->id, sizeof(p->id), "usb%d", n);
            p->addr = s_devs[i].addr;
            p->vid = s_devs[i].vid;
            p->pid = s_devs[i].pid;
            snprintf(p->chip, sizeof(p->chip), "%s", s_devs[i].chip);
            snprintf(p->name, sizeof(p->name), "%s", s_devs[i].name[0] ? s_devs[i].name : s_devs[i].chip);
            n++;
        }
    }
    xSemaphoreGive(s_mux);
    return n;
}

bool usbser_changed(uint32_t *gen, char *text, size_t cap)
{
    bool changed;
    if (!s_mux) {
        return false;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    changed = *gen != s_gen;
    if (changed) {
        *gen = s_gen;
        snprintf(text, cap, "%s", s_event);
    }
    xSemaphoreGive(s_mux);
    return changed;
}

static void client_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV && s_work) {
        xTaskNotifyGive(s_work);
    }
}

static void lib_task(void *arg)
{
    (void)arg;
    while (1) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

static void client_task(void *arg)
{
    (void)arg;
    while (1) {
        usb_host_client_handle_events(s_client, portMAX_DELAY);
    }
}

static void work_task(void *arg)
{
    (void)arg;
    while (1) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        rescan();
        if (atomic_exchange(&s_gone, false) && s_state == USBSER_OPEN) {
            s_state = USBSER_LOST;
            ESP_LOGW(TAG, "port lost");
            if (s_cfg.lost) {
                s_cfg.lost(s_cfg.arg);
            }
        }
    }
}

static esp_err_t start_locked(void);

/* Once, whichever task comes first: an app and sapp_radio's link task may both ask. */
esp_err_t usbser_start(void)
{
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    static StaticSemaphore_t mem;
    static SemaphoreHandle_t once;
    portENTER_CRITICAL(&mux);
    if (!once) {
        once = xSemaphoreCreateMutexStatic(&mem);
    }
    portEXIT_CRITICAL(&mux);
    xSemaphoreTake(once, portMAX_DELAY);
    esp_err_t e = start_locked();
    xSemaphoreGive(once);
    return e;
}

static esp_err_t start_locked(void)
{
    if (s_started) {
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateRecursiveMutex();
    s_closed = xSemaphoreCreateBinary();
    s_mux = xSemaphoreCreateMutex();
    uint8_t *mem = heap_caps_malloc(RX_BUF + 1, MALLOC_CAP_SPIRAM);
    if (!s_lock || !s_closed || !s_mux || !mem) {
        return ESP_ERR_NO_MEM;
    }
    s_sb = xStreamBufferCreateStatic(RX_BUF, 1, mem, &s_sb_struct);
    /* USB-A power first, then the host library: a device that is already powered when the
     * library starts is seen at once. */
    board_set_usb_a_5v(true);
    const usb_host_config_t host_cfg = {.skip_phy_setup = false, .intr_flags = ESP_INTR_FLAG_LEVEL1};
    esp_err_t e = usb_host_install(&host_cfg);
    if (e == ESP_OK) {
        if (xTaskCreate(lib_task, "usb-lib", 4096, NULL, 12, NULL) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
    } else if (e == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "USB host library already installed by the app");
    } else {
        ESP_LOGE(TAG, "usb_host_install: %s", esp_err_to_name(e));
        return e;
    }
    const cdc_acm_host_driver_config_t cdc_cfg = {.driver_task_stack_size = 4096, .driver_task_priority = 10, .xCoreID = 0,
                                                  .new_dev_cb = NULL};
    e = cdc_acm_host_install(&cdc_cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "cdc_acm_host_install: %s", esp_err_to_name(e));
        return e;
    }
    const usb_host_client_config_t cc = {.is_synchronous = false,
                                         .max_num_event_msg = 8,
                                         .async = {.client_event_callback = client_cb, .callback_arg = NULL}};
    e = usb_host_client_register(&cc, &s_client);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_client_register: %s", esp_err_to_name(e));
        return e;
    }
    if (xTaskCreate(client_task, "usb-cli", 4096, NULL, 6, NULL) != pdPASS ||
        xTaskCreate(work_task, "usb-work", 4096, NULL, 5, &s_work) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    xTaskNotifyGive(s_work);
    s_started = true;
    return ESP_OK;
}

/* ------------------------------------------------------------ the open port */

static bool rx_cb(const uint8_t *data, size_t len, void *arg)
{
    (void)arg;
    if (s_cfg.rx) {
        s_cfg.rx(data, len, s_cfg.arg);
    } else {
        size_t k = xStreamBufferSend(s_sb, data, len, 0);
        if (k < len) {
            atomic_fetch_add(&s_dropped, (unsigned)(len - k));
        }
    }
    return true;
}

static void event_cb(const cdc_acm_host_dev_event_data_t *ev, void *arg)
{
    (void)arg;
    switch (ev->type) {
    case CDC_ACM_HOST_SERIAL_STATE:
        if (s_cfg.line_errors &&
            (ev->data.serial_state.bFraming || ev->data.serial_state.bParity || ev->data.serial_state.bOverRun)) {
            s_cfg.line_errors(1, s_cfg.arg);
        }
        break;
    case CDC_ACM_HOST_DEVICE_DISCONNECTED:
        atomic_store(&s_gone, true);
        if (s_work) {
            xTaskNotifyGive(s_work);
        }
        break;
    default:
        break;
    }
}

static cdc_acm_line_coding_t coding_of(const usbser_line_t *l)
{
    cdc_acm_line_coding_t lc = {.dwDTERate = l->baud, .bDataBits = l->data_bits ? l->data_bits : 8};
    lc.bCharFormat = l->stop == 15 ? 1 : (l->stop == 20 ? 2 : 0);
    switch (l->parity) {
    case 'O': lc.bParityType = 1; break;
    case 'E': lc.bParityType = 2; break;
    case 'M': lc.bParityType = 3; break;
    case 'S': lc.bParityType = 4; break;
    default: lc.bParityType = 0; break;
    }
    return lc;
}

static esp_err_t set_line_locked(const usbser_line_t *l)
{
    if (!s_hdl) {
        return ESP_ERR_INVALID_STATE;
    }
    cdc_acm_line_coding_t lc = coding_of(l);
    esp_err_t e = cdc_acm_host_line_coding_set(s_hdl, &lc);
    if (e != ESP_OK) {
        return e;
    }
    if (s_port.vid == VID_FTDI) {           /* flow control: FTDI SET_FLOW, wIndex bit 8 = RTS/CTS */
        e = cdc_acm_host_send_custom_request(s_hdl, FTDI_OUT, 0x01, 0, l->rtscts ? 0x0100 : 0, 0, NULL);
    } else if (l->rtscts) {
        e = ESP_ERR_NOT_SUPPORTED;
    }
    s_line = *l;
    return e;
}

static void close_dev(cdc_acm_dev_hdl_t h);

/* A CP210x or CH34x by address. Their drivers only open the first device with a product ID, so for
 * another one (the second of two identical bridges) the driver's functions are taken from that open
 * and put on a handle opened by address. Sets s_hdl. */
static esp_err_t vcp_open_at(const usbser_port_t *port, const cdc_acm_host_device_config_t *dc,
                             const cdc_acm_host_open_config_t *oc)
{
    bool cp = !strcmp(port->chip, "CP210x");
    esp_err_t e = cp ? cp210x_vcp_open(port->pid, 0, dc, &s_hdl) : ch34x_vcp_open(port->pid, 0, dc, &s_hdl);
    if (e != ESP_OK) {
        return e;
    }
    usb_device_info_t info;
    if (usb_host_device_info(s_hdl->dev_hdl, &info) == ESP_OK && info.dev_addr == port->addr) {
        return ESP_OK;
    }
    const cdc_acm_intf_t func = s_hdl->intf_func;
    close_dev(s_hdl);
    s_hdl = NULL;
    e = cdc_acm_host_open(oc, &s_hdl);
    if (e != ESP_OK) {
        return e;
    }
    s_hdl->intf_func = func;
    if (cp) {
        e = cdc_acm_host_send_custom_request(s_hdl, CP210X_OUT, 0, 1, s_hdl->data.intf_desc->bInterfaceNumber, 0, NULL);
        if (e != ESP_OK) {
            close_dev(s_hdl);
            s_hdl = NULL;
            return e;
        }
    }
    xStreamBufferReset(s_sb);       /* nothing of the other bridge's */
    atomic_store(&s_gone, false);
    return ESP_OK;
}

/* Opens `port`; s_lock held, no port open. */
static esp_err_t open_locked(const usbser_port_t *port, const usbser_line_t *line, const usbser_cfg_t *cfg)
{
    s_cfg = cfg ? *cfg : (usbser_cfg_t){0};
    uint16_t out_sz = s_cfg.out_buffer_size ? s_cfg.out_buffer_size : 512;
    xStreamBufferReset(s_sb);
    atomic_store(&s_dropped, 0);
    atomic_store(&s_gone, false);
    const cdc_acm_host_device_config_t dc = {.connection_timeout_ms = 2000,
                                             .out_buffer_size = out_sz,
                                             .in_buffer_size = s_cfg.in_buffer_size,
                                             .event_cb = event_cb,
                                             .data_cb = rx_cb,
                                             .user_arg = NULL};
    const cdc_acm_host_open_config_t oc = {.vid = port->vid, .pid = port->pid, .interface_idx = 0, .dev_addr = port->addr,
                                           .connection_timeout_ms = 2000, .out_buffer_size = out_sz,
                                           .in_buffer_size = s_cfg.in_buffer_size,
                                           .event_cb = event_cb, .data_cb = rx_cb, .user_arg = NULL};
    esp_err_t e;
    if (port->vid == VID_FTDI) {
#if CONFIG_SAPP_USBSERIAL_FTDI
        e = ftdi_vcp_open(port->pid, 0, &dc, &s_hdl);
#else
        e = ESP_ERR_NOT_SUPPORTED;      /* left out of this build (Kconfig) */
#endif
    } else if (!strcmp(port->chip, "CP210x") || !strcmp(port->chip, "CH34x")) {
        e = vcp_open_at(port, &dc, &oc);
    } else {
        e = cdc_acm_host_open(&oc, &s_hdl);
    }
    if (e != ESP_OK) {
        s_hdl = NULL;
        return e;
    }
    s_port = *port;
    esp_err_t le = set_line_locked(line);
    if (le != ESP_OK && le != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "line coding: %s", esp_err_to_name(le));
    }
    s_line = *line;
    s_dtr = s_cfg.dtr;
    s_rts = s_cfg.rts;
    cdc_acm_host_set_control_line_state(s_hdl, s_dtr, s_rts);
    s_state = USBSER_OPEN;
    s_open_count++;
    return ESP_OK;
}

esp_err_t usbser_open(const usbser_port_t *port, const usbser_line_t *line, const usbser_cfg_t *cfg)
{
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    usbser_close();
    esp_err_t e = open_locked(port, line, cfg);
    xSemaphoreGiveRecursive(s_lock);
    return e;
}

esp_err_t usbser_open_if_free(const usbser_port_t *port, const usbser_line_t *line, const usbser_cfg_t *cfg,
                              uint32_t *token)
{
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    esp_err_t e = s_state == USBSER_CLOSED ? open_locked(port, line, cfg) : ESP_ERR_INVALID_STATE;
    if (e == ESP_OK) {
        *token = s_open_count;
    }
    xSemaphoreGiveRecursive(s_lock);
    return e;
}

uint32_t usbser_token(void)
{
    return s_open_count;
}

bool usbser_lock_token(uint32_t token)
{
    if (!s_lock) {
        return false;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    if (s_state != USBSER_CLOSED && s_open_count == token) {
        return true;
    }
    xSemaphoreGiveRecursive(s_lock);
    return false;
}

void usbser_unlock(void)
{
    xSemaphoreGiveRecursive(s_lock);
}

/*
 * cdc_acm_host_close() halts and flushes the receive endpoint, then releases the interface at once,
 * and aborts the program if that fails. The release fails while the flushed transfer has not yet
 * come back through the CDC-ACM driver's task (core 0, priority 10). Called from a task on the other
 * core, the release can win that race: it did on the Tab5, closing after a stalled flash write.
 * Closing from a task on core 0 below the driver's priority lets the driver's task run the moment
 * the flush wakes it. Never close from the rx callback (that runs on the driver's task).
 */
static void close_task(void *arg)
{
    cdc_acm_host_close((cdc_acm_dev_hdl_t)arg);
    xSemaphoreGive(s_closed);
    vTaskDelete(NULL);
}

static void close_dev(cdc_acm_dev_hdl_t h)
{
    if (xTaskCreatePinnedToCore(close_task, "usb-close", 4096, h, 4, NULL, 0) == pdPASS) {
        xSemaphoreTake(s_closed, portMAX_DELAY);
    } else {
        cdc_acm_host_close(h);
    }
}

void usbser_close(void)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    if (s_hdl) {
        close_dev(s_hdl);
        s_hdl = NULL;
    }
    s_state = USBSER_CLOSED;
    xSemaphoreGiveRecursive(s_lock);
}

usbser_state_t usbser_state(void)
{
    return s_state;
}

bool usbser_current(usbser_port_t *port, usbser_line_t *line)
{
    if (s_state == USBSER_CLOSED) {
        return false;
    }
    if (port) {
        *port = s_port;
    }
    if (line) {
        *line = s_line;
    }
    return true;
}

esp_err_t usbser_set_line(const usbser_line_t *line)
{
    if (s_state != USBSER_OPEN) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    esp_err_t e = set_line_locked(line);
    xSemaphoreGiveRecursive(s_lock);
    return e;
}

esp_err_t usbser_set_baud(uint32_t baud)
{
    usbser_line_t l = s_line;
    l.baud = baud;
    esp_err_t e = usbser_set_line(&l);
    return e == ESP_ERR_NOT_SUPPORTED ? ESP_OK : e;     /* flow control the adapter lacks: the rate is set */
}

esp_err_t usbser_set_ctrl(bool dtr, bool rts)
{
    if (s_state != USBSER_OPEN || !s_hdl) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t e = cdc_acm_host_set_control_line_state(s_hdl, dtr, rts);
    if (e == ESP_OK) {
        s_dtr = dtr;
        s_rts = rts;
    }
    return e;
}

void usbser_get_ctrl(bool *dtr, bool *rts)
{
    *dtr = s_dtr;
    *rts = s_rts;
}

esp_err_t usbser_send(const uint8_t *data, size_t len, uint32_t timeout_ms)
{
    if (s_state != USBSER_OPEN || !s_hdl || !len) {
        return ESP_ERR_INVALID_STATE;
    }
    return cdc_acm_host_data_tx_blocking(s_hdl, data, len, timeout_ms);
}

esp_err_t usbser_break(uint32_t ms)
{
    if (s_state != USBSER_OPEN || !s_hdl) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_port.vid == VID_FTDI) {           /* FTDI: bit 14 of the line control word */
        uint16_t par = s_line.parity == 'O' ? 1 : s_line.parity == 'E' ? 2 : s_line.parity == 'M' ? 3 : s_line.parity == 'S' ? 4 : 0;
        uint16_t w = (uint16_t)(s_line.data_bits | (par << 8) | ((s_line.stop == 15 ? 1 : s_line.stop == 20 ? 2 : 0) << 11));
        esp_err_t e = cdc_acm_host_send_custom_request(s_hdl, FTDI_OUT, 0x04, (uint16_t)(w | 0x4000), 0, 0, NULL);
        if (e != ESP_OK) {
            return e;
        }
        vTaskDelay(pdMS_TO_TICKS(ms));
        return cdc_acm_host_send_custom_request(s_hdl, FTDI_OUT, 0x04, w, 0, 0, NULL);
    }
    if (!strcmp(s_port.chip, "CH34x")) {
        return ESP_ERR_NOT_SUPPORTED;       /* the driver has no break for it */
    }
    return cdc_acm_host_send_break(s_hdl, (uint16_t)ms);
}

/* ------------------------------------------------------------ the built-in receive buffer */

esp_err_t usbser_read(uint8_t *out, size_t len, uint32_t timeout_ms)
{
    int64_t end = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    size_t got = 0;
    while (got < len) {
        if (s_state != USBSER_OPEN) {
            return ESP_ERR_INVALID_STATE;
        }
        int64_t left_us = end - esp_timer_get_time();
        TickType_t wait = left_us > 0 ? pdMS_TO_TICKS((uint32_t)((left_us + 999) / 1000)) : 0;
        /* In slices of 50 ms so that an unplugged adapter is noticed. */
        if (wait > pdMS_TO_TICKS(50)) {
            wait = pdMS_TO_TICKS(50);
        }
        got += xStreamBufferReceive(s_sb, out + got, len - got, wait);
        if (got < len && esp_timer_get_time() >= end) {
            return ESP_ERR_TIMEOUT;
        }
    }
    return ESP_OK;
}

size_t usbser_read_some(uint8_t *out, size_t max, uint32_t timeout_ms)
{
    return s_sb ? xStreamBufferReceive(s_sb, out, max, pdMS_TO_TICKS(timeout_ms)) : 0;
}

void usbser_flush(void)
{
    if (s_sb) {
        xStreamBufferReset(s_sb);
    }
}

uint32_t usbser_dropped(void)
{
    return atomic_load(&s_dropped);
}
