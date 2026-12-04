#include <string.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_hosted_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "board.h"
#include "mdns.h"
#include "sapp.h"
#include "sapp_net.h"
#include "sapp_net_eth.h"
#include "sapp_settings.h"
#include "net_priv.h"

static const char *TAG = "net";

#define BIT_STARTED     BIT0
#define BIT_GOT_IP      BIT1
#define BIT_FAILED      BIT2

static EventGroupHandle_t s_ev;
static volatile net_state_t s_state = NET_OFF;
static char s_ssid[33];
static char s_ip[16];
static char s_c6[24];
static volatile bool s_c6_known;
static volatile int s_c6_major, s_c6_minor;
static bool s_want;             /* a connection is wanted: retry on drop */
static volatile bool s_dead;    /* the co-processor link failed for good */
static int s_retries;
static int s_stale_leaves;      /* disconnect events from switching networks that were swallowed */
/* join() disconnected an active association; the ASSOC_LEAVE event that follows is ours */
static volatile bool s_self_leave;

typedef enum { MODE_AUTO, MODE_WIFI, MODE_ETH } net_mode_t;
static net_mode_t s_mode;
static volatile bool s_parked;  /* Wi-Fi left its network because Ethernet is up */
static volatile bool s_park_rejoin;     /* ... and joins again when Ethernet goes away */

net_state_t net_state(void) { return s_state; }
const char *net_ssid(void) { return s_ssid; }
void net_wifi_ip(char out[16]) { strlcpy(out, s_ip, 16); }
const char *net_mode(void) { return s_mode == MODE_WIFI ? "wifi" : s_mode == MODE_ETH ? "eth" : "auto"; }
bool net_wifi_parked(void) { return s_parked; }
bool net_configured(void) { return s_mode == MODE_ETH || net_has_saved(); }

/* The route priorities eth_usb.c and esp_netif's default station use; an extra interface
 * ranks against them with its own (net_extra.c). */
#define PRIO_ETH  150
#define PRIO_WIFI 100

net_if_t net_active(void)
{
    net_if_t a = NET_IF_NONE;
    int prio = -1;
    if (s_mode != MODE_WIFI && net_eth_state() == NET_ETH_UP) {
        a = NET_IF_ETH;
        prio = PRIO_ETH;
    } else if (s_state == NET_CONNECTED && s_ip[0]) {
        a = NET_IF_WIFI;
        prio = PRIO_WIFI;
    }
    return net_extra_best(prio, NULL) >= 0 ? NET_IF_EXTRA : a;
}

esp_netif_t *net_active_netif(void)
{
    switch (net_active()) {
    case NET_IF_ETH:
        return esp_netif_get_handle_from_ifkey("ETH_USB");
    case NET_IF_WIFI:
        return esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    case NET_IF_EXTRA:
        return net_extra_netif(net_active_extra());
    default:
        return NULL;
    }
}

void net_ip(char out[16])
{
    net_if_t a = net_active();
    if (a == NET_IF_ETH) {
        net_eth_ip(out);
    } else if (a == NET_IF_EXTRA) {
        out[0] = 0;
        net_extra_best(-1, out);
    } else {
        strlcpy(out, a == NET_IF_WIFI ? s_ip : "", 16);
    }
}
void net_c6_version(char *out, size_t len) { strlcpy(out, s_c6, len); }

/* What the host side of esp_hosted was built to talk to: its own version macros, not a copy. */
bool net_c6_mismatch(void)
{
    return s_c6_known && (s_c6_major != ESP_HOSTED_VERSION_MAJOR_1 || s_c6_minor != ESP_HOSTED_VERSION_MINOR_1);
}

void net_c6_summary(char *out, size_t len)
{
    if (s_c6_known) {
        snprintf(out, len, "c6 %s (host expects %d.%d)%s", s_c6, ESP_HOSTED_VERSION_MAJOR_1, ESP_HOSTED_VERSION_MINOR_1,
                 net_c6_mismatch() ? " mismatch" : "");
    } else {
        snprintf(out, len, "c6 %s (host expects %d.%d)", s_dead ? "not answering" : "unknown", ESP_HOSTED_VERSION_MAJOR_1,
                 ESP_HOSTED_VERSION_MINOR_1);
    }
}

