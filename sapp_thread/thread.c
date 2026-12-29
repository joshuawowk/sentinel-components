/* sapp_thread: start check, OpenThread start and stop, and the wrappers (see include/sapp_thread.h). */
#include "sapp_thread.h"

#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "driver/uart.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_types.h"
#include "esp_vfs_eventfd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "openthread/dataset.h"
#include "openthread/dataset_ftd.h"
#include "openthread/instance.h"
#include "openthread/ip6.h"
#include "openthread/link.h"
#include "openthread/netdiag.h"
#include "openthread/ping_sender.h"
#include "openthread/platform/radio.h"
#include "openthread/thread.h"
#include "openthread/thread_ftd.h"
#include "spinel_link.h"
#include "thread_codec.h"
#include "thread_link.h"

static const char *TAG = "sapp_thread";

#if CONFIG_SAPP_THREAD_STRICT_BUILD
#define STRICT true
#else
#define STRICT false
#endif

/* What ESP-IDF's radio driver asks of the RCP (s_radio_caps in esp_openthread_radio_spinel.cpp). */
#define REQUIRED_RADIO_CAPS                                                                                         \
    (OT_RADIO_CAPS_ENERGY_SCAN | (CONFIG_OPENTHREAD_RX_ON_WHEN_IDLE ? OT_RADIO_CAPS_RX_ON_WHEN_IDLE : 0) |          \
     OT_RADIO_CAPS_TRANSMIT_SEC | OT_RADIO_CAPS_RECEIVE_TIMING | OT_RADIO_CAPS_TRANSMIT_TIMING |                    \
     OT_RADIO_CAPS_ACK_TIMEOUT | OT_RADIO_CAPS_SLEEP_TO_TX | OT_RADIO_CAPS_CSMA_BACKOFF | OT_RADIO_CAPS_TRANSMIT_RETRIES)

static bool s_running;
static char s_rcp_version[100];
static esp_openthread_config_t s_ot_cfg;    /* esp_openthread_start keeps a pointer to it */
static SemaphoreHandle_t s_op;              /* one blocking call at a time */
static SemaphoreHandle_t s_done;

/* ---- the link ---- */

#define RING_SIZE 8192
static StreamBufferHandle_t s_ring;
static int s_wake_fd = -1;
static volatile uint32_t s_dropped;
static usbser_port_t s_port;
static uint32_t s_baud;

static void link_rx(const uint8_t *data, size_t len, void *arg)
{
    (void)arg;
    size_t put = xStreamBufferSend(s_ring, data, len, 0);
    if (put < len) {
        s_dropped += (uint32_t)(len - put);
    }
    if (s_wake_fd >= 0) {
        uint64_t one = 1;
        (void)!write(s_wake_fd, &one, sizeof(one));
    }
}

size_t sth_link_read(uint8_t *out, size_t max, uint32_t timeout_ms)
{
#if CONFIG_SAPP_THREAD_LINK_UART
    int n = uart_read_bytes(CONFIG_SAPP_THREAD_UART_PORT, out, max, pdMS_TO_TICKS(timeout_ms));
    return n > 0 ? (size_t)n : 0;
#else
    return s_ring ? xStreamBufferReceive(s_ring, out, max, pdMS_TO_TICKS(timeout_ms)) : 0;
#endif
}

bool sth_link_pending(void) { return s_ring && xStreamBufferBytesAvailable(s_ring) > 0; }
int sth_link_fd(void) { return s_wake_fd; }
uint32_t sth_link_dropped(void) { return s_dropped; }
uint32_t sth_link_baud(void) { return s_baud; }

void sth_link_clear_wake(void)
{
    uint64_t v;
    if (s_wake_fd >= 0) {
        (void)!read(s_wake_fd, &v, sizeof(v));
    }
}

#if CONFIG_SAPP_THREAD_LINK_USB
static esp_err_t usb_open(void)
{
    usbser_cfg_t c = {.rx = link_rx, .dtr = false, .rts = false};   /* lines released, never toggled */
    usbser_line_t line = USBSER_LINE_8N1(s_baud);
    return usbser_open(&s_port, &line, &c);
}

