/*
 * USB keyboards and barcode scanners on USB-A, see sapp_usbkbd.h.
 *
 * Tasks:
 *   usb-lib   usb_host_lib_handle_events(), when this component installed the library
 *   hid       the HID driver's own background task: driver and interface callbacks run there
 *   usbkbd    opens new keyboards (the driver callback only queues them): opening sends control
 *             requests, which must not run on the driver's task
 * Reports are turned into keys and lines in the interface callback: kbdrep.c does the work and
 * nothing in it blocks; finished lines go to a queue the app reads.
 */
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "usb/usb_host.h"
#include "usb/hid_host.h"
#include "board.h"
#include "kbdrep.h"
#include "sapp_usbkbd.h"

static const char *TAG = "usbkbd";

#define LINE_QUEUE 8

typedef struct {
    hid_host_device_handle_t dev;   /* NULL: free slot */
    bool has_id;
    kr_state_t st;
    kr_line_t line;
} kbd_t;

static bool s_started;
static QueueHandle_t s_new;         /* hid_host_device_handle_t of interfaces to look at */
static QueueHandle_t s_lines;       /* usbkbd_line_t */
static SemaphoreHandle_t s_mux;     /* s_kbd, s_status, the key callback, injected lines */
static kbd_t s_kbd[USBKBD_MAX];
static kr_line_t s_inject_line;
static usbkbd_status_t s_status;
static uint32_t s_max_gap_us = 30000;
static void (*s_key_fn)(const usbkbd_key_t *key, void *arg);
static void *s_key_arg;

static void lib_task(void *arg)
{
    for (;;) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

/* A finished line (s_mux held) to the queue, dropping the oldest when it is full. */
static void push_line(const kr_line_t *l, bool injected)
{
    usbkbd_line_t out = {0};
    memcpy(out.text, l->text, l->len < sizeof(out.text) ? l->len : sizeof(out.text) - 1);
    out.fast = injected || kr_line_fast(l, s_max_gap_us);
    out.truncated = l->overflow;
    out.injected = injected;
    out.time_us = l->last_us;
    if (xQueueSend(s_lines, &out, 0) != pdTRUE) {
        usbkbd_line_t old;
        xQueueReceive(s_lines, &old, 0);
        xQueueSend(s_lines, &out, 0);
        s_status.lines_dropped++;
    }
    s_status.lines++;
}

static void on_report(kbd_t *k)
{
    uint8_t rep[64];
    size_t len = 0;
    if (hid_host_device_get_raw_input_report_data(k->dev, rep, sizeof(rep), &len) != ESP_OK) {
        return;
    }
    kr_event_t ev[12];
    /* A report-protocol keyboard with report IDs may also send other reports (consumer keys):
     * only the 8 bytes after an ID, or a plain 8-byte report, are keyboard reports. */
    bool id = k->has_id && len >= 9;
    int n = kr_feed(&k->st, rep, len, id, ev, 12);
    if (n <= 0) {
        return;
    }
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_status.reports++;
    for (int i = 0; i < n; i++) {
        usbkbd_key_t key = {.usage = ev[i].usage, .mods = ev[i].mods, .down = ev[i].down};
        key.ch = kr_char(ev[i].usage, ev[i].mods, k->st.caps);
        if (s_key_fn) {
            s_key_fn(&key, s_key_arg);
        }
        if (!key.down) {
            continue;
        }
        s_status.keys++;
        if (key.ch && kr_line_char(&k->line, key.ch, now)) {
            push_line(&k->line, false);
        }
    }
    xSemaphoreGive(s_mux);
}

static kbd_t *slot_of(hid_host_device_handle_t dev)
{
    for (int i = 0; i < USBKBD_MAX; i++) {
        if (s_kbd[i].dev == dev) {
            return &s_kbd[i];
        }
    }
    return NULL;
}

static void iface_cb(hid_host_device_handle_t dev, const hid_host_interface_event_t event, void *arg)
{
    kbd_t *k = slot_of(dev);
    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT:
        if (k) {
            on_report(k);
        }
        break;
    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "keyboard unplugged");
        hid_host_device_close(dev);
        if (k) {
            xSemaphoreTake(s_mux, portMAX_DELAY);
            memset(k, 0, sizeof(*k));
            s_status.keyboards--;
            xSemaphoreGive(s_mux);
        }
        break;
    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "transfer error");
        break;
    default:
        break;
    }
}

static void driver_cb(hid_host_device_handle_t dev, const hid_host_driver_event_t event, void *arg)
{
    if (event == HID_HOST_DRIVER_EVENT_CONNECTED) {
        xQueueSend(s_new, &dev, 0);
    }
}

