/*
 * BLE HID host for device tests of sapp_blehid: this Tab5 plays the computer.
 *
 * Not an app for people. It brings up Bluetooth through the C6 (the same esp-hosted bring-up
 * as sapp_blehid) as a central with a keyboard-only pairing role, so a Tab5 running an app with
 * sapp_blehid shows a passkey and this one types it. Everything is driven from the console:
 *
 *   hscan [s]             scan for s seconds (default 5); one line per advertiser:
 *                         dev <addr> type <t> rssi <r> hid <0|1> name "<name>"
 *   hopen <addr> [type]   connect and open the HID device in the background (see hstat)
 *   hpass <n>             answer a passkey request with n
 *   hstat                 host <state> peer <addr|-> pkreq <0|1> enc <0|1> auth <ok|fail N|->
 *                         bonded <n> reports <n> close <reason|-> name "<name>"[ error <text>]
 *   hrep [clear]          the last 64 input reports: rep <i> rid <id> len <n> <hex>
 *   hleds <n>             send the keyboard LED output report (report 1) with value n
 *   hclose                close the connection
 *   hforget               remove every bond
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_bluedroid_hci.h"
#include "esp_hidh.h"
#include "esp_hidh_gattc.h"
#include "esp_hosted.h"
#include "esp_hosted_bluedroid.h"
#include "sapp.h"
#include "sapp_console.h"

static const char *TAG = "blehost";

typedef enum { H_DOWN, H_STARTING, H_IDLE, H_OPENING, H_OPEN, H_CLOSED, H_FAILED } hstate_t;
static const char *const STATE_STR[] = {"down", "starting", "idle", "opening", "open", "closed", "failed"};

static volatile hstate_t s_state = H_DOWN;
static char s_err[64];
static esp_hidh_dev_t *volatile s_dev;
static esp_bd_addr_t s_peer;
static bool s_have_peer;
static volatile bool s_pkreq, s_enc;
static volatile int s_auth;           /* 0 none yet, 1 ok, -N failed with reason N */
static volatile int s_close_reason = -1;
static char s_name[32];

/* ------------------------------------------------------------ scan results */

#define MAX_DEV 24
typedef struct {
    esp_bd_addr_t bda;
    uint8_t type;
    int rssi;
    bool hid;
    char name[32];
} dev_t_;
static dev_t_ s_devs[MAX_DEV];
static int s_ndev;
static SemaphoreHandle_t s_scan_done, s_param_done;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* ------------------------------------------------------------ input reports */

#define MAX_REP 64
typedef struct {
    uint16_t rid;
    uint8_t len;
    uint8_t data[16];
} rep_t;
static rep_t s_reps[MAX_REP];
static unsigned s_nrep;   /* total since the last clear; the ring keeps the last MAX_REP */

static void fmt_bda(char *out, const uint8_t *b)
{
    sprintf(out, "%02x:%02x:%02x:%02x:%02x:%02x", b[0], b[1], b[2], b[3], b[4], b[5]);
}

static bool parse_bda(const char *s, esp_bd_addr_t out)
{
    unsigned v[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        if (v[i] > 0xff) {
            return false;
        }
        out[i] = (uint8_t)v[i];
    }
    return true;
}

static void set_err(const char *what, esp_err_t e)
{
    snprintf(s_err, sizeof(s_err), "%s: %s", what, esp_err_to_name(e));
    ESP_LOGE(TAG, "%s", s_err);
}

/* ------------------------------------------------------------ GAP */