/* The open port was lost: wait up to 3 s for an adapter with the same VID:PID and open it. */
static bool usb_reopen(void)
{
    usbser_port_t ports[USBSER_MAX_PORTS];
    for (int t = 0; t < 30; t++) {
        int n = usbser_list(ports, USBSER_MAX_PORTS);
        for (int i = 0; i < n; i++) {
            if (ports[i].vid == s_port.vid && ports[i].pid == s_port.pid) {
                s_port = ports[i];
                if (usb_open() == ESP_OK) {
                    ESP_LOGW(TAG, "the C5's port came back as %s; reopened", s_port.id);
                    return true;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}
#endif

bool sth_link_send(const uint8_t *data, size_t len)
{
#if CONFIG_SAPP_THREAD_LINK_UART
    return uart_write_bytes(CONFIG_SAPP_THREAD_UART_PORT, data, len) == (int)len;
#else
    if (usbser_state() != USBSER_OPEN && !usb_reopen()) {
        return false;
    }
    return usbser_send(data, len, 200) == ESP_OK;
#endif
}

/* ---- the start check ---- */

typedef struct {
    stl_rcp_info_t *info;
    uint8_t want_tid;
    bool got;
} probe_t;

static void probe_frame(void *arg, const uint8_t *f, size_t len)
{
    probe_t *p = arg;
    stl_msg_t m;
    if (!stl_msg_parse(f, len, &m)) {
        return;
    }
    if (stl_msg_is_reset(&m, NULL)) {
        p->info->reset_seen = true;
        if (p->want_tid == 0) {
            p->got = true;
        }
        return;
    }
    if (m.tid == p->want_tid && stl_rcp_take(p->info, &m)) {
        p->got = true;
    }
}

/* Sends one message and reads until its answer (tid) or the reset notification (tid 0) comes. */
static bool probe_ask(stl_hdlc_dec_t *dec, const uint8_t *msg, size_t n, probe_t *p, uint32_t ms)
{
    uint8_t enc[STL_HDLC_MAX(16)], chunk[128];
    size_t e = stl_hdlc_encode(msg, n, enc, sizeof(enc));
    p->got = false;
    if (!e || !sth_link_send(enc, e)) {
        return false;
    }
    for (uint32_t waited = 0; waited < ms && !p->got; waited += 20) {
        size_t r = sth_link_read(chunk, sizeof(chunk), 20);
        stl_hdlc_dec_feed(dec, chunk, r, probe_frame, p);
    }
    return p->got;
}

static void probe(stl_rcp_info_t *info)
{
    static uint8_t buf[512];
    stl_hdlc_dec_t dec;
    probe_t p = {.info = info};
    uint8_t msg[8];
    static const uint32_t props[] = {STL_PROP_PROTOCOL_VERSION, STL_PROP_NCP_VERSION, STL_PROP_CAPS,
                                     STL_PROP_RCP_API_VERSION, STL_PROP_RCP_MIN_HOST_API_VERSION,
                                     STL_PROP_RADIO_CAPS};
    memset(info, 0, sizeof(*info));
    stl_hdlc_dec_init(&dec, buf, sizeof(buf));
    /* Reset in band (header tid 0, as OpenThread's driver sends it), then up to 2 s for the RCP's
     * reset notification. A C5 on its own USB port may re-enumerate here: sth_link_send reopens it. */
    for (int attempt = 0; attempt < 2 && !info->reset_seen; attempt++) {
        size_t n = stl_msg_reset(msg, sizeof(msg), 0, STL_RESET_STACK);
        p.want_tid = 0;
        probe_ask(&dec, msg, n, &p, 2000);
    }
    if (!info->reset_seen) {
        ESP_LOGW(TAG, "no reset notification from the RCP; asking anyway");
    }
    for (size_t i = 0; i < sizeof(props) / sizeof(props[0]); i++) {
        p.want_tid = (uint8_t)(i + 1);
        size_t n = stl_msg_prop_get(msg, sizeof(msg), p.want_tid, props[i]);
        if (!probe_ask(&dec, msg, n, &p, 500) && i == 0) {
            probe_ask(&dec, msg, n, &p, 1000);     /* once more for the protocol version */
        }
        if (i == 0 && !info->have_proto) {
            return;
        }
    }
}

/* ---- start and stop ---- */

static esp_err_t link_open(const sth_cfg_t *cfg, char *msg, size_t cap)
{
    s_baud = cfg && cfg->baud ? cfg->baud : CONFIG_SAPP_THREAD_BAUD;
    s_dropped = 0;
    if (!s_ring) {
        s_ring = xStreamBufferCreate(RING_SIZE, 1);
    }
    xStreamBufferReset(s_ring);
#if CONFIG_SAPP_THREAD_LINK_UART
    (void)cfg;
    uart_config_t u = {.baud_rate = (int)s_baud, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                       .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT};
    esp_err_t e = uart_param_config(CONFIG_SAPP_THREAD_UART_PORT, &u);
    if (e == ESP_OK) {
        e = uart_set_pin(CONFIG_SAPP_THREAD_UART_PORT, CONFIG_SAPP_THREAD_UART_TX, CONFIG_SAPP_THREAD_UART_RX, -1, -1);
    }
    if (e == ESP_OK) {
        e = uart_driver_install(CONFIG_SAPP_THREAD_UART_PORT, 2048, 0, 0, NULL, 0);
    }
    if (e != ESP_OK) {
        snprintf(msg, cap, "UART%d: %s", CONFIG_SAPP_THREAD_UART_PORT, esp_err_to_name(e));
    }
    return e;
#else
    if (cfg && cfg->port) {
        s_port = *cfg->port;
    } else {
        usbser_port_t ports[USBSER_MAX_PORTS];
        if (usbser_list(ports, USBSER_MAX_PORTS) < 1) {
            snprintf(msg, cap, "nothing on the USB-A port: plug in the C5");
            return ESP_ERR_NOT_FOUND;
        }
        s_port = ports[0];
    }
    esp_err_t e = usb_open();
    if (e != ESP_OK) {
        snprintf(msg, cap, "could not open %s (%s): %s", s_port.id, s_port.name, esp_err_to_name(e));
    }
    return e;
#endif
}

static void link_close(void)
{
#if CONFIG_SAPP_THREAD_LINK_UART
    uart_driver_delete(CONFIG_SAPP_THREAD_UART_PORT);
#else
    usbser_close();
#endif
}

esp_err_t sth_start(const sth_cfg_t *cfg, char *msg, size_t cap)
{
    char dummy[2];
    if (!msg || !cap) {
        msg = dummy;
        cap = sizeof(dummy);
    }
    msg[0] = 0;
    if (s_running) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_op) {
        s_op = xSemaphoreCreateMutex();
        s_done = xSemaphoreCreateBinary();
    }
    esp_err_t e = link_open(cfg, msg, cap);
    if (e != ESP_OK) {
        return e;
    }
    stl_rcp_info_t info;
    probe(&info);
    strlcpy(s_rcp_version, info.have_ncp ? info.ncp : "", sizeof(s_rcp_version));
    stl_rcp_verdict_t v = stl_rcp_check(&info, otGetVersionString(), REQUIRED_RADIO_CAPS, STRICT, msg, cap);
    if (v != STL_RCP_OK) {
        ESP_LOGE(TAG, "%s", msg);
        link_close();
        return v == STL_RCP_NO_ANSWER ? ESP_ERR_TIMEOUT : ESP_ERR_NOT_SUPPORTED;
    }
    if (msg[0]) {
        ESP_LOGW(TAG, "%s", msg);       /* the build differs and the check is not strict */
    }
    ESP_LOGI(TAG, "RCP: Spinel %u.%u, %s", (unsigned)info.proto_major, (unsigned)info.proto_minor, s_rcp_version);

    esp_vfs_eventfd_config_t efd = {.max_fds = 4};
    e = esp_vfs_eventfd_register(&efd);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        link_close();
        return e;
    }
#if CONFIG_SAPP_THREAD_LINK_USB
    s_wake_fd = eventfd(0, 0);
    if (s_wake_fd < 0) {
        link_close();
        snprintf(msg, cap, "no eventfd left: raise max_fds of esp_vfs_eventfd_register");
        return ESP_ERR_NO_MEM;
    }
#else
    link_close();                       /* ESP-IDF's UART interface installs the driver itself */
#endif
    esp_netif_init();
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        return e;
    }
    esp_netif_config_t netif = ESP_NETIF_DEFAULT_OPENTHREAD();
    s_ot_cfg = (esp_openthread_config_t){
        .netif_config = netif,
        .platform_config = {
            .radio_config = {
                .radio_mode = RADIO_MODE_UART_RCP,
                .radio_uart_config = {
                    .port = CONFIG_SAPP_THREAD_UART_PORT,
                    .uart_config = {.baud_rate = (int)s_baud, .data_bits = UART_DATA_8_BITS,
                                    .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
                                    .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT},
                    .rx_pin = CONFIG_SAPP_THREAD_UART_RX,
                    .tx_pin = CONFIG_SAPP_THREAD_UART_TX,
                },
            },
            .host_config = {.host_connection_mode = HOST_CONNECTION_MODE_NONE},
            .port_config = {.storage_partition_name = "nvs", .netif_queue_size = 10, .task_queue_size = 10},
        },
    };
    e = esp_openthread_start(&s_ot_cfg);
    if (e != ESP_OK) {
        snprintf(msg, cap, "OpenThread did not start: %s", esp_err_to_name(e));
        sth_stop();
        return e;
    }
    s_running = true;
    return ESP_OK;
}

/* Take the lwIP netif out of service before esp_openthread_stop().
 *
 * The crash: esp_openthread_stop() ends OpenThread's task, whose exit path runs
 * esp_openthread_netif_glue_deinit(). That deletes the glue's packet queue and sets it to NULL, but
 * leaves the lwIP netif up: its stop arrives later as an OPENTHREAD_EVENT_STOP event, and the glue
 * unregisters the handler for it straight after posting it. A send that lwIP still makes on the netif
 * (MLD leave or report, ND, from the tcpip thread as the addresses go) then runs
 * openthread_netif_transmit() against the NULL queue and asserts in xQueueGenericSend.
 *
 * Why esp_netif_action_stop() and not a swapped transmit hook (esp_netif_set_driver_config()): that call
 * writes the netif's driver_transmit and driver_handle with no lock, while the tcpip thread reads them,
 * and it cannot close the window in which the tcpip thread has read the old pointer but not yet taken
 * esp_openthread_task_switching_lock; a take-and-release of that lock does not wait for that sender.
 * esp_netif_action_stop() is the public handler the glue itself registers for OPENTHREAD_EVENT_STOP; it
 * calls esp_netif_stop(), which runs in the tcpip thread and returns when done (esp_netif_lwip_ipc_call),
 * and does netif_set_down() and netif_remove(), which stops MLD on the netif (mld6_stop) and unlinks it
 * from lwIP's list. Every send on the netif happens in the tcpip thread, so one that began before the
 * call has finished when it returns, and none starts after it: the tcpip thread is the flush. The glue's later stop and
 * esp_netif_destroy() repeat the removal, as in a normal stop, and are harmless.
 *
 * Not covered: an address or group event OpenThread posted earlier and the event loop has not run yet.
 * It acts on a removed netif, which has no MLD groups and is in no list, so it sends nothing.
 * sth_start() makes a new netif each time (esp_netif_new in the OpenThread task), so nothing here
 * has to be undone on start. The handler returns nothing; if the netif was down already, it is removed
 * all the same. */
static void netif_quiesce(void)
{
    esp_netif_t *n = esp_openthread_get_netif();
    if (n) {
        esp_netif_action_stop(n, NULL, 0, NULL);
    }
}

esp_err_t sth_stop(void)
{
    if (s_running) {
        esp_openthread_lock_acquire(portMAX_DELAY);
        otInstance *ot = esp_openthread_get_instance();
        otThreadSetEnabled(ot, false);
        otIp6SetEnabled(ot, false);
        esp_openthread_lock_release();
        netif_quiesce();
        esp_err_t e = esp_openthread_stop();
        if (e != ESP_OK) {
            return e;
        }
        s_running = false;
    }
#if CONFIG_SAPP_THREAD_LINK_USB
    link_close();
    if (s_wake_fd >= 0) {
        close(s_wake_fd);
        s_wake_fd = -1;
    }
#endif
    return ESP_OK;
}

bool sth_running(void) { return s_running; }
const char *sth_rcp_version(void) { return s_rcp_version; }

/* ---- blocking calls on asynchronous OpenThread operations ---- */

/* The context of the operation in progress. Callbacks run on OpenThread's task with its lock held;
 * the caller clears s_ctx under the lock when it stops waiting, so a late callback finds nothing. */
static void *s_ctx;

static bool op_begin(void)
{
    if (!s_running) {
        return false;
    }
    xSemaphoreTake(s_op, portMAX_DELAY);
    xSemaphoreTake(s_done, 0);
    return true;
}

static void op_end(void)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    s_ctx = NULL;
    esp_openthread_lock_release();
    xSemaphoreGive(s_op);
}

