/*
 * Bluetooth LE HID device through the Tab5's ESP32-C6 (see sapp_blehid.h).
 *
 * Bring-up follows esp_hosted's host_bluedroid_host_only example: connect to the slave, init and
 * enable its BT controller, attach esp_hosted's VHCI to Bluedroid, start Bluedroid. The HID
 * service is IDF's esp_hid (BLE device over GATTS). The approach was checked against
 * Tab5-HID-Device by Hiroki Kawakami (MIT), which runs BLE HID on the same hardware.
 *
 * Threads: the Bluedroid callbacks run on its BTC task, esp_hid's events on its own event loop,
 * the sink on sapp_usbhid's HID task, the API on whoever calls it. Shared state is small: single
 * word fields written in one place each, read anywhere.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_bluedroid_hci.h"
#include "esp_hidd.h"
#include "esp_hidd_gatts.h"
#include "esp_hosted.h"
#include "esp_hosted_bluedroid.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sapp_settings.h"
#include "sapp_usbhid.h"
#include "sapp_blehid.h"

static const char *TAG = "blehid";

/* ------------------------------------------------------------ report map */

/* The same reports as sapp_usbhid sends on USB-C (TinyUSB's descriptors, expanded), each by its
 * own ID. */
enum { RID_KBD = 1, RID_REL = 2, RID_CONSUMER = 3, RID_SYSTEM = 4, RID_ABS = 5 };

static const uint8_t s_map[] = {
    /* boot keyboard with the LED output report (TinyUSB's TUD_HID_REPORT_DESC_KEYBOARD) */
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, RID_KBD, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00,
    0x25, 0x01, 0x95, 0x08, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x05, 0x08,
    0x19, 0x01, 0x29, 0x05, 0x95, 0x05, 0x75, 0x01, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x05, 0x07, 0x19, 0x00, 0x2A, 0xFF, 0x00, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x95, 0x06, 0x75, 0x08,
    0x81, 0x00, 0xC0,
    /* relative mouse: 5 buttons, x, y, wheel, pan (TUD_HID_REPORT_DESC_MOUSE) */
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, RID_REL, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01,
    0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x03,
    0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F, 0x95, 0x02, 0x75, 0x08,
    0x81, 0x06, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x95, 0x01, 0x75, 0x08, 0x81, 0x06, 0x05, 0x0C,
    0x0A, 0x38, 0x02, 0x15, 0x81, 0x25, 0x7F, 0x95, 0x01, 0x75, 0x08, 0x81, 0x06, 0xC0, 0xC0,
    /* consumer control, one 16-bit usage (TUD_HID_REPORT_DESC_CONSUMER) */
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, RID_CONSUMER, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00,
    0x2A, 0xFF, 0x03, 0x95, 0x01, 0x75, 0x10, 0x81, 0x00, 0xC0,
    /* system control: power, sleep, wake as a 2-bit index (TUD_HID_REPORT_DESC_SYSTEM_CONTROL) */
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, RID_SYSTEM, 0x15, 0x01, 0x25, 0x03, 0x95, 0x01, 0x75,
    0x02, 0x09, 0x81, 0x09, 0x82, 0x09, 0x83, 0x81, 0x00, 0x95, 0x01, 0x75, 0x06, 0x81, 0x01, 0xC0,
    /* absolute pointer, X/Y 0..32767 across the screen (as sapp_usbhid's) */
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, RID_ABS, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29,
    0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x03, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x00, 0x00, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81,
    0x02, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0x05, 0x0C, 0x0A, 0x38,
    0x02, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xC0, 0xC0,
};

static const uint8_t s_rid[] = {
    [HID_OUT_KBD] = RID_KBD, [HID_OUT_REL] = RID_REL, [HID_OUT_ABS] = RID_ABS,
    [HID_OUT_CONSUMER] = RID_CONSUMER, [HID_OUT_SYSTEM] = RID_SYSTEM,
};

/* ------------------------------------------------------------ state */