static void name_of(hid_host_device_handle_t dev, char *out, size_t n, uint16_t *vid, uint16_t *pid)
{
    hid_host_dev_info_t info;
    out[0] = 0;
    if (hid_host_get_device_info(dev, &info) != ESP_OK) {
        return;
    }
    *vid = info.VID;
    *pid = info.PID;
    size_t j = 0;
    for (size_t i = 0; i < HID_STR_DESC_MAX_LENGTH && info.iProduct[i] && j + 1 < n; i++) {
        wchar_t c = info.iProduct[i];
        out[j++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[j] = 0;
}

/* Open one HID interface if it is a keyboard. Runs on our task, not the driver's. */
static void open_iface(hid_host_device_handle_t dev)
{
    hid_host_dev_params_t p;
    if (hid_host_device_get_params(dev, &p) != ESP_OK) {
        return;
    }
    const hid_host_device_config_t cfg = {.callback = iface_cb, .callback_arg = NULL};
    if (hid_host_device_open(dev, &cfg) != ESP_OK) {
        ESP_LOGW(TAG, "open failed (addr %u iface %u)", p.addr, p.iface_num);
        return;
    }
    bool boot = p.sub_class == HID_SUBCLASS_BOOT_INTERFACE && p.proto == HID_PROTOCOL_KEYBOARD;
    bool has_id = false;
    bool keyboard = boot;
    if (!boot) {
        size_t dlen = 0;
        const uint8_t *desc = hid_host_get_report_descriptor(dev, &dlen);
        keyboard = desc && kr_desc_keyboard(desc, dlen, &has_id);
    }
    if (!keyboard) {
        ESP_LOGI(TAG, "HID interface %u at address %u is not a keyboard", p.iface_num, p.addr);
        hid_host_device_close(dev);
        return;
    }
    if (boot) {
        /* The boot report has a fixed layout and no report ID; idle 0 sends reports on change only. */
        hid_class_request_set_protocol(dev, HID_REPORT_PROTOCOL_BOOT);
        hid_class_request_set_idle(dev, 0, 0);
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    kbd_t *k = slot_of(NULL);
    if (k) {
        memset(k, 0, sizeof(*k));
        k->dev = dev;
        k->has_id = has_id;
        kr_reset(&k->st);
        kr_line_reset(&k->line);
        s_status.keyboards++;
        name_of(dev, s_status.name, sizeof(s_status.name), &s_status.vid, &s_status.pid);
    }
    xSemaphoreGive(s_mux);
    if (!k) {
        ESP_LOGW(TAG, "more than %d keyboards: ignoring one", USBKBD_MAX);
        hid_host_device_close(dev);
        return;
    }
    if (hid_host_device_start(dev) != ESP_OK) {
        ESP_LOGW(TAG, "start failed");
    }
    ESP_LOGI(TAG, "keyboard %04x:%04x \"%s\" (%s protocol%s)", s_status.vid, s_status.pid, s_status.name,
             boot ? "boot" : "report", has_id ? ", report IDs" : "");
}

static void open_task(void *arg)
{
    for (;;) {
        hid_host_device_handle_t dev;
        if (xQueueReceive(s_new, &dev, portMAX_DELAY) == pdTRUE) {
            open_iface(dev);
        }
    }
}

esp_err_t usbkbd_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    s_mux = xSemaphoreCreateMutex();
    s_new = xQueueCreate(4, sizeof(hid_host_device_handle_t));
    s_lines = xQueueCreateWithCaps(LINE_QUEUE, sizeof(usbkbd_line_t), MALLOC_CAP_SPIRAM);
    if (!s_mux || !s_new || !s_lines) {
        return ESP_ERR_NO_MEM;
    }
    /* USB-A power first, then the host library: a device already powered is seen at once. */
    board_set_usb_a_5v(true);
    const usb_host_config_t host_cfg = {.skip_phy_setup = false, .intr_flags = ESP_INTR_FLAG_LEVEL1};
    esp_err_t e = usb_host_install(&host_cfg);
    if (e == ESP_OK) {
        if (xTaskCreate(lib_task, "usb-lib", 4096, NULL, 12, NULL) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
    } else if (e == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "USB host library already installed");
    } else {
        ESP_LOGE(TAG, "usb_host_install: %s", esp_err_to_name(e));
        return e;
    }
    const hid_host_driver_config_t cfg = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = 0,
        .callback = driver_cb,
        .callback_arg = NULL,
    };
    e = hid_host_install(&cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "hid_host_install: %s", esp_err_to_name(e));
        return e;
    }
    if (xTaskCreate(open_task, "usbkbd", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    kr_line_reset(&s_inject_line);
    s_status.started = true;
    s_started = true;
    return ESP_OK;
}

bool usbkbd_get_line(usbkbd_line_t *out, uint32_t timeout_ms)
{
    if (!s_started || !out) {
        return false;
    }
    return xQueueReceive(s_lines, out, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void usbkbd_flush(void)
{
    if (s_started) {
        xQueueReset(s_lines);
    }
}

void usbkbd_set_max_gap_ms(uint32_t ms)
{
    s_max_gap_us = ms * 1000;
}

void usbkbd_set_key_cb(void (*fn)(const usbkbd_key_t *key, void *arg), void *arg)
{
    if (s_mux) {
        xSemaphoreTake(s_mux, portMAX_DELAY);
    }
    s_key_fn = fn;
    s_key_arg = arg;
    if (s_mux) {
        xSemaphoreGive(s_mux);
    }
}

void usbkbd_inject(const char *text)
{
    if (!s_started || !text) {
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    int64_t t = esp_timer_get_time();
    kr_line_reset(&s_inject_line);
    for (const char *p = text; *p; p++) {
        kr_line_char(&s_inject_line, *p, t);
    }
    if (kr_line_char(&s_inject_line, '\n', t)) {
        push_line(&s_inject_line, true);
    }
    xSemaphoreGive(s_mux);
}

void usbkbd_status(usbkbd_status_t *st)
{
    if (!s_mux) {
        memset(st, 0, sizeof(*st));
        return;
    }
    xSemaphoreTake(s_mux, portMAX_DELAY);
    *st = s_status;
    xSemaphoreGive(s_mux);
}