void net_c6_expected(char *out, size_t len)
{
    snprintf(out, len, "%d.%d", ESP_HOSTED_VERSION_MAJOR_1, ESP_HOSTED_VERSION_MINOR_1);
}

int net_rssi(void)
{
    wifi_ap_record_t ap;
    return s_state == NET_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
}

static void on_time_synced(struct timeval *tv)
{
    board_rtc_set(tv->tv_sec);      /* keep the battery-backed clock right */
}

static void sntp_once(void);

static void on_link_failure(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    ESP_LOGE(TAG, "the ESP32-C6 link failed; Wi-Fi is off until the next restart");
    s_want = false;
    s_ip[0] = 0;
    s_dead = true;
    s_state = NET_OFF;
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (s_dead) {
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(s_ev, BIT_STARTED);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        ESP_LOGI(TAG, "disconnected, reason %d", d ? d->reason : -1);
        bool ours = s_self_leave;
        s_self_leave = false;
        s_ip[0] = 0;
        if (ours && s_want && d && d->reason == WIFI_REASON_ASSOC_LEAVE) {
            /* The disconnect join() sent before switching networks. It is not a failure of
             * the new attempt: counting it would use up a retry and call esp_wifi_connect()
             * a second time while the first is still in progress. */
            s_stale_leaves++;
            ESP_LOGI(TAG, "ignoring the disconnect from leaving the old network");
            return;
        }
        if (s_want && s_retries < 4) {
            s_retries++;
            s_state = NET_CONNECTING;
            esp_wifi_connect();
        } else {
            s_state = s_want ? NET_FAILED : NET_IDLE;
            xEventGroupSetBits(s_ev, BIT_FAILED);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_retries = 0;
        s_self_leave = false;
        s_state = NET_CONNECTED;
        /* Power save again, now that the C6 is associated: espkvm-term found the radio in
         * modem sleep after a connect (300-600 ms round trips) although it had been set off at
         * start. "wifi" reads back what the C6 reports. */
        esp_wifi_set_ps(cfg_get_int("wifi_ps", 0) ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
        xEventGroupSetBits(s_ev, BIT_GOT_IP);
        sntp_once();
    }
}

static void sntp_once(void)
{
    static bool sntp;
    if (!sntp) {
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        cfg.sync_cb = on_time_synced;
        esp_netif_sntp_init(&cfg);
        sntp = true;
    }
}

/* ------------------------------------------------------------ Ethernet beside Wi-Fi */

ESP_EVENT_DEFINE_BASE(SN_NET_EVENT);
enum { SN_NET_RETRY = 1, SN_NET_ETH, SN_NET_EXTRA };

typedef struct {
    int id;
    bool up;
} extra_ev_t;

static bool s_mdns_started;

bool net_post_extra(int id, bool up)
{
    const extra_ev_t e = {.id = id, .up = up};
    return esp_event_post(SN_NET_EVENT, SN_NET_EXTRA, &e, sizeof(e), pdMS_TO_TICKS(50)) == ESP_OK;
}

/* On the event task: an extra interface (net_extra.c) came up or went down. Unlike Ethernet it
 * does not park Wi-Fi: apps may use both. */
static void on_extra(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    const extra_ev_t *e = data;
    if (e->up) {
        sntp_once();
    }
    if (s_mdns_started) {
        net_extra_mdns(e->id, e->up);
    }
}

bool net_post_eth(bool up)
{
    /* A short wait only: this may run on the event task itself, which cannot drain its own
     * queue meanwhile. */
    return esp_event_post(SN_NET_EVENT, SN_NET_ETH, &up, sizeof(up), pdMS_TO_TICKS(50)) == ESP_OK;
}

static void rejoin_saved(void);

/* On the event task. net = auto: Wi-Fi leaves its network while Ethernet has an address and
 * comes back when Ethernet loses its link or adapter. */
static void on_eth(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    bool up = *(const bool *)data;
    if (up) {
        sntp_once();
        if (s_mode == MODE_AUTO && !s_parked) {
            /* Parked also when Wi-Fi has not joined yet: bringup_task checks before joining
             * (and then marks it for rejoining). Rejoin later only if Wi-Fi was in use or
             * wanted: not after the user left it off. */
            s_parked = true;
            s_park_rejoin = false;
            if (!s_dead && s_state != NET_OFF && (s_want || s_state == NET_CONNECTED || s_state == NET_CONNECTING)) {
                ESP_LOGI(TAG, "Ethernet is up: Wi-Fi leaves \"%s\"", s_ssid);
                s_park_rejoin = true;
                s_want = false;
                s_ip[0] = 0;
                esp_wifi_disconnect();
                s_state = NET_IDLE;
            }
        }
    } else if (s_parked) {
        s_parked = false;
        if (s_park_rejoin && s_state != NET_OFF && !s_dead) {
            ESP_LOGI(TAG, "Ethernet is down: back to Wi-Fi");
            rejoin_saved();
        }
        s_park_rejoin = false;
    }
}

static esp_err_t join(const char *ssid, const char *pass);

static char s_host[32];

const char *net_hostname(void)
{
    if (!s_host[0]) {
        if (!cfg_get_str("hostname", s_host, sizeof(s_host)) || !s_host[0]) {
            snprintf(s_host, sizeof(s_host), "sentinel-%s", sapp_info()->id);
        }
    }
    return s_host;
}

/* name.local, and the app's web interface as an _http._tcp service. */
void net_mdns_start(void)
{
    if (s_mdns_started) {
        return;
    }
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mDNS unavailable");
        return;
    }
    s_mdns_started = true;
    mdns_hostname_set(net_hostname());
    mdns_instance_name_set(sapp_info()->name);
    ESP_LOGI(TAG, "mDNS: %s.local", net_hostname());
    net_eth_mdns_ready();       /* Ethernet may have had its address before mDNS was up */
    net_extra_mdns_ready();     /* and so may an extra interface */
}

/*
 * The handler gives up after a few immediate retries (NET_FAILED). When the router is
 * restarting, or the saved network is not up yet at power-on, that would be the end of
 * Wi-Fi until someone typed the password again. So while a connection is wanted, try
 * again every RETRY_PERIOD_S. The timer only posts an event: the attempt itself runs
 * on the event task, in line with the Wi-Fi events that change the same state.
 */
#define RETRY_PERIOD_S 30
static esp_timer_handle_t s_retry_timer;

static void on_retry_timer(void *arg)
{
    (void)arg;
    if (s_want && s_state == NET_FAILED && !s_dead) {
        esp_event_post(SN_NET_EVENT, SN_NET_RETRY, NULL, 0, 0);
    }
}

static void on_retry(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    if (net_reconnect()) {
        ESP_LOGI(TAG, "trying %s again", s_ssid);
    }
}

/* The saved network's password. It goes with the network: the launcher's shared password only
 * with the launcher's shared network, never with one the app saved itself, and the reverse. */
static void saved_pass(char *pass, size_t n)
{
    pass[0] = 0;
    if (cfg_is_shared("wifi_ssid")) {
        cfg_get_shared("wifi_pass", pass, n);
    } else if (!cfg_is_shared("wifi_pass")) {
        cfg_get_str("wifi_pass", pass, n);
    }
}

/* Rejoin the saved network, if there is one. For after a scan or a failed switch. */
static void rejoin_saved(void)
{
    char ssid[33], pass[65] = "";
    if (cfg_get_str("wifi_ssid", ssid, sizeof(ssid)) && ssid[0]) {
        saved_pass(pass, sizeof(pass));
        join(ssid, pass);
    }
}

static esp_err_t join(const char *ssid, const char *pass)
{
    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, pass ? pass : "", sizeof(wc.sta.password));
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    ESP_LOGI(TAG, "joining \"%s\" (password of %d characters)", ssid, pass ? (int)strlen(pass) : 0);
    /* Only an existing association (or attempt) answers a disconnect with an event. */
    bool leaving = s_state == NET_CONNECTED || s_state == NET_CONNECTING;
    s_want = true;
    s_retries = 0;
    s_state = NET_CONNECTING;
    xEventGroupClearBits(s_ev, BIT_GOT_IP | BIT_FAILED);
    if (leaving) {
        s_self_leave = true;            /* before the call: the event can beat the return */
        if (esp_wifi_disconnect() != ESP_OK) {
            s_self_leave = false;
        }
    }
    esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (e == ESP_OK) {
        e = esp_wifi_connect();
    }
    return e;
}