static blehid_cfg_t s_cfg;
static char s_name[32];
static volatile blehid_state_t s_state = BLE_OFF;
static volatile bool s_on;              /* wanted on (the user) */
static volatile bool s_stack;           /* Bluedroid and the HID service are up */
static volatile bool s_starting;
static esp_hidd_dev_t *s_dev;
static volatile int64_t s_pair_until;   /* esp_timer time the pairing window shuts, 0 = shut */
static volatile uint32_t s_passkey;
static volatile bool s_pk_shown;
static volatile bool s_new_pairing;     /* the link being set up is a new pairing */
static uint8_t s_peer[6];
static volatile bool s_linked;          /* a computer is connected (encrypted or not) */
static volatile uint32_t s_reports, s_lost;
static char s_err[48];
static void (*s_notify)(void);
static esp_timer_handle_t s_pair_timer;
/* advertising: what was asked, and which data sets Bluedroid has confirmed (bit 0 adv, 1 rsp) */
static volatile bool s_adv_want, s_adv_on;
static volatile uint8_t s_adv_data;

static esp_ble_adv_params_t s_adv_params = {
    .adv_int_min = 0x30,                /* 30-50 ms: found quickly, not much airtime */
    .adv_int_max = 0x50,
    .adv_type = ADV_TYPE_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

static void notify(void)
{
    void (*cb)(void) = s_notify;
    if (cb) {
        cb();
    }
}

static bool window_open(void)
{
    int64_t t = s_pair_until;
    return t && esp_timer_get_time() < t;
}

static int bonded_count(void)
{
    if (!s_stack) {
        return 0;
    }
    int n = esp_ble_get_bond_device_num();
    return n > 0 ? n : 0;
}

/* ------------------------------------------------------------ state and advertising */

static volatile bool s_enc;             /* the link is encrypted */

static void update_state(void)
{
    blehid_state_t st;
    if (!s_on) {
        st = BLE_OFF;
    } else if (s_err[0]) {
        st = BLE_FAILED;
    } else if (!s_stack) {
        st = BLE_STARTING;
    } else if (s_linked) {
        st = s_enc ? BLE_READY : BLE_CONNECTED;
    } else {
        st = s_adv_want ? BLE_ADVERTISING : BLE_IDLE;
    }
    s_state = st;
}

/* Advertise while on and not linked, if something is paired or the pairing window is open. */
static void adv_update(void)
{
    bool want = s_on && s_stack && !s_linked && (window_open() || bonded_count() > 0);
    s_adv_want = want;
    if (want && !s_adv_on && s_adv_data == 3) {
        esp_ble_gap_start_advertising(&s_adv_params);
    } else if (!want && s_adv_on) {
        esp_ble_gap_stop_advertising();
    }
    update_state();
}

/* Advertising: flags, appearance and the HID service; the name in the scan response. */
static void adv_config(void)
{
    static uint8_t hid_uuid[16] = {0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80,
                                   0x00, 0x10, 0x00, 0x00, 0x12, 0x18, 0x00, 0x00};
    esp_ble_adv_data_t adv = {
        .set_scan_rsp = false,
        .appearance = ESP_HID_APPEARANCE_KEYBOARD,
        .service_uuid_len = sizeof(hid_uuid),
        .p_service_uuid = hid_uuid,
        .flag = ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT,
    };
    esp_ble_adv_data_t rsp = {.set_scan_rsp = true, .include_name = true};
    s_adv_data = 0;
    esp_ble_gap_config_adv_data(&adv);
    esp_ble_gap_config_adv_data(&rsp);
}

static void open_window(int seconds)
{
    if (seconds <= 0) {
        seconds = 120;
    }
    s_pair_until = esp_timer_get_time() + (int64_t)seconds * 1000000;
    esp_timer_stop(s_pair_timer);
    esp_timer_start_once(s_pair_timer, (uint64_t)seconds * 1000000u);
    ESP_LOGI(TAG, "pairing open for %d s", seconds);
}

static void on_pair_timer(void *arg)
{
    (void)arg;
    s_pair_until = 0;
    s_pk_shown = false;
    ESP_LOGI(TAG, "pairing window shut");
    if (s_stack) {
        adv_update();
    }
    notify();
}

static void close_window(void)
{
    s_pair_until = 0;
    esp_timer_stop(s_pair_timer);
}

static void peer_str(const uint8_t *a, char *out, size_t len)
{
    snprintf(out, len, "%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
}

/* ------------------------------------------------------------ Bluedroid callbacks (BTC task) */

static void gap_cb(esp_gap_ble_cb_event_t ev, esp_ble_gap_cb_param_t *p)
{
    switch (ev) {
    case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT:
        s_adv_data |= 1;
        adv_update();
        break;
    case ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT:
        s_adv_data |= 2;
        adv_update();
        break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
        if (p->adv_start_cmpl.status == ESP_BT_STATUS_SUCCESS) {
            s_adv_on = true;
            ESP_LOGI(TAG, "advertising as \"%s\"%s", s_name, window_open() ? " (pairing open)" : "");
            if (!s_adv_want) {
                esp_ble_gap_stop_advertising();
            }
        } else {
            ESP_LOGW(TAG, "advertising did not start: status %d", p->adv_start_cmpl.status);
        }
        update_state();
        notify();
        break;
    case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT:
        s_adv_on = false;
        if (s_adv_want && !s_linked) {
            adv_update();
        }
        update_state();
        notify();
        break;
    case ESP_GAP_BLE_SEC_REQ_EVT: {
        /* a computer asks to pair (a paired one only re-encrypts and never gets here) */
        bool ok = window_open();
        s_new_pairing = ok;
        if (!ok) {
            ESP_LOGW(TAG, "a computer that is not paired asked to pair: refused (open pairing first)");
        }
        esp_ble_gap_security_rsp(p->ble_security.ble_req.bd_addr, ok);
        break;
    }
    case ESP_GAP_BLE_PASSKEY_NOTIF_EVT:
        if (!window_open()) {
            esp_ble_gap_disconnect(p->ble_security.key_notif.bd_addr);
            break;
        }
        s_passkey = p->ble_security.key_notif.passkey;
        s_pk_shown = true;
        s_new_pairing = true;
        ESP_LOGI(TAG, "pairing: type %06u on the computer", (unsigned)s_passkey);
        notify();
        break;
    case ESP_GAP_BLE_NC_REQ_EVT:
        /* not with a display-only Tab5; refuse rather than accept blind */
        esp_ble_confirm_reply(p->ble_security.key_notif.bd_addr, false);
        break;
    case ESP_GAP_BLE_PASSKEY_REQ_EVT:
        esp_ble_passkey_reply(p->ble_security.ble_req.bd_addr, false, 0);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT: {
        esp_ble_auth_cmpl_t *a = &p->ble_security.auth_cmpl;
        s_pk_shown = false;
        if (a->success) {
            s_enc = true;
            if (s_new_pairing) {
                close_window();
            }
            char b[20];
            peer_str(s_peer, b, sizeof(b));
            ESP_LOGI(TAG, "%s %s: reports go to it", s_new_pairing ? "paired with" : "connected to", b);
        } else {
            ESP_LOGW(TAG, "pairing or encryption failed (reason 0x%x): dropping the link", a->fail_reason);
            esp_ble_gap_disconnect(a->bd_addr);
        }
        s_new_pairing = false;
        adv_update();
        notify();
        break;
    }
    case ESP_GAP_BLE_REMOVE_BOND_DEV_COMPLETE_EVT:
        adv_update();
        notify();
        break;
    default:
        break;
    }
}

static void gatts_cb(esp_gatts_cb_event_t ev, esp_gatt_if_t gif, esp_ble_gatts_cb_param_t *p)
{
    if (ev == ESP_GATTS_CONNECT_EVT && !s_linked) {
        memcpy(s_peer, p->connect.remote_bda, sizeof(s_peer));
        s_linked = true;
        s_enc = false;
        s_adv_on = false;               /* a connection ends advertising */
        update_state();
        notify();
    } else if (ev == ESP_GATTS_DISCONNECT_EVT && s_linked) {
        s_linked = false;
        s_enc = false;
        s_pk_shown = false;
        s_new_pairing = false;
        ESP_LOGI(TAG, "disconnected (reason 0x%x)", p->disconnect.reason);
        adv_update();
        notify();
    }
    esp_hidd_gatts_event_handler(ev, gif, p);
}

static void hidd_cb(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_hidd_event_data_t *e = data;
    switch (id) {
    case ESP_HIDD_START_EVENT:
        s_stack = true;
        ESP_LOGI(TAG, "HID service up, %d computer(s) paired", bonded_count());
        adv_config();
        if (s_on && bonded_count() == 0) {
            open_window(0);
        }
        adv_update();
        notify();
        break;
    case ESP_HIDD_OUTPUT_EVENT:
        if (e->output.report_id == RID_KBD && e->output.length >= 1) {
            usbhid_sink_leds(e->output.data[0]);
        }
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------ the sink (HID task) */

static bool sink_ready(void)
{
    return s_state == BLE_READY && s_dev;
}

static bool sink_send(hid_out_t what, const uint8_t *r, uint16_t len)
{
    uint8_t buf[8];
    if (len > sizeof(buf) || (unsigned)what >= sizeof(s_rid)) {
        return false;
    }
    memcpy(buf, r, len);
    /* waits for Bluedroid to confirm the notification: this paces typing to the link */
    if (esp_hidd_dev_input_set(s_dev, 0, s_rid[what], buf, len) != ESP_OK) {
        s_lost++;
        return false;
    }
    s_reports++;
    return true;
}

static const hid_sink_t s_sink = {.ready = sink_ready, .send = sink_send};

/* ------------------------------------------------------------ bring-up */

static esp_err_t fail(const char *what, esp_err_t e)
{
    snprintf(s_err, sizeof(s_err), "%s: %s", what, esp_err_to_name(e));
    ESP_LOGE(TAG, "%s", s_err);
    return e == ESP_OK ? ESP_FAIL : e;
}

static esp_err_t stack_up(void)
{
    esp_err_t e;
    if (esp_hosted_connect_to_slave() != 0) {
        return fail("no link to the C6", ESP_FAIL);
    }
    if ((e = esp_hosted_bt_controller_init()) != ESP_OK) {
        return fail("C6 BT controller init", e);
    }
    if ((e = esp_hosted_bt_controller_enable()) != ESP_OK) {
        return fail("C6 BT controller enable", e);
    }
    hosted_hci_bluedroid_open();
    esp_bluedroid_hci_driver_operations_t ops = {
        .send = hosted_hci_bluedroid_send,
        .check_send_available = hosted_hci_bluedroid_check_send_available,
        .register_host_callback = hosted_hci_bluedroid_register_host_callback,
    };
    if ((e = esp_bluedroid_attach_hci_driver(&ops)) != ESP_OK) {
        return fail("attach HCI", e);
    }
    if ((e = esp_bluedroid_init()) != ESP_OK) {
        return fail("Bluedroid init", e);
    }
    if ((e = esp_bluedroid_enable()) != ESP_OK) {
        return fail("Bluedroid enable", e);
    }
    if ((e = esp_ble_gap_register_callback(gap_cb)) != ESP_OK) {
        return fail("GAP callback", e);
    }
    if ((e = esp_ble_gatts_register_callback(gatts_cb)) != ESP_OK) {
        return fail("GATTS callback", e);
    }
    esp_ble_gap_set_device_name(s_name);

    /* LE Secure Connections, bonded. The Tab5 shows the passkey and the computer types it
     * (display only); a computer with no keyboard falls back to pairing without one, which
     * the pairing window still guards. */
    esp_ble_auth_req_t auth = ESP_LE_AUTH_REQ_SC_MITM_BOND;
    esp_ble_io_cap_t io = ESP_IO_CAP_OUT;
    uint8_t key_size = 16;
    uint8_t keys = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t only_spec = ESP_BLE_ONLY_ACCEPT_SPECIFIED_AUTH_DISABLE;
    uint8_t oob = ESP_BLE_OOB_DISABLE;
    esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth, sizeof(auth));
    esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &io, sizeof(io));
    esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, sizeof(key_size));
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &keys, sizeof(keys));
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &keys, sizeof(keys));
    esp_ble_gap_set_security_param(ESP_BLE_SM_ONLY_ACCEPT_SPECIFIED_SEC_AUTH, &only_spec, sizeof(only_spec));
    esp_ble_gap_set_security_param(ESP_BLE_SM_OOB_SUPPORT, &oob, sizeof(oob));

    static esp_hid_raw_report_map_t map = {.data = s_map, .len = sizeof(s_map)};
    static esp_hid_device_config_t dc;
    dc = (esp_hid_device_config_t){
        .vendor_id = 0x303A,
        .product_id = s_cfg.pid ? s_cfg.pid : 0x4004,
        .version = 0x0100,
        .device_name = s_name,
        .manufacturer_name = "Sentinel",
        .serial_number = "1",
        .report_maps = &map,
        .report_maps_len = 1,
    };
    if ((e = esp_hidd_dev_init(&dc, ESP_HID_TRANSPORT_BLE, hidd_cb, &s_dev)) != ESP_OK) {
        return fail("HID service", e);
    }
    return ESP_OK;      /* ESP_HIDD_START_EVENT follows: s_stack, advertising */
}