typedef struct {
    void *out;
    int max, n;
} rows_t;

static void scan_cb(otActiveScanResult *r, void *arg)
{
    rows_t *c = s_ctx;
    (void)arg;
    if (!c) {
        return;
    }
    if (!r) {
        xSemaphoreGive(s_done);
        return;
    }
    if (c->n < c->max) {
        sth_scan_result_t *o = (sth_scan_result_t *)c->out + c->n++;
        memset(o, 0, sizeof(*o));
        memcpy(o->name, r->mNetworkName.m8, sizeof(o->name) - 1);
        o->channel = r->mChannel;
        o->pan_id = r->mPanId;
        memcpy(o->ext_pan_id, r->mExtendedPanId.m8, 8);
        memcpy(o->ext_addr, r->mExtAddress.m8, 8);
        o->rssi = r->mRssi;
        o->lqi = r->mLqi;
        o->joinable = r->mIsJoinable;
    }
}

int sth_active_scan(uint32_t mask, uint16_t ms, sth_scan_result_t *out, int max, uint32_t timeout_ms)
{
    rows_t c = {.out = out, .max = out ? max : 0};
    if (!op_begin()) {
        return -1;
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    s_ctx = &c;
    otError err = otLinkActiveScan(esp_openthread_get_instance(), mask, ms, scan_cb, NULL);
    esp_openthread_lock_release();
    bool ok = err == OT_ERROR_NONE && xSemaphoreTake(s_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
    op_end();
    return ok ? c.n : -1;
}

static void energy_cb(otEnergyScanResult *r, void *arg)
{
    rows_t *c = s_ctx;
    (void)arg;
    if (!c) {
        return;
    }
    if (!r) {
        xSemaphoreGive(s_done);
    } else if (c->n < c->max) {
        sth_energy_t *o = (sth_energy_t *)c->out + c->n++;
        o->channel = r->mChannel;
        o->max_rssi = r->mMaxRssi;
    }
}

int sth_energy_scan(uint32_t mask, uint16_t ms, sth_energy_t *out, int max, uint32_t timeout_ms)
{
    rows_t c = {.out = out, .max = out ? max : 0};
    /* OpenThread puts its default in for 0 only on an active scan. An energy scan of 0 ms reads the RSSI
     * once per channel, without waiting for the radio to measure there. */
    if (!ms) {
        ms = 300;
    }
    if (!op_begin()) {
        return -1;
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    s_ctx = &c;
    otError err = otLinkEnergyScan(esp_openthread_get_instance(), mask, ms, energy_cb, NULL);
    esp_openthread_lock_release();
    bool ok = err == OT_ERROR_NONE && xSemaphoreTake(s_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
    op_end();
    return ok ? c.n : -1;
}

/* ---- datasets and joining ---- */

static esp_err_t ot_err(otError e)
{
    switch (e) {
    case OT_ERROR_NONE:
        return ESP_OK;
    case OT_ERROR_INVALID_ARGS:
    case OT_ERROR_PARSE:
        return ESP_ERR_INVALID_ARG;
    case OT_ERROR_INVALID_STATE:
        return ESP_ERR_INVALID_STATE;
    case OT_ERROR_NO_BUFS:
        return ESP_ERR_NO_MEM;
    case OT_ERROR_NOT_FOUND:
        return ESP_ERR_NOT_FOUND;
    default:
        return ESP_FAIL;
    }
}

esp_err_t sth_dataset_new(const char *name, uint8_t channel, uint8_t *tlvs, size_t *len)
{
    if (!tlvs || !len || !s_running) {
        return ESP_ERR_INVALID_ARG;
    }
    otOperationalDataset ds;
    otOperationalDatasetTlvs t;
    esp_openthread_lock_acquire(portMAX_DELAY);
    otError err = otDatasetCreateNewNetwork(esp_openthread_get_instance(), &ds);
    if (err == OT_ERROR_NONE && name && *name) {
        err = otNetworkNameFromString(&ds.mNetworkName, name);
    }
    if (err == OT_ERROR_NONE && channel) {
        ds.mChannel = channel;
        ds.mComponents.mIsChannelPresent = true;
    }
    if (err == OT_ERROR_NONE) {
        otDatasetConvertToTlvs(&ds, &t);
    }
    esp_openthread_lock_release();
    memset(&ds, 0, sizeof(ds));         /* the keys */
    if (err == OT_ERROR_NONE) {
        memcpy(tlvs, t.mTlvs, t.mLength);
        *len = t.mLength;
    }
    memset(&t, 0, sizeof(t));
    return ot_err(err);
}

esp_err_t sth_dataset_active(uint8_t *tlvs, size_t *len)
{
    otOperationalDatasetTlvs t;
    if (!tlvs || !len || !s_running) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    otError err = otDatasetGetActiveTlvs(esp_openthread_get_instance(), &t);
    esp_openthread_lock_release();
    if (err == OT_ERROR_NONE) {
        memcpy(tlvs, t.mTlvs, t.mLength);
        *len = t.mLength;
    }
    memset(&t, 0, sizeof(t));
    return ot_err(err);
}

esp_err_t sth_join(const uint8_t *tlvs, size_t len)
{
    thc_dataset_t ds;
    char line[200];
    if (!s_running || !tlvs) {
        return ESP_ERR_INVALID_STATE;
    }
    thc_err_t ce = thc_parse_for_join(tlvs, len, &ds);
    if (ce != THC_OK) {
        ESP_LOGE(TAG, "dataset: %s", thc_err_str(ce));
        memset(&ds, 0, sizeof(ds));
        return ESP_ERR_INVALID_ARG;
    }
    thc_describe(&ds, line, sizeof(line));      /* keys redacted */
    memset(&ds, 0, sizeof(ds));
    ESP_LOGI(TAG, "join: %s", line);
    otOperationalDatasetTlvs t = {.mLength = (uint8_t)len};
    memcpy(t.mTlvs, tlvs, len);
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    otError err = otDatasetSetActiveTlvs(ot, &t);
    if (err == OT_ERROR_NONE) {
        err = otIp6SetEnabled(ot, true);
    }
    if (err == OT_ERROR_NONE) {
        err = otThreadSetEnabled(ot, true);
    }
    esp_openthread_lock_release();
    memset(&t, 0, sizeof(t));
    return ot_err(err);
}

esp_err_t sth_join_hex(const char *hex)
{
    uint8_t t[THC_TLVS_MAX];
    int n = thc_hex_to_bin(hex, t, sizeof(t));
    esp_err_t e = n > 0 ? sth_join(t, (size_t)n) : ESP_ERR_INVALID_ARG;
    memset(t, 0, sizeof(t));
    return e;
}

esp_err_t sth_form(const char *name, uint8_t channel)
{
    uint8_t t[THC_TLVS_MAX];
    size_t n = 0;
    esp_err_t e = sth_dataset_new(name, channel, t, &n);
    if (e == ESP_OK) {
        e = sth_join(t, n);
    }
    memset(t, 0, sizeof(t));
    return e;
}

esp_err_t sth_leave(void)
{
    if (!s_running) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    otError err = otThreadSetEnabled(ot, false);
    if (err == OT_ERROR_NONE) {
        err = otIp6SetEnabled(ot, false);
    }
    esp_openthread_lock_release();
    return ot_err(err);
}

/* ---- state and tables ---- */

const char *sth_role_str(sth_role_t r)
{
    static const char *const names[] = {"disabled", "detached", "child", "router", "leader"};
    return (unsigned)r < 5 ? names[r] : "?";
}

esp_err_t sth_state(sth_state_t *st)
{
    if (!st || !s_running) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(st, 0, sizeof(*st));
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    otDeviceRole role = otThreadGetDeviceRole(ot);
    st->role = role <= OT_DEVICE_ROLE_LEADER ? (sth_role_t)role : STH_DISABLED;
    if (role >= OT_DEVICE_ROLE_CHILD) {
        st->partition_id = otThreadGetPartitionId(ot);
        st->leader_router_id = otThreadGetLeaderRouterId(ot);
    }
    st->rloc16 = otThreadGetRloc16(ot);
    st->channel = otLinkGetChannel(ot);
    st->pan_id = otLinkGetPanId(ot);
    strlcpy(st->name, otThreadGetNetworkName(ot), sizeof(st->name));
    esp_openthread_lock_release();
    return ESP_OK;
}

int sth_neighbors(sth_neighbor_t *out, int max)
{
    otNeighborInfoIterator it = OT_NEIGHBOR_INFO_ITERATOR_INIT;
    otNeighborInfo ni;
    int n = 0;
    if (!s_running || !out) {
        return -1;
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    while (n < max && otThreadGetNextNeighborInfo(esp_openthread_get_instance(), &it, &ni) == OT_ERROR_NONE) {
        sth_neighbor_t *o = &out[n++];
        memcpy(o->ext_addr, ni.mExtAddress.m8, 8);
        o->rloc16 = ni.mRloc16;
        o->avg_rssi = ni.mAverageRssi;
        o->last_rssi = ni.mLastRssi;
        o->lq_in = ni.mLinkQualityIn;
        o->link_margin = ni.mLinkMargin;
        o->age_s = ni.mAge;
        o->is_child = ni.mIsChild;
        o->rx_on = ni.mRxOnWhenIdle;
        o->ftd = ni.mFullThreadDevice;
    }
    esp_openthread_lock_release();
    return n;
}

int sth_children(sth_child_t *out, int max)
{
    otChildInfo ci;
    int n = 0;
    if (!s_running || !out) {
        return -1;
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    uint16_t slots = otThreadGetMaxAllowedChildren(ot);
    for (uint16_t i = 0; i < slots && n < max; i++) {
        if (otThreadGetChildInfoByIndex(ot, i, &ci) != OT_ERROR_NONE || ci.mIsStateRestoring) {
            continue;
        }
        sth_child_t *o = &out[n++];
        memcpy(o->ext_addr, ci.mExtAddress.m8, 8);
        o->rloc16 = ci.mRloc16;
        o->child_id = ci.mChildId;
        o->avg_rssi = ci.mAverageRssi;
        o->lq_in = ci.mLinkQualityIn;
        o->timeout_s = ci.mTimeout;
        o->age_s = ci.mAge;
        o->rx_on = ci.mRxOnWhenIdle;
        o->ftd = ci.mFullThreadDevice;
    }
    esp_openthread_lock_release();
    return n;
}

int sth_routers(sth_router_t *out, int max)
{
    otRouterInfo ri;
    int n = 0;
    if (!s_running || !out) {
        return -1;
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    uint8_t top = otThreadGetMaxRouterId(ot);
    for (uint16_t id = 0; id <= top && n < max; id++) {
        if (otThreadGetRouterInfo(ot, id, &ri) != OT_ERROR_NONE || !ri.mAllocated) {
            continue;
        }
        sth_router_t *o = &out[n++];
        o->router_id = ri.mRouterId;
        o->rloc16 = ri.mRloc16;
        memcpy(o->ext_addr, ri.mExtAddress.m8, 8);
        o->next_hop = ri.mNextHop;
        o->path_cost = ri.mPathCost;
        o->lq_in = ri.mLinkQualityIn;
        o->lq_out = ri.mLinkQualityOut;
        o->age_s = ri.mAge;
        o->link = ri.mLinkEstablished;
    }
    esp_openthread_lock_release();
    return n;
}

/* ---- Network Diagnostic ---- */

#if CONFIG_SAPP_THREAD_NETDIAG

static void diag_cb(otError error, otMessage *msg, const otMessageInfo *info, void *arg)
{
    sth_diag_t *d = s_ctx;
    (void)info;
    (void)arg;
    if (!d || error != OT_ERROR_NONE || !msg) {
        return;
    }
    otNetworkDiagIterator it = OT_NETWORK_DIAGNOSTIC_ITERATOR_INIT;
    otNetworkDiagTlv tlv;
    while (otThreadGetNextDiagnosticTlv(msg, &it, &tlv) == OT_ERROR_NONE) {
        switch (tlv.mType) {
        case OT_NETWORK_DIAGNOSTIC_TLV_SHORT_ADDRESS:
            d->rloc16 = tlv.mData.mAddr16;
            break;
        case OT_NETWORK_DIAGNOSTIC_TLV_ROUTE:
            d->have_route = true;
            d->route_n = 0;
            for (int i = 0; i < tlv.mData.mRoute.mRouteCount && d->route_n < STH_DIAG_MAX_ROUTES; i++) {
                const otNetworkDiagRouteData *r = &tlv.mData.mRoute.mRouteData[i];
                d->route[d->route_n].router_id = r->mRouterId;
                d->route[d->route_n].lq_in = r->mLinkQualityIn;
                d->route[d->route_n].lq_out = r->mLinkQualityOut;
                d->route[d->route_n].cost = r->mRouteCost;
                d->route_n++;
            }
            break;
        case OT_NETWORK_DIAGNOSTIC_TLV_CHILD_TABLE:
            d->have_children = true;
            d->child_n = 0;
            for (int i = 0; i < tlv.mData.mChildTable.mCount && d->child_n < STH_DIAG_MAX_CHILDREN; i++) {
                const otNetworkDiagChildEntry *c = &tlv.mData.mChildTable.mTable[i];
                d->child[d->child_n].child_id = c->mChildId;
                d->child[d->child_n].lq = c->mLinkQuality;
                d->child[d->child_n].timeout_exp = (uint8_t)c->mTimeout;
                d->child[d->child_n].rx_on = c->mMode.mRxOnWhenIdle;
                d->child[d->child_n].ftd = c->mMode.mDeviceType;
                d->child_n++;
            }
            break;
        case OT_NETWORK_DIAGNOSTIC_TLV_CONNECTIVITY:
            d->have_conn = true;
            d->lq3 = tlv.mData.mConnectivity.mLinkQuality3;
            d->lq2 = tlv.mData.mConnectivity.mLinkQuality2;
            d->lq1 = tlv.mData.mConnectivity.mLinkQuality1;
            d->leader_cost = tlv.mData.mConnectivity.mLeaderCost;
            d->active_routers = tlv.mData.mConnectivity.mActiveRouters;
            d->parent_priority = tlv.mData.mConnectivity.mParentPriority;
            break;
        default:
            break;
        }
    }
    xSemaphoreGive(s_done);
}

esp_err_t sth_diag_get(uint16_t rloc16, sth_diag_t *out, uint32_t timeout_ms)
{
    static const uint8_t types[] = {OT_NETWORK_DIAGNOSTIC_TLV_SHORT_ADDRESS, OT_NETWORK_DIAGNOSTIC_TLV_ROUTE,
                                    OT_NETWORK_DIAGNOSTIC_TLV_CHILD_TABLE, OT_NETWORK_DIAGNOSTIC_TLV_CONNECTIVITY};
    if (!out || !op_begin()) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(out, 0, sizeof(*out));
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    /* The node's RLOC: mesh-local prefix, then 0000:00ff:fe00:<rloc16>. */
    otIp6Address dst;
    memset(&dst, 0, sizeof(dst));
    memcpy(dst.mFields.m8, otThreadGetMeshLocalPrefix(ot)->m8, 8);
    dst.mFields.m8[11] = 0xff;
    dst.mFields.m8[12] = 0xfe;
    dst.mFields.m8[14] = (uint8_t)(rloc16 >> 8);
    dst.mFields.m8[15] = (uint8_t)rloc16;
    s_ctx = out;
    otError err = otThreadSendDiagnosticGet(ot, &dst, types, sizeof(types), diag_cb, NULL);
    esp_openthread_lock_release();
    esp_err_t e = ot_err(err);
    if (e == ESP_OK && xSemaphoreTake(s_done, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        e = ESP_ERR_TIMEOUT;
    }
    op_end();
    return e;
}
#else
esp_err_t sth_diag_get(uint16_t rloc16, sth_diag_t *out, uint32_t timeout_ms)
{
    (void)rloc16;
    (void)out;
    (void)timeout_ms;
    return ESP_ERR_NOT_SUPPORTED;   /* CONFIG_SAPP_THREAD_NETDIAG is off */
}
#endif

/* ---- ping ---- */

static void ping_stats_cb(const otPingSenderStatistics *s, void *arg)
{
    sth_ping_t *p = s_ctx;
    (void)arg;
    if (!p) {
        return;
    }
    p->sent = s->mSentCount;
    p->received = s->mReceivedCount;
    p->min_ms = s->mReceivedCount ? s->mMinRoundTripTime : 0;
    p->max_ms = s->mMaxRoundTripTime;
    p->avg_ms = s->mReceivedCount ? s->mTotalRoundTripTime / s->mReceivedCount : 0;
    xSemaphoreGive(s_done);
}

esp_err_t sth_ping(const char *addr, uint16_t size, uint16_t count, uint32_t timeout_ms, sth_ping_t *out)
{
    otPingSenderConfig c;
    sth_ping_t res = {0};
    memset(&c, 0, sizeof(c));
    if (!addr || otIp6AddressFromString(addr, &c.mDestination) != OT_ERROR_NONE) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!op_begin()) {
        return ESP_ERR_INVALID_STATE;
    }
    c.mStatisticsCallback = ping_stats_cb;
    c.mSize = size;
    c.mCount = count;
    c.mTimeout = (uint16_t)(timeout_ms > 60000 ? 60000 : timeout_ms);
    esp_openthread_lock_acquire(portMAX_DELAY);
    s_ctx = &res;
    otError err = otPingSenderPing(esp_openthread_get_instance(), &c);
    esp_openthread_lock_release();
    esp_err_t e = ot_err(err);
    /* count requests a second apart (OpenThread's default interval), then the reply timeout */
    uint32_t wait = (count ? count : 1) * 1000u + timeout_ms + 1000;
    if (e == ESP_OK && xSemaphoreTake(s_done, pdMS_TO_TICKS(wait)) != pdTRUE) {
        esp_openthread_lock_acquire(portMAX_DELAY);
        otPingSenderStop(esp_openthread_get_instance());
        esp_openthread_lock_release();
        e = ESP_ERR_TIMEOUT;
    }
    op_end();
    if (out) {
        *out = res;
    }
    return e;
}