static void bringup_task(void *arg)
{
    (void)arg;
    /* The C6 needs its supply for a moment before it answers on SDIO. */
    board_set_wifi_power(true);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_event_loop_create_default();
    esp_event_handler_instance_register(ESP_HOSTED_EVENT, ESP_HOSTED_EVENT_TRANSPORT_FAILURE, on_link_failure, NULL, NULL);
    int rc = esp_hosted_connect_to_slave();     /* resets the C6, so earlier state does not matter */
    if (rc != ESP_OK || s_dead) {
        ESP_LOGE(TAG, "co-processor link failed (%d)", rc);
        s_dead = true;
        net_mdns_start();       /* still wanted for Ethernet */
        vTaskDelete(NULL);
    }
    esp_hosted_coprocessor_fwver_t fw = {0};
    if (esp_hosted_get_coprocessor_fwversion(&fw) == ESP_OK) {
        snprintf(s_c6, sizeof(s_c6), "%lu.%lu.%lu", (unsigned long)fw.major1, (unsigned long)fw.minor1,
                 (unsigned long)fw.patch1);
        s_c6_major = (int)fw.major1;
        s_c6_minor = (int)fw.minor1;
        s_c6_known = true;
        ESP_LOGI(TAG, "ESP32-C6 firmware %s", s_c6);
        if (net_c6_mismatch()) {
            ESP_LOGW(TAG, "ESP32-C6 firmware %s does not match the host's esp_hosted %d.%d", s_c6, ESP_HOSTED_VERSION_MAJOR_1,
                     ESP_HOSTED_VERSION_MINOR_1);
        }
    }
    esp_netif_init();
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!sta) {
        sta = esp_netif_create_default_wifi_sta();
    }
    if (sta) {
        esp_netif_set_hostname(sta, net_hostname());
    }
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL, NULL);
    esp_event_handler_instance_register(SN_NET_EVENT, SN_NET_RETRY, on_retry, NULL, NULL);
    const esp_timer_create_args_t ta = {.callback = on_retry_timer, .name = "net-retry"};
    if (esp_timer_create(&ta, &s_retry_timer) == ESP_OK) {
        esp_timer_start_periodic(s_retry_timer, (uint64_t)RETRY_PERIOD_S * 1000000);
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t e = esp_wifi_init(&cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "wifi init: %s", esp_err_to_name(e));
        vTaskDelete(NULL);
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);     /* credentials live in the app's settings */
    esp_wifi_set_mode(WIFI_MODE_STA);
    /* wifi_proto: "bgn" leaves out 802.11ax (HE); default bgnax. Before esp_wifi_start(): on a
     * started station the C6 stops and starts it again to change protocols, and its "stopped"
     * event reaches this side after the "started" one, which leaves the Wi-Fi netif down: it
     * associates but never sends a frame (no DHCP, no address). */
    char proto[8] = "bgnax";
    cfg_get_str("wifi_proto", proto, sizeof(proto));
    if (!proto[0]) {
        strlcpy(proto, "bgnax", sizeof(proto));
    }
    uint8_t pbits = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
    if (strcmp(proto, "bgn")) {
        pbits |= WIFI_PROTOCOL_11AX;
    }
    esp_wifi_set_protocol(WIFI_IF_STA, pbits);
    e = esp_wifi_start();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "wifi start: %s", esp_err_to_name(e));
        vTaskDelete(NULL);
    }
    /* Modem power save holds received packets until the next beacon: tens to hundreds of
     * milliseconds on every key press and mouse move. Off unless setting wifi_ps is 1. */
    esp_wifi_set_ps(cfg_get_int("wifi_ps", 0) ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
    /* wifi_ant: "ext" routes the C6 to the Tab5's external antenna jack (RF switch on the IO
     * expander); default "int", the built-in antenna. */
    char ant[4];
    cfg_get_str("wifi_ant", ant, sizeof(ant));      /* "" when unset */
    board_set_ext_antenna(!strcmp(ant, "ext"));
    /* wifi_txpower: dBm. */
    int txp = cfg_get_int("wifi_txpower", 0);
    if (txp > 0) {
        esp_wifi_set_max_tx_power((int8_t)(txp * 4));
    }
    int8_t now_txp = 0;
    esp_wifi_get_max_tx_power(&now_txp);
    ESP_LOGI(TAG, "Wi-Fi protocols %s, max TX power %d.%02d dBm", proto, now_txp / 4, (now_txp % 4) * 25);
    xEventGroupWaitBits(s_ev, BIT_STARTED, pdFALSE, pdFALSE, pdMS_TO_TICKS(5000));
    s_state = NET_IDLE;
    /* Here, not in the IP event handler: that runs on the small event-loop task. mDNS
     * follows the interface's IP events itself. */
    net_mdns_start();

    char ssid[33], pass[65];
    if (cfg_get_int("wifi_auto", 1) && cfg_get_str("wifi_ssid", ssid, sizeof(ssid)) && ssid[0]) {
        strlcpy(s_ssid, ssid, sizeof(s_ssid));
        if (s_parked) {
            ESP_LOGI(TAG, "Ethernet is up: not joining \"%s\" for now", ssid);
            s_park_rejoin = true;       /* it would have joined: do so when Ethernet goes */
        } else {
            saved_pass(pass, sizeof(pass));
            join(ssid, pass);
        }
    }
    vTaskDelete(NULL);
}