static void start_task(void *arg)
{
    (void)arg;
    int64_t t0 = esp_timer_get_time();
    if (stack_up() == ESP_OK) {
        ESP_LOGI(TAG, "Bluetooth up in %d ms", (int)((esp_timer_get_time() - t0) / 1000));
    }
    s_starting = false;
    update_state();
    notify();
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------ API */

esp_err_t blehid_set_on(bool on)
{
    if (on == s_on && (on ? s_state != BLE_FAILED : true)) {
        return ESP_OK;
    }
    s_on = on;
    cfg_set_int("ble", on ? 1 : 0);
    if (!on) {
        usbhid_set_sink(NULL);
        close_window();
        s_pk_shown = false;
        if (s_stack) {
            if (s_linked) {
                esp_ble_gap_disconnect(s_peer);
            }
            adv_update();
        }
        update_state();
        notify();
        ESP_LOGI(TAG, "Bluetooth off: HID output back on USB-C");
        return ESP_OK;
    }
    usbhid_set_sink(&s_sink);
    if (s_err[0]) {
        /* the stack failed to come up once; Bluedroid cannot be retried in place */
        update_state();
        notify();
        return ESP_FAIL;
    }
    if (!s_stack) {
        if (!s_starting) {
            s_starting = true;
            if (xTaskCreate(start_task, "blestart", 6144, NULL, 5, NULL) != pdPASS) {
                s_starting = false;
                return fail("start task", ESP_ERR_NO_MEM);
            }
        }
    } else {
        if (bonded_count() == 0) {
            open_window(0);
        }
        adv_update();
    }
    update_state();
    notify();
    ESP_LOGI(TAG, "Bluetooth on: HID output goes to the paired computer");
    return ESP_OK;
}

bool blehid_is_on(void)
{
    return s_on;
}

esp_err_t blehid_pair(int seconds)
{
    if (!s_on) {
        return ESP_ERR_INVALID_STATE;
    }
    open_window(seconds);
    if (s_stack) {
        adv_update();
    }
    update_state();
    notify();
    return ESP_OK;
}

esp_err_t blehid_forget(void)
{
    if (!s_stack) {
        return ESP_ERR_INVALID_STATE;
    }
    int n = esp_ble_get_bond_device_num();
    if (n > 0) {
        esp_ble_bond_dev_t *list = calloc((size_t)n, sizeof(*list));
        if (!list) {
            return ESP_ERR_NO_MEM;
        }
        esp_ble_get_bond_device_list(&n, list);
        for (int i = 0; i < n; i++) {
            esp_ble_remove_bond_device(list[i].bd_addr);
        }
        free(list);
    }
    if (s_linked) {
        esp_ble_gap_disconnect(s_peer);
    }
    ESP_LOGI(TAG, "forgot %d computer(s)", n > 0 ? n : 0);
    if (s_on) {
        open_window(0);             /* nothing is bonded now: pairing opens, as the README says */
    }
    return ESP_OK;
}

void blehid_status(blehid_status_t *st)
{
    memset(st, 0, sizeof(*st));
    st->state = s_state;
    int64_t t = s_pair_until, now = esp_timer_get_time();
    st->pairing_s = t && now < t ? (int)((t - now) / 1000000) + 1 : 0;
    st->passkey_shown = s_pk_shown;
    st->passkey = s_passkey;
    st->bonded = bonded_count();
    if (s_linked) {
        memcpy(st->peer, s_peer, sizeof(st->peer));
    }
    st->reports = s_reports;
    st->lost = s_lost;
    snprintf(st->name, sizeof(st->name), "%s", s_name);
    snprintf(st->err, sizeof(st->err), "%s", s_err);
}

const char *blehid_state_str(blehid_state_t st)
{
    static const char *const names[] = {"off", "starting", "idle", "advertising", "connected", "ready", "failed"};
    return (unsigned)st < sizeof(names) / sizeof(names[0]) ? names[st] : "?";
}

void blehid_set_notify(void (*cb)(void))
{
    s_notify = cb;
}

/* ------------------------------------------------------------ console */

static void cmd_ble(int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "";
    esp_err_t e;
    if (!strcmp(sub, "on") || !strcmp(sub, "off")) {
        e = blehid_set_on(sub[1] == 'n');
        if (e != ESP_OK) {
            console_err("ble %s: %s", sub, s_err[0] ? s_err : esp_err_to_name(e));
        } else {
            console_ok("ble %s", sub);
        }
        return;
    }
    if (!strcmp(sub, "pair")) {
        int secs = argc > 2 ? atoi(argv[2]) : 0;
        e = blehid_pair(secs);
        if (e != ESP_OK) {
            console_err("ble pair: turn Bluetooth on first (ble on)");
        } else {
            console_ok("ble pair: open for %d s", secs > 0 ? secs : 120);
        }
        return;
    }
    if (!strcmp(sub, "forget")) {
        e = blehid_forget();
        if (e != ESP_OK) {
            console_err("ble forget: %s", e == ESP_ERR_INVALID_STATE ? "Bluetooth has not been on since start" : esp_err_to_name(e));
        } else {
            console_ok("ble forget");
        }
        return;
    }
    if (sub[0]) {
        console_err("usage: ble [on | off | pair [seconds] | forget]");
        return;
    }
    blehid_status_t st;
    blehid_status(&st);
    char pk[8] = "-", peer[20] = "-";
    if (st.passkey_shown) {
        snprintf(pk, sizeof(pk), "%06u", (unsigned)st.passkey);
    }
    if (st.state == BLE_CONNECTED || st.state == BLE_READY) {
        peer_str(st.peer, peer, sizeof(peer));
    }
    console_ok("ble %s pairing %d passkey %s bonded %d peer %s reports %u lost %u name \"%s\"%s%s",
               blehid_state_str(st.state), st.pairing_s, pk, st.bonded, peer, (unsigned)st.reports,
               (unsigned)st.lost, st.name, st.err[0] ? " error " : "", st.err);
}

void blehid_init(const blehid_cfg_t *cfg)
{
    if (cfg) {
        s_cfg = *cfg;
    }
    if (!cfg_get_str("ble_name", s_name, sizeof(s_name)) || !s_name[0]) {
        const sapp_info_t *ai = sapp_info();
        snprintf(s_name, sizeof(s_name), "%s", s_cfg.name ? s_cfg.name : ai && ai->name ? ai->name : "Sentinel");
    }
    const esp_timer_create_args_t ta = {.callback = on_pair_timer, .name = "ble-pair"};
    esp_timer_create(&ta, &s_pair_timer);
    console_register("ble", "ble [on | off | pair [s] | forget]: Bluetooth keyboard and mouse", cmd_ble);
    if (cfg_get_int("ble", 0) == 1) {
        blehid_set_on(true);
    }
}