static void on_scan_result(esp_ble_gap_cb_param_t *p)
{
    uint8_t *adv = p->scan_rst.ble_adv;
    uint16_t total = p->scan_rst.adv_data_len + p->scan_rst.scan_rsp_len;
    uint8_t len = 0;
    const uint8_t *nm = esp_ble_resolve_adv_data_by_type(adv, total, ESP_BLE_AD_TYPE_NAME_CMPL, &len);
    if (!nm) {
        nm = esp_ble_resolve_adv_data_by_type(adv, total, ESP_BLE_AD_TYPE_NAME_SHORT, &len);
    }
    bool hid = false;
    const esp_ble_adv_data_type uuid_types[] = {ESP_BLE_AD_TYPE_16SRV_CMPL, ESP_BLE_AD_TYPE_16SRV_PART};
    for (int t = 0; t < 2 && !hid; t++) {
        uint8_t ul = 0;
        const uint8_t *u = esp_ble_resolve_adv_data_by_type(adv, total, uuid_types[t], &ul);
        for (int i = 0; u && i + 1 < ul; i += 2) {
            if (u[i] == 0x12 && u[i + 1] == 0x18) {
                hid = true;
            }
        }
    }
    taskENTER_CRITICAL(&s_mux);
    int k;
    for (k = 0; k < s_ndev; k++) {
        if (!memcmp(s_devs[k].bda, p->scan_rst.bda, 6)) {
            break;
        }
    }
    if (k == s_ndev && s_ndev < MAX_DEV) {
        memset(&s_devs[k], 0, sizeof(s_devs[k]));
        memcpy(s_devs[k].bda, p->scan_rst.bda, 6);
        s_ndev++;
    }
    if (k < s_ndev) {
        s_devs[k].type = p->scan_rst.ble_addr_type;
        s_devs[k].rssi = p->scan_rst.rssi;
        s_devs[k].hid |= hid;
        if (nm && len) {
            int n = len < sizeof(s_devs[k].name) - 1 ? len : sizeof(s_devs[k].name) - 1;
            memcpy(s_devs[k].name, nm, n);
            s_devs[k].name[n] = 0;
        }
    }
    taskEXIT_CRITICAL(&s_mux);
}

static void gap_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p)
{
    char a[18];
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        xSemaphoreGive(s_param_done);
        break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT:
        if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
            on_scan_result(p);
        } else if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) {
            xSemaphoreGive(s_scan_done);
        }
        break;
    case ESP_GAP_BLE_SEC_REQ_EVT:
        fmt_bda(a, p->ble_security.ble_req.bd_addr);
        ESP_LOGI(TAG, "security request from %s: accepted", a);
        esp_ble_gap_security_rsp(p->ble_security.ble_req.bd_addr, true);
        break;
    case ESP_GAP_BLE_PASSKEY_REQ_EVT:
        fmt_bda(a, p->ble_security.ble_req.bd_addr);
        memcpy(s_peer, p->ble_security.ble_req.bd_addr, 6);
        s_have_peer = true;
        s_pkreq = true;
        ESP_LOGI(TAG, "passkey request from %s (hpass <n>)", a);
        break;
    case ESP_GAP_BLE_NC_REQ_EVT:
        ESP_LOGW(TAG, "numeric comparison %06" PRIu32 " offered: refused (expected passkey entry)",
                 p->ble_security.key_notif.passkey);
        esp_ble_confirm_reply(p->ble_security.ble_req.bd_addr, false);
        break;
    case ESP_GAP_BLE_PASSKEY_NOTIF_EVT:
        ESP_LOGW(TAG, "passkey shown here %06" PRIu32 " (unexpected for a keyboard-only host)",
                 p->ble_security.key_notif.passkey);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        s_pkreq = false;
        fmt_bda(a, p->ble_security.auth_cmpl.bd_addr);
        if (p->ble_security.auth_cmpl.success) {
            s_auth = 1;
            s_enc = true;
            ESP_LOGI(TAG, "encrypted with %s (auth mode 0x%x)", a, p->ble_security.auth_cmpl.auth_mode);
        } else {
            s_auth = -(int)p->ble_security.auth_cmpl.fail_reason;
            s_enc = false;
            ESP_LOGW(TAG, "pairing with %s failed: reason 0x%x", a, p->ble_security.auth_cmpl.fail_reason);
        }
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------ HID host */

static void hidh_cb(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_hidh_event_data_t *p = data;
    switch ((esp_hidh_event_t)id) {
    case ESP_HIDH_OPEN_EVENT:
        if (p->open.status == ESP_OK && p->open.dev) {
            const char *n = esp_hidh_dev_name_get(p->open.dev);
            snprintf(s_name, sizeof(s_name), "%s", n ? n : "");
            ESP_LOGI(TAG, "open: \"%s\"", s_name);
        }
        break;
    case ESP_HIDH_INPUT_EVENT: {
        taskENTER_CRITICAL(&s_mux);
        rep_t *r = &s_reps[s_nrep % MAX_REP];
        r->rid = p->input.report_id;
        r->len = p->input.length > 255 ? 255 : p->input.length;
        memcpy(r->data, p->input.data, p->input.length < sizeof(r->data) ? p->input.length : sizeof(r->data));
        s_nrep++;
        taskEXIT_CRITICAL(&s_mux);
        break;
    }
    case ESP_HIDH_CLOSE_EVENT:
        /* esp_hidh frees the device after this handler */
        s_close_reason = p->close.reason;
        s_dev = NULL;
        s_enc = false;
        s_state = H_CLOSED;
        ESP_LOGI(TAG, "closed: reason 0x%x", p->close.reason);
        break;
    default:
        break;
    }
}