void net_stop_for_launch(void)
{
    /* Leave the network the polite way, so the access point does not keep a stale client. */
    if (s_state != NET_OFF && !s_dead) {
        s_want = false;
        esp_wifi_disconnect();
        esp_wifi_stop();
    }
    /*
     * Then power-cycle the C6, so the firmware finds it booting from scratch, as it would
     * after a power-on and as it did after bmorcelli/Launcher's hand-off (a real power
     * cycle). The digital-system reset that starts the firmware does not reach the C6,
     * which would otherwise still be in the launcher's esp_hosted session. Hygiene: no
     * failure has been traced to that yet (an Arduino port that could not reach the C6
     * turned out to use the EV board's SDIO pins; see tab5-re p4-reset-behaviour.md).
     */
    board_set_wifi_power(false);
    vTaskDelay(pdMS_TO_TICKS(200));
    board_set_wifi_power(true);
}

bool net_failed(void)
{
    return s_dead;
}

int net_retries(void) { return s_retries; }
int net_stale_leaves(void) { return s_stale_leaves; }

bool net_reconnect(void)
{
    if (s_dead || !s_want || s_state != NET_FAILED) {
        return false;
    }
    s_retries = 0;
    s_state = NET_CONNECTING;
    xEventGroupClearBits(s_ev, BIT_GOT_IP | BIT_FAILED);
    if (esp_wifi_connect() != ESP_OK) {
        s_state = NET_FAILED;
        return false;
    }
    return true;
}

void net_test_exhaust(void)
{
    /* Test hook (console "wifi exhaust"): as if the retries after a drop had all failed.
     * The connection stays wanted, so the periodic retry has to bring it back. */
    if (s_state == NET_CONNECTED && !s_dead) {
        s_retries = 4;
        esp_wifi_disconnect();
    }
}

void net_start(void)
{
    if (s_ev) {
        return;
    }
    s_ev = xEventGroupCreate();
    char mode[8];
    cfg_get_str("net", mode, sizeof(mode));
    s_mode = !strcmp(mode, "wifi") ? MODE_WIFI : !strcmp(mode, "eth") ? MODE_ETH : MODE_AUTO;
    /* lwIP and the default event loop now, not when the C6 answers: servers (the network
     * console, the web interface) open their sockets right after this returns. */
    esp_netif_init();
    esp_event_loop_create_default();
    esp_event_handler_instance_register(SN_NET_EVENT, SN_NET_ETH, on_eth, NULL, NULL);
    esp_event_handler_instance_register(SN_NET_EVENT, SN_NET_EXTRA, on_extra, NULL, NULL);
    if (s_mode == MODE_ETH) {
        ESP_LOGI(TAG, "net is eth: the ESP32-C6 stays off");
        net_mdns_start();
        return;
    }
    xTaskCreate(bringup_task, "net", 6144, NULL, 4, NULL);
}