typedef struct {
    esp_bd_addr_t bda;
    uint8_t type;
} open_arg_t;

static void open_task(void *arg)
{
    open_arg_t a = *(open_arg_t *)arg;
    free(arg);
    int64_t t0 = esp_timer_get_time();
    esp_hidh_dev_t *dev = esp_hidh_dev_open(a.bda, ESP_HID_TRANSPORT_BLE, a.type);
    if (dev) {
        s_dev = dev;
        s_state = H_OPEN;
        ESP_LOGI(TAG, "HID device open after %d ms", (int)((esp_timer_get_time() - t0) / 1000));
    } else {
        snprintf(s_err, sizeof(s_err), "open failed");
        s_state = H_FAILED;
    }
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------ bring-up */

static esp_err_t stack_up(void)
{
    esp_err_t e;
    if (esp_hosted_connect_to_slave() != 0) {
        snprintf(s_err, sizeof(s_err), "no link to the C6");
        return ESP_FAIL;
    }
    if ((e = esp_hosted_bt_controller_init()) != ESP_OK) {
        set_err("C6 BT controller init", e);
        return e;
    }
    if ((e = esp_hosted_bt_controller_enable()) != ESP_OK) {
        set_err("C6 BT controller enable", e);
        return e;
    }
    hosted_hci_bluedroid_open();
    esp_bluedroid_hci_driver_operations_t ops = {
        .send = hosted_hci_bluedroid_send,
        .check_send_available = hosted_hci_bluedroid_check_send_available,
        .register_host_callback = hosted_hci_bluedroid_register_host_callback,
    };
    if ((e = esp_bluedroid_attach_hci_driver(&ops)) != ESP_OK) {
        set_err("attach HCI", e);
        return e;
    }
    if ((e = esp_bluedroid_init()) != ESP_OK) {
        set_err("Bluedroid init", e);
        return e;
    }
    if ((e = esp_bluedroid_enable()) != ESP_OK) {
        set_err("Bluedroid enable", e);
        return e;
    }
    if ((e = esp_ble_gap_register_callback(gap_cb)) != ESP_OK) {
        set_err("GAP callback", e);
        return e;
    }
    /* esp_hidh registers its GATT client app in esp_hidh_init and waits for the event, so its
     * handler must be in place first */
    if ((e = esp_ble_gattc_register_callback(esp_hidh_gattc_event_handler)) != ESP_OK) {
        set_err("GATTC callback", e);
        return e;
    }
    esp_ble_gap_set_device_name("Sentinel BLE host test");

    /* A computer with a keyboard and no display: the device shows the passkey, this side
     * types it (hpass). Secure Connections, bonded. */
    esp_ble_auth_req_t auth = ESP_LE_AUTH_REQ_SC_MITM_BOND;
    esp_ble_io_cap_t io = ESP_IO_CAP_IN;
    uint8_t key_size = 16;
    uint8_t keys = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t only_spec = ESP_BLE_ONLY_ACCEPT_SPECIFIED_AUTH_DISABLE;
    esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth, sizeof(auth));
    esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &io, sizeof(io));
    esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, sizeof(key_size));
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &keys, sizeof(keys));
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &keys, sizeof(keys));
    esp_ble_gap_set_security_param(ESP_BLE_SM_ONLY_ACCEPT_SPECIFIED_SEC_AUTH, &only_spec, sizeof(only_spec));

    esp_hidh_config_t hc = {.callback = hidh_cb, .event_stack_size = 4096, .callback_arg = NULL};
    if ((e = esp_hidh_init(&hc)) != ESP_OK) {
        set_err("HID host init", e);
        return e;
    }
    esp_ble_scan_params_t sp = {
        .scan_type = BLE_SCAN_TYPE_ACTIVE,
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
        .scan_interval = 0x50,
        .scan_window = 0x30,
        .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
    };
    if ((e = esp_ble_gap_set_scan_params(&sp)) != ESP_OK) {
        set_err("scan params", e);
        return e;
    }
    if (xSemaphoreTake(s_param_done, pdMS_TO_TICKS(3000)) != pdTRUE) {
        snprintf(s_err, sizeof(s_err), "scan params: no answer");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

static void up_task(void *arg)
{
    int64_t t0 = esp_timer_get_time();
    s_state = H_STARTING;
    if (stack_up() == ESP_OK) {
        s_state = H_IDLE;
        ESP_LOGI(TAG, "Bluetooth host up in %d ms", (int)((esp_timer_get_time() - t0) / 1000));
    } else {
        s_state = H_FAILED;
    }
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------ console */

static bool need_up(const char *cmd)
{
    if (s_state == H_DOWN || s_state == H_STARTING) {
        console_err("%s: Bluetooth is not up yet", cmd);
        return false;
    }
    return true;
}

static void cmd_hscan(int argc, char **argv)
{
    if (!need_up("hscan")) {
        return;
    }
    int secs = argc > 1 ? atoi(argv[1]) : 5;
    if (secs < 1 || secs > 30) {
        secs = 5;
    }
    taskENTER_CRITICAL(&s_mux);
    s_ndev = 0;
    taskEXIT_CRITICAL(&s_mux);
    xSemaphoreTake(s_scan_done, 0);
    esp_err_t e = esp_ble_gap_start_scanning(secs);
    if (e != ESP_OK) {
        console_err("hscan: %s", esp_err_to_name(e));
        return;
    }
    if (xSemaphoreTake(s_scan_done, pdMS_TO_TICKS(secs * 1000 + 3000)) != pdTRUE) {
        esp_ble_gap_stop_scanning();
    }
    char a[18];
    int n = s_ndev;
    for (int i = 0; i < n; i++) {
        dev_t_ d;
        taskENTER_CRITICAL(&s_mux);
        d = s_devs[i];
        taskEXIT_CRITICAL(&s_mux);
        fmt_bda(a, d.bda);
        console_line("dev %s type %u rssi %d hid %d name \"%s\"", a, d.type, d.rssi, d.hid ? 1 : 0, d.name);
    }
    console_ok("hscan: %d found", n);
}

static void cmd_hopen(int argc, char **argv)
{
    if (!need_up("hopen")) {
        return;
    }
    if (argc < 2) {
        console_err("usage: hopen <addr> [type]");
        return;
    }
    if (s_state == H_OPENING || s_dev) {
        console_err("hopen: already %s (hclose first)", STATE_STR[s_state]);
        return;
    }
    open_arg_t *a = calloc(1, sizeof(*a));
    if (!a || !parse_bda(argv[1], a->bda)) {
        free(a);
        console_err("hopen: bad address %s", argv[1]);
        return;
    }
    a->type = argc > 2 ? (uint8_t)atoi(argv[2]) : BLE_ADDR_TYPE_PUBLIC;
    memcpy(s_peer, a->bda, 6);
    s_have_peer = true;
    s_err[0] = 0;
    s_name[0] = 0;
    s_auth = 0;
    s_close_reason = -1;
    s_state = H_OPENING;
    if (xTaskCreate(open_task, "hopen", 4096, a, 5, NULL) != pdPASS) {
        free(a);
        s_state = H_FAILED;
        console_err("hopen: no memory for the task");
        return;
    }
    console_ok("hopen: connecting");
}

static void cmd_hpass(int argc, char **argv)
{
    if (argc < 2) {
        console_err("usage: hpass <n>");
        return;
    }
    if (!s_pkreq) {
        console_err("hpass: no passkey request");
        return;
    }
    uint32_t pk = (uint32_t)strtoul(argv[1], NULL, 10);
    esp_err_t e = esp_ble_passkey_reply(s_peer, true, pk);
    s_pkreq = false;
    if (e != ESP_OK) {
        console_err("hpass: %s", esp_err_to_name(e));
        return;
    }
    console_ok("hpass: sent");
}

static void cmd_hstat(int argc, char **argv)
{
    char a[18] = "-";
    char auth[16] = "-";
    char cr[8] = "-";
    if (s_have_peer) {
        fmt_bda(a, s_peer);
    }
    if (s_auth > 0) {
        strcpy(auth, "ok");
    } else if (s_auth < 0) {
        snprintf(auth, sizeof(auth), "fail_0x%x", -s_auth);
    }
    if (s_close_reason >= 0) {
        snprintf(cr, sizeof(cr), "0x%x", s_close_reason);
    }
    int bonded = s_state >= H_IDLE ? esp_ble_get_bond_device_num() : 0;
    console_ok("host %s peer %s pkreq %d enc %d auth %s bonded %d reports %u close %s name \"%s\"%s%s",
               STATE_STR[s_state], a, s_pkreq ? 1 : 0, s_enc ? 1 : 0, auth, bonded, s_nrep, cr, s_name,
               s_err[0] ? " error " : "", s_err);
}

static void cmd_hrep(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "clear")) {
        taskENTER_CRITICAL(&s_mux);
        s_nrep = 0;
        taskEXIT_CRITICAL(&s_mux);
        console_ok("hrep: cleared");
        return;
    }
    unsigned n = s_nrep;
    unsigned first = n > MAX_REP ? n - MAX_REP : 0;
    for (unsigned i = first; i < n; i++) {
        rep_t r;
        taskENTER_CRITICAL(&s_mux);
        r = s_reps[i % MAX_REP];
        taskEXIT_CRITICAL(&s_mux);
        char hex[3 * sizeof(r.data) + 1] = "";
        int m = r.len < sizeof(r.data) ? r.len : sizeof(r.data);
        for (int j = 0; j < m; j++) {
            sprintf(hex + 2 * j, "%02x", r.data[j]);
        }
        console_line("rep %u rid %u len %u %s", i, r.rid, r.len, hex);
    }
    console_ok("hrep: %u", n);
}