bool net_has_saved(void)
{
    char ssid[33];
    return cfg_get_str("wifi_ssid", ssid, sizeof(ssid)) && ssid[0];
}

void net_forget(void)
{
    /* With the launcher sharing its network, an erased wifi_ssid would read as the launcher's:
     * an empty one is this app's "no network" (cfg -d wifi_ssid shares the launcher's again). */
    if (cfg_get_shared("wifi_ssid", NULL, 0)) {
        cfg_set_str("wifi_ssid", "");
    } else {
        cfg_erase("wifi_ssid");
    }
    cfg_erase("wifi_pass");
    s_want = false;
    s_ssid[0] = 0;
    if (s_state != NET_OFF) {
        esp_wifi_disconnect();
        s_state = NET_IDLE;
    }
}

esp_err_t net_connect(const char *ssid, const char *pass, int timeout_ms)
{
    /* Right after start the C6 is still coming up (about 4 s): wait for it rather than
     * refuse a "wifi connect" that arrives early. */
    for (int i = 0; i < 100 && s_state == NET_OFF && !s_dead && s_mode != MODE_ETH && s_ev; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (s_state == NET_OFF || s_dead) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t e = join(ssid, pass);
    if (e != ESP_OK) {
        s_state = NET_FAILED;
        return e;
    }
    EventBits_t b = xEventGroupWaitBits(s_ev, BIT_GOT_IP | BIT_FAILED, pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    if (b & BIT_GOT_IP) {
        cfg_set_str("wifi_ssid", ssid);
        cfg_set_str("wifi_pass", pass ? pass : "");
        return ESP_OK;
    }
    /* The new network did not work. The saved one was left for the attempt: go back to it,
     * or, with none saved, stop trying. */
    char saved[33] = "";
    cfg_get_str("wifi_ssid", saved, sizeof(saved));
    if (saved[0]) {
        rejoin_saved();
    } else {
        s_want = false;
        esp_wifi_disconnect();
        s_state = NET_FAILED;
    }
    return ESP_ERR_TIMEOUT;
}

int net_scan(net_ap_t *out, int max)
{
    if (s_state == NET_OFF) {
        return -1;
    }
    wifi_scan_config_t sc = {.show_hidden = false};
    esp_err_t e = esp_wifi_scan_start(&sc, true);
    bool interrupted = false;
    if (e != ESP_OK) {
        /* A scan cannot run while a connection attempt is in flight: stop the attempt for
         * the scan, and start it again afterwards (rejoin_saved below). */
        interrupted = s_want;
        s_want = false;
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(300));
        e = esp_wifi_scan_start(&sc, true);
    }
    uint16_t n = 24;
    wifi_ap_record_t *recs = e == ESP_OK ? calloc(n, sizeof(*recs)) : NULL;
    if (!recs) {
        if (interrupted) {
            rejoin_saved();
        }
        return -1;
    }
    char saved[33] = "";
    cfg_get_str("wifi_ssid", saved, sizeof(saved));
    int count = 0;
    if (esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
        for (int i = 0; i < n && count < max; i++) {
            if (!recs[i].ssid[0]) {
                continue;
            }
            bool dup = false;
            for (int j = 0; j < count; j++) {
                if (!strcmp(out[j].ssid, (char *)recs[i].ssid)) {
                    dup = true;     /* records arrive strongest first: keep the first */
                    break;
                }
            }
            if (dup) {
                continue;
            }
            strlcpy(out[count].ssid, (char *)recs[i].ssid, sizeof(out[count].ssid));
            out[count].rssi = recs[i].rssi;
            out[count].channel = recs[i].primary;
            out[count].secure = recs[i].authmode != WIFI_AUTH_OPEN;
            out[count].known = !strcmp(saved, out[count].ssid);
            count++;
        }
    }
    free(recs);
    if (interrupted) {
        rejoin_saved();
    }
    return count;
}