static void cmd_hleds(int argc, char **argv)
{
    if (argc < 2) {
        console_err("usage: hleds <n>");
        return;
    }
    esp_hidh_dev_t *dev = s_dev;
    if (!dev) {
        console_err("hleds: not open");
        return;
    }
    uint8_t v = (uint8_t)strtoul(argv[1], NULL, 0);
    esp_err_t e = esp_hidh_dev_output_set(dev, 0, 1, &v, 1);
    if (e != ESP_OK) {
        console_err("hleds: %s", esp_err_to_name(e));
        return;
    }
    console_ok("hleds: %u", v);
}

static void cmd_hclose(int argc, char **argv)
{
    esp_hidh_dev_t *dev = s_dev;
    if (!dev) {
        console_err("hclose: not open");
        return;
    }
    esp_err_t e = esp_hidh_dev_close(dev);
    if (e != ESP_OK) {
        console_err("hclose: %s", esp_err_to_name(e));
        return;
    }
    console_ok("hclose");
}

static void cmd_hforget(int argc, char **argv)
{
    if (!need_up("hforget")) {
        return;
    }
    int n = esp_ble_get_bond_device_num();
    if (n <= 0) {
        console_ok("hforget: 0");
        return;
    }
    esp_ble_bond_dev_t *list = calloc(n, sizeof(*list));
    if (!list) {
        console_err("hforget: no memory");
        return;
    }
    esp_ble_get_bond_device_list(&n, list);
    for (int i = 0; i < n; i++) {
        esp_ble_remove_bond_device(list[i].bd_addr);
    }
    free(list);
    console_ok("hforget: %d", n);
}

void app_main(void)
{
    static const sapp_info_t info = {.name = "BLE host test", .id = "blehost"};
    sapp_init(&info);
    s_scan_done = xSemaphoreCreateBinary();
    s_param_done = xSemaphoreCreateBinary();
    console_register("hscan", "hscan [s]: scan for BLE advertisers", cmd_hscan);
    console_register("hopen", "hopen <addr> [type]: connect to a BLE HID device", cmd_hopen);
    console_register("hpass", "hpass <n>: answer a passkey request", cmd_hpass);
    console_register("hstat", "hstat: host state", cmd_hstat);
    console_register("hrep", "hrep [clear]: input reports received", cmd_hrep);
    console_register("hleds", "hleds <n>: send the keyboard LED report", cmd_hleds);
    console_register("hclose", "hclose: close the connection", cmd_hclose);
    console_register("hforget", "hforget: remove every bond", cmd_hforget);
    xTaskCreate(up_task, "bt_up", 6144, NULL, 5, NULL);
}
