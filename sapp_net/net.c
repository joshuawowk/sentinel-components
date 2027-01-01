#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_hosted_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "board.h"
#include "mdns.h"
#include "sapp.h"
#include "sapp_net.h"
#include "sapp_net_eth.h"
#include "sapp_settings.h"
#include "sapp_networks.h"
#include "esp_heap_caps.h"
#include "net_addr.h"
#include "net_pick.h"
#include "net_save.h"
#include "sn_time.h"
#include "net_priv.h"
#include "net_rpc.h"
#include "net_c5_rule.h"

static const char *TAG = "net";

#define BIT_STARTED     BIT0
#define BIT_GOT_IP      BIT1
#define BIT_FAILED      BIT2
#define BIT_PICK_UP     BIT3    /* two radios: one of them carries the network */
#define BIT_PICK_FAIL   BIT4    /* two radios: nothing will bring the network (np_hopeless) */

static EventGroupHandle_t s_ev;
static volatile net_state_t s_state = NET_OFF;     /* the ESP32-C6's */
static char s_ssid[33];
/* The network's password while it is wanted, for joins the radio choice makes later. */
static char s_pass[65];
static char s_ip[16];
static char s_c6[24];
static volatile bool s_c6_known;
static volatile int s_c6_major, s_c6_minor;
static bool s_want;             /* a connection is wanted: retry on drop */
static volatile bool s_dead;    /* the co-processor link failed for good */
static volatile bool s_leaving; /* net_stop_for_launch(): the radios are off on purpose, a restart follows */
static int s_retries;
static int s_stale_leaves;      /* disconnect events from switching networks that were swallowed */
/* join() disconnected an active association; the ASSOC_LEAVE event that follows is ours */
static volatile bool s_self_leave;

typedef enum { MODE_AUTO, MODE_WIFI, MODE_ETH } net_mode_t;
static net_mode_t s_mode;
static volatile bool s_parked;  /* Wi-Fi left its network because Ethernet is up */
static volatile bool s_park_rejoin;     /* ... and joins again when Ethernet goes away */

/*
 * Two Wi-Fi radios (sapp_net.h): an extra interface registered with join() and leave() is a
 * second radio for the saved network, and net_pick.c decides which radio carries it. s_wx is its
 * id (-1: none, everything as before). s_np is touched on the event task only; other tasks read
 * the s_np_* snapshot that np_do() refreshes.
 */
static volatile int s_wx = -1;
static volatile int s_wx_pending = -1;  /* registered, the event task has not taken it yet */
static np_t s_np;
static volatile int s_np_active;        /* np_radio_t */
static volatile bool s_np_want, s_np_hopeless, s_np_x_on;
static volatile bool s_c6_settled;      /* the C6's bring-up finished, well or not */
static volatile bool s_c6_blocked;      /* test hook: the radio choice treats the C6 as down */
static volatile bool s_x_gone;          /* the app claimed the C5 (net_wifi_radio_gone) */
static esp_timer_handle_t s_np_timer;
static SemaphoreHandle_t s_pref_lock;   /* the per-network radio settings */

/* Several saved networks: see search(). */
static SemaphoreHandle_t s_turn;        /* held by whoever chooses the network: a person's join or scan, or the search */
static volatile int s_waiting;          /* people waiting for it: the search gives way */
static volatile bool s_searching;       /* search_task() is there */
static volatile int s_n_saved;          /* networks this app may join: its own and the launcher's */
static volatile int s_max_retries = 4;
static volatile bool s_assoc;           /* the access point took the C6: what is missing is an address */
static volatile bool s_choosing;        /* s_turn is taken: its holder sees to the time limits itself */
static volatile bool s_stuck;           /* on_stuck() asked the C6 to leave, and no answer came yet */

static bool np_on(void) { return s_wx >= 0; }
static bool search(void);
static void turn_give(void);
static void np_register(void);

bool net_c6_connected(void) { return s_state == NET_CONNECTED && s_ip[0]; }

net_state_t net_state(void)
{
    if (!np_on()) {
        return s_state;
    }
    if (s_np_active != NP_NONE) {
        return NET_CONNECTED;
    }
    if (s_np_want) {
        return s_np_hopeless ? NET_FAILED : NET_CONNECTING;
    }
    return s_state == NET_OFF && !s_dead ? NET_OFF : NET_IDLE;
}

const char *net_ssid(void) { return s_ssid; }

net_radio_t net_wifi_radio(void)
{
    if (!np_on()) {
        return net_c6_connected() ? NET_RADIO_C6 : NET_RADIO_NONE;
    }
    return s_np_active == NP_C6 ? NET_RADIO_C6 : s_np_active == NP_X ? NET_RADIO_EXTRA : NET_RADIO_NONE;
}

void net_wifi_ip(char out[16])
{
    if (net_wifi_radio() == NET_RADIO_EXTRA) {
        net_extra_addr(s_wx, out);
    } else {
        strlcpy(out, s_ip, 16);
    }
}
const char *net_mode(void) { return s_mode == MODE_WIFI ? "wifi" : s_mode == MODE_ETH ? "eth" : "auto"; }
bool net_wifi_parked(void) { return s_parked; }
bool net_configured(void) { return s_mode == MODE_ETH || net_has_saved(); }

/* The route priorities eth_usb.c and esp_netif's default station use; an extra interface
 * ranks against them with its own (net_extra.c). */
#define PRIO_ETH  150
#define PRIO_WIFI 100

/* The second Wi-Fi radio carries Wi-Fi: it is up while the C6 has no network. */
static bool wx_carries(void)
{
    return np_on() && !net_c6_connected() && net_extra_live(s_wx, NULL);
}

net_if_t net_active(void)
{
    net_if_t a = NET_IF_NONE;
    int prio = -1;
    if (s_mode != MODE_WIFI && net_eth_state() == NET_ETH_UP) {
        a = NET_IF_ETH;
        prio = PRIO_ETH;
    } else if (net_c6_connected()) {
        a = NET_IF_WIFI;
        prio = PRIO_WIFI;
    } else if (wx_carries()) {
        a = NET_IF_WIFI;
        prio = esp_netif_get_route_prio(net_extra_netif(s_wx));
    }
    /* Other extra interfaces rank by route priority; the second Wi-Fi radio is Wi-Fi. */
    return net_extra_best(prio, s_wx, NULL) >= 0 ? NET_IF_EXTRA : a;
}

esp_netif_t *net_active_netif(void)
{
    switch (net_active()) {
    case NET_IF_ETH:
        return esp_netif_get_handle_from_ifkey("ETH_USB");
    case NET_IF_WIFI:
        return net_c6_connected() ? esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") : net_extra_netif(s_wx);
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
        net_extra_best(-1, s_wx, out);
    } else if (a == NET_IF_WIFI) {
        net_wifi_ip(out);
    } else {
        out[0] = 0;
    }
}

int net_active_extra(void)
{
    return net_active() == NET_IF_EXTRA ? net_extra_best(-1, s_wx, NULL) : -1;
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
    if (net_wifi_radio() == NET_RADIO_EXTRA) {
        net_wifi_link_t l;
        return net_wifi_link(&l) ? l.rssi : 0;
    }
    wifi_ap_record_t ap;
    return s_state == NET_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
}

/* The time server, and whether it answers. Torn by another task the worst is one wrong sentence on the screen. */
static char s_ntp[SN_NTP_LEN];
static sn_ntp_watch_t s_ntp_w;

static void on_time_synced(struct timeval *tv)
{
    board_rtc_set(tv->tv_sec);      /* keep the battery-backed clock right */
    sn_ntp_answered(&s_ntp_w, esp_timer_get_time() / 1000, tv->tv_sec);
}

static void sntp_once(void);
static void np_do(unsigned actions);

/* The launcher's fixed addresses, by network; read once, before the first join. */
typedef struct { char ssid[SN_WIFI_SSID_LEN]; sn_ip4_t ip; bool keep; } fixed_t;
static fixed_t s_fixed[SN_WIFI_MAX];
static net_addr_t s_addr, s_addr_x;     /* on the C6, and on the second radio (event task only) */

static const fixed_t *fixed_for(const char *ssid)
{
    static const fixed_t automatic;
    for (int i = 0; i < SN_WIFI_MAX; i++) {
        if (s_fixed[i].ssid[0] && !strcmp(s_fixed[i].ssid, ssid)) {
            return &s_fixed[i];
        }
    }
    return &automatic;
}

/*
 * With two radios on one network, only one of them has the fixed address: the C6 if it joins too. The other one comes up with an
 * automatic address and gets the fixed one here, as soon as the first is off the network. Event task, after every change.
 */
static bool s_x_told, s_x_live;         /* the second radio was told to come up with it; it has an address */
static esp_netif_t *sta(void) { return esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"); }

static void addr_pass_on(void)
{
    const net_extra_t *x = np_on() ? net_extra_get(s_wx) : NULL;
    if (!x || !x->fixed || s_leaving || s_addr.netif || s_addr_x.netif) {
        return;
    }
    const fixed_t *f = fixed_for(s_ssid);
    if (s_x_live && !s_x_told && !s_np.c6_on) {
        net_addr_up(&s_addr_x, x->netif, &f->ip, f->keep);
    } else if (s_assoc && !s_dead && !s_np.x_on && !s_x_live) {
        net_addr_up(&s_addr, sta(), &f->ip, f->keep);
    }
}
static void np_c6_changed(void);
static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void on_link_failure(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    if (!s_leaving) {           /* net_stop_for_launch() cuts the C6's power: no failure */
        ESP_LOGE(TAG, "the ESP32-C6 link failed; Wi-Fi is off until the next restart");
    }
    s_want = false;
    s_ip[0] = 0;
    s_dead = true;
    s_state = NET_OFF;
    s_addr.netif = NULL;
    np_c6_changed();            /* a second radio takes over, if there is one */
}

static bool not_here(uint8_t reason)
{
    return reason == WIFI_REASON_NO_AP_FOUND || reason == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY ||
           reason == WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD || reason == WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD;
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (s_dead) {
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(s_ev, BIT_STARTED);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        s_assoc = true;
        if (!np_on() || !s_x_told || (!s_np.x_on && !s_x_live)) {
            const fixed_t *f = fixed_for(s_ssid);
            net_addr_up(&s_addr, sta(), &f->ip, f->keep);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        ESP_LOGI(TAG, "disconnected, reason %d", d ? d->reason : -1);
        bool ours = s_self_leave;
        bool had_ip = s_ip[0] != 0;
        s_self_leave = false;
        s_stuck = false;
        s_assoc = false;
        net_addr_down(&s_addr);
        addr_pass_on();
        s_ip[0] = 0;
        if (ours && s_want && d && d->reason == WIFI_REASON_ASSOC_LEAVE) {
            /* The disconnect join() sent before switching networks. It is not a failure of
             * the new attempt: counting it would use up a retry and call esp_wifi_connect()
             * a second time while the first is still in progress. */
            s_stale_leaves++;
            ESP_LOGI(TAG, "ignoring the disconnect from leaving the old network");
            return;
        }
        /* With other networks saved, one that is not here is not worth four more looks. */
        bool others = s_n_saved > 1 && !np_on();
        int most = others && s_state == NET_CONNECTING && d && not_here(d->reason) ? 1 : s_max_retries;
        if (s_want && s_retries < most) {
            s_retries++;
            s_state = NET_CONNECTING;
            esp_wifi_connect();
        } else {
            s_state = s_want ? NET_FAILED : NET_IDLE;
            xEventGroupSetBits(s_ev, BIT_FAILED);
            if (s_want && others) {
                search();               /* one of the other saved networks, at once */
            }
        }
        if (np_on() && s_want) {
            /* The C6 keeps its retries; the radio choice hears that it lost the network, and
             * that it found none (a 5 GHz-only network) or gave up. */
            uint8_t r = d ? d->reason : 0;
            bool missing = not_here(r);
            if (had_ip) {
                np_do(np_c6_up(&s_np, now_ms(), false));
            }
            if (missing || s_state == NET_FAILED) {
                np_do(np_c6_lost(&s_np, now_ms(), s_state == NET_FAILED));
            }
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
        if (np_on() && s_want) {
            np_do(np_c6_up(&s_np, now_ms(), true));
        }
    }
}

static void sntp_once(void)
{
    static bool sntp;
    if (!sntp) {
        /* The client keeps the pointer. The app's own, then the launcher's, and only without either the public one. */
        if ((!cfg_get_str(SN_NTP_KEY, s_ntp, sizeof(s_ntp)) || !sn_ntp_ok(s_ntp)) &&
            (!cfg_get_shared(SN_NTP_KEY, s_ntp, sizeof(s_ntp)) || !sn_ntp_ok(s_ntp))) {
            strlcpy(s_ntp, SN_NTP_DEFAULT, sizeof(s_ntp));
        }
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(s_ntp);
        cfg.sync_cb = on_time_synced;
        esp_netif_sntp_init(&cfg);
        sntp = true;
    }
}

/* ------------------------------------------------------------ Ethernet beside Wi-Fi */

ESP_EVENT_DEFINE_BASE(SN_NET_EVENT);
enum {
    SN_NET_RETRY = 1,
    SN_NET_STUCK,       /* connecting for too long, and other networks are saved */
    SN_NET_ADDR,        /* look after the fixed address */
    SN_NET_ETH,
    SN_NET_EXTRA,
    SN_NET_C6_READY,    /* the C6's bring-up finished: join the saved network */
    SN_NET_PICK_ADOPT,  /* a second Wi-Fi radio was registered */
    SN_NET_PICK_TICK,
    SN_NET_PICK_CONNECT,    /* net_connect(): this network now (pick_target_t) */
    SN_NET_PICK_RESTORE,    /* net_connect() failed: back to the saved network */
    SN_NET_PICK_STOP,       /* net_forget() */
    SN_NET_PICK_CONFIG,     /* the target network's radio setting changed */
    SN_NET_PICK_RESUME,     /* a scan interrupted the C6's attempt */
    SN_NET_PICK_GONE,       /* the app claimed the second radio (the C5) */
};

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
    if (np_on() && e->id == s_wx) {
        const net_extra_t *x = net_extra_get(s_wx);
        s_x_live = e->up && x;
        if (!s_x_live || !x->fixed) {
            s_addr_x.netif = NULL;          /* the radio itself goes back to DHCP */
        } else if (!s_addr_x.netif && s_x_told) {
            const fixed_t *f = fixed_for(s_ssid);
            net_addr_watch(&s_addr_x, x->netif, &f->ip, f->keep);
        }
        np_do(np_x_up(&s_np, now_ms(), e->up));
    }
}

bool net_post_eth(bool up)
{
    /* A short wait only: this may run on the event task itself, which cannot drain its own
     * queue meanwhile. */
    return esp_event_post(SN_NET_EVENT, SN_NET_ETH, &up, sizeof(up), pdMS_TO_TICKS(50)) == ESP_OK;
}

static void rejoin_saved(void);
static void np_on_eth(bool up);

/* On the event task. net = auto: Wi-Fi leaves its network while Ethernet has an address and
 * comes back when Ethernet loses its link or adapter. */
static void on_eth(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    bool up = *(const bool *)data;
    if (np_on()) {
        np_on_eth(up);
        return;
    }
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
static void c6_settled(void);
static void auto_join(void);
static void on_c6_ready(void *arg, esp_event_base_t base, int32_t id, void *data);
static void np_begin(bool fresh);

static char s_host[32];

const char *net_hostname(void)
{
    if (!s_host[0]) {
        if (!cfg_get_str("hostname", s_host, sizeof(s_host)) || !s_host[0]) {
            const sapp_info_t *i = sapp_info();     /* NULL in an app that called neither sapp_init() nor sapp_set_info() */
            snprintf(s_host, sizeof(s_host), "sentinel-%s", i && i->id[0] ? i->id : "tab5");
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
    const sapp_info_t *i = sapp_info();
    mdns_instance_name_set(i && i->name[0] ? i->name : net_hostname());
    ESP_LOGI(TAG, "mDNS: %s.local", net_hostname());
    net_eth_mdns_ready();       /* Ethernet may have had its address before mDNS was up */
    net_extra_mdns_ready();     /* and so may an extra interface */
}

/*
 * The handler gives up after a few immediate retries (NET_FAILED). When the router is
 * restarting, or the saved network is not up yet at power-on, that would be the end of
 * Wi-Fi until someone typed the password again. So while a connection is wanted, try
 * again every 30 s (SN_WIFI_RETRY_MS). The timer only posts an event: the attempt itself runs
 * on the event task, in line with the Wi-Fi events that change the same state.
 */
#define WATCH_PERIOD_S 5        /* how often sn_wifi_watch() looks */
static esp_timer_handle_t s_retry_timer;

static void on_retry_timer(void *arg)
{
    (void)arg;
    static sn_wifi_watch_t w;
    bool on = s_want && !s_dead;
    sn_ntp_net(&s_ntp_w, now_ms(), s_ntp[0] && net_active() != NET_IF_NONE);
    sn_wifi_act_t act = sn_wifi_watch(&w, now_ms(), on && s_state == NET_CONNECTING && !s_choosing, on && s_state == NET_FAILED,
                                      s_retries, s_n_saved > 1 && !np_on());
    if (s_addr.netif || s_addr_x.netif) {
        esp_event_post(SN_NET_EVENT, SN_NET_ADDR, NULL, 0, 0);
    }
    if (act != SN_WIFI_WAIT) {
        esp_event_post(SN_NET_EVENT, act == SN_WIFI_RETRY ? SN_NET_RETRY : SN_NET_STUCK, NULL, 0, 0);
    }
}

/* No address for SN_WIFI_STUCK_MS. On a network: search_task() looks around first, and leaves it only for another saved one that is
 * here. Not even on one: start over. */
static void on_stuck(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    if (!s_want || s_state != NET_CONNECTING || s_choosing) {
        return;
    }
    if (s_assoc) {
        search();
        return;
    }
    ESP_LOGW(TAG, "no answer from \"%s\": trying the other saved networks", s_ssid);
    s_retries = s_max_retries;              /* the disconnect that follows ends in NET_FAILED (on_event) */
    if (s_stuck || esp_wifi_disconnect() != ESP_OK) {
        s_stuck = false;                    /* no event came the last time */
        s_state = NET_FAILED;
        xEventGroupSetBits(s_ev, BIT_FAILED);
        search();
        return;
    }
    s_stuck = true;
}

static void on_addr(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    net_addr_tick(&s_addr_x);
    if (net_addr_tick(&s_addr) == SN_ADDR_GO_AUTO && s_state == NET_CONNECTED) {
        s_ip[0] = 0;                        /* until the DHCP server's answer, or the fixed one again */
        s_state = NET_CONNECTING;
    }
}

void net_wifi_addr_note(char *out, size_t len)
{
    net_addr_note(s_addr_x.netif ? &s_addr_x : &s_addr, out, len);
}

void net_time_note(char *out, size_t len)
{
#ifndef CONFIG_LWIP_SNTP_UPDATE_DELAY
#define CONFIG_LWIP_SNTP_UPDATE_DELAY 3600000
#endif
    sn_ntp_note(&s_ntp_w, now_ms(), CONFIG_LWIP_SNTP_UPDATE_DELAY, s_ntp, out, len);
}

static void on_retry(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    if (net_reconnect() && !s_searching) {
        ESP_LOGI(TAG, "trying %s again", s_ssid);
    }
}

/* The networks this app may join, the first to try in front: its own, or the one the launcher used last, then the launcher's
 * others. None when the app's own setting is empty. The caller wipes l. Not on the event task. */
static int nets_get(sn_wifilist_t *l)
{
    char ssid[33], pass[65];
    sapp_networks_get(l);
    if (cfg_get_str("wifi_ssid", ssid, sizeof(ssid))) {
        if (!ssid[0]) {
            sn_wifilist_wipe(l);
        } else {
            int i = sn_wifilist_find(l, ssid);
            net_own_pass(pass, sizeof(pass));
            sn_wifilist_put(l, ssid, pass, i < 0 || l->net[i].hidden, NULL);
            memset(pass, 0, sizeof(pass));
            __asm__ __volatile__("" ::: "memory");
        }
    }
    return s_n_saved = l->n;
}

/* The same in memory of its own; free it with nets_free(). */
static sn_wifilist_t *nets_new(void)
{
    sn_wifilist_t *l = heap_caps_malloc(sizeof(*l), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (l) {
        nets_get(l);
    }
    return l;
}

static void nets_free(sn_wifilist_t *l)
{
    if (l) {
        sn_wifilist_wipe(l);
        free(l);
    }
}

/* Rejoin the saved network, if there is one. For after a scan or a failed switch. */
static void rejoin_saved(void)
{
    char ssid[33], pass[65] = "";
    if (cfg_get_str("wifi_ssid", ssid, sizeof(ssid)) && ssid[0]) {
        net_own_pass(pass, sizeof(pass));
        join(ssid, pass);
    }
}

static esp_err_t join(const char *ssid, const char *pass)
{
    wifi_config_t wc = {0};
    /* All of both fields: a name of 32 bytes and a key of 64 digits fill them without a NUL. */
    memcpy(wc.sta.ssid, ssid, strnlen(ssid, sizeof(wc.sta.ssid)));
    memcpy(wc.sta.password, pass ? pass : "", pass ? strnlen(pass, sizeof(wc.sta.password)) : 0);
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    /* A near access point that still has this Tab5 on its list (it went away without a goodbye: reset, power cut)
     * refuses the first attempt. Without retries the radio then takes the network's next one, however far. */
    wc.sta.failure_retry_cnt = 2;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;     /* some WPA3 access points take only the newer way */
    if (ssid != s_ssid) {
        strlcpy(s_ssid, ssid, sizeof(s_ssid));
    }
    if (pass != s_pass) {
        strlcpy(s_pass, pass ? pass : "", sizeof(s_pass));   /* for a second radio (np_do) */
    }
    ESP_LOGI(TAG, "joining \"%s\" (password of %d characters)", ssid, pass ? (int)strlen(pass) : 0);
    /* Only an existing association (or attempt) answers a disconnect with an event. */
    bool leaving = s_state == NET_CONNECTED || s_state == NET_CONNECTING;
    s_want = true;
    s_assoc = false;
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
    sn_wifilist_t *l = nets_new();      /* s_n_saved */
    for (int i = 0; l && i < l->n; i++) {
        s_fixed[i].ip = l->net[i].ip;
        s_fixed[i].keep = l->net[i].keep;
        memcpy(s_fixed[i].ssid, l->net[i].ssid, sizeof(s_fixed[i].ssid));
    }
    nets_free(l);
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
        c6_settled();           /* and a second Wi-Fi radio may still join */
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
    esp_event_handler_instance_register(SN_NET_EVENT, SN_NET_STUCK, on_stuck, NULL, NULL);
    esp_event_handler_instance_register(SN_NET_EVENT, SN_NET_ADDR, on_addr, NULL, NULL);
    const esp_timer_create_args_t ta = {.callback = on_retry_timer, .name = "net-retry"};
    if (esp_timer_create(&ta, &s_retry_timer) == ESP_OK) {
        esp_timer_start_periodic(s_retry_timer, (uint64_t)WATCH_PERIOD_S * 1000000);
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t e = esp_wifi_init(&cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "wifi init: %s", esp_err_to_name(e));
        c6_settled();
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
        c6_settled();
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
    c6_settled();               /* the saved network is joined on the event task */
    vTaskDelete(NULL);
}

/* The bring-up is over; on_c6_ready() joins the saved network. On the event task, so that it
 * runs in line with Ethernet coming and going and with a second radio being registered. */
static void c6_settled(void)
{
    s_c6_settled = true;
    if (esp_event_post(SN_NET_EVENT, SN_NET_C6_READY, NULL, 0, pdMS_TO_TICKS(1000)) != ESP_OK) {
        if (np_on()) {
            ESP_LOGE(TAG, "event queue full: the saved network waits for the radio choice's next tick");
        } else {
            auto_join();    /* one radio: join from here, as before the event */
        }
    }
}

/* Join the saved network, if there is one and joining it at start is on (wifi_auto). */
static void auto_join(void)
{
    char ssid[33];
    if (!np_on() && (s_dead || s_state == NET_OFF)) {
        return;     /* one radio and its bring-up failed: nothing joins, as before */
    }
    if (!cfg_get_int("wifi_auto", 1) || !cfg_get_str("wifi_ssid", ssid, sizeof(ssid)) || !ssid[0]) {
        return;
    }
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    net_own_pass(s_pass, sizeof(s_pass));
    if (s_parked) {
        ESP_LOGI(TAG, "Ethernet is up: not joining \"%s\" for now", ssid);
        s_park_rejoin = true;       /* it would have joined: do so when Ethernet goes */
    } else if (np_on()) {
        np_begin(false);
    } else if (!s_dead && s_state != NET_OFF) {
        join(s_ssid, s_pass);
    }
}

static void on_c6_ready(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    if (np_on() && s_np.want) {
        np_c6_changed();        /* started already (a radio registered first): the C6 may join now */
    } else {
        auto_join();
    }
}

void net_stop_for_launch(void)
{
    s_leaving = true;
    /* Leave the network the polite way, so the access point does not keep a stale client. The
     * second radio is a separate chip that would stay on the network: tell it too, and give it a
     * moment (its leave is sent from its own task). */
    const net_extra_t *x = np_on() ? net_extra_get(s_wx) : NULL;
    if (x && s_np_x_on) {
        x->leave(x->ctx);
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    /* A scan holds the C6 for seconds, and one that no longer answers for up to 30: then without a goodbye. It is
     * switched off below anyway. */
    bool talk = s_state != NET_OFF && !s_dead;
    if (net_rpc_last(talk ? 2000 : 0) && talk) {
        s_want = false;
        esp_wifi_disconnect();
        esp_wifi_stop();
    }
    /*
     * esp_wifi_remote registers esp_wifi_stop() as a shutdown handler too, so esp_restart() calls
     * it again. By then the C6 is off or starting (below) and cannot answer: the call waited out
     * esp_hosted's 5 s on every way out of an app (issue 137). esp_hosted's own restart
     * (hosted_restart_host) takes the handler out in the same way.
     */
    esp_unregister_shutdown_handler((shutdown_handler_t)esp_wifi_stop);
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
    if (s_n_saved > 1 && !np_on()) {
        return s_searching || (!s_dead && s_want && s_state == NET_FAILED && search());
    }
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
    s_turn = xSemaphoreCreateMutex();
    char mode[8];
    cfg_get_str("net", mode, sizeof(mode));
    s_mode = !strcmp(mode, "wifi") ? MODE_WIFI : !strcmp(mode, "eth") ? MODE_ETH : MODE_AUTO;
    /* lwIP and the default event loop now, not when the C6 answers: servers (the network
     * console, the web interface) open their sockets right after this returns. */
    esp_netif_init();
    esp_event_loop_create_default();
    esp_event_handler_instance_register(SN_NET_EVENT, SN_NET_ETH, on_eth, NULL, NULL);
    esp_event_handler_instance_register(SN_NET_EVENT, SN_NET_EXTRA, on_extra, NULL, NULL);
    esp_event_handler_instance_register(SN_NET_EVENT, SN_NET_C6_READY, on_c6_ready, NULL, NULL);
    np_register();
    net_c5_start(s_mode == MODE_ETH);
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
    s_n_saved = 0;
    if (np_on()) {
        /* Both radios leave, on the event task with the rest of the radio choice. */
        if (esp_event_post(SN_NET_EVENT, SN_NET_PICK_STOP, NULL, 0, pdMS_TO_TICKS(1000)) != ESP_OK) {
            ESP_LOGE(TAG, "event queue full: Wi-Fi stays on \"%s\" until the restart", s_ssid);
        }
        return;
    }
    s_want = false;
    s_ssid[0] = 0;
    memset(s_pass, 0, sizeof(s_pass));
    if (s_state != NET_OFF) {
        esp_wifi_disconnect();
        s_state = NET_IDLE;
    }
}

static esp_err_t np_connect(const char *ssid, const char *pass, int timeout_ms);

/* A person's turn to choose the network. The search ends its try first: a scan's length at most. */
static bool turn_take(void)
{
    if (!s_turn) {
        return false;                   /* before net_start() */
    }
    __atomic_add_fetch(&s_waiting, 1, __ATOMIC_SEQ_CST);
    bool ok = xSemaphoreTake(s_turn, pdMS_TO_TICKS(45000)) == pdTRUE;
    __atomic_sub_fetch(&s_waiting, 1, __ATOMIC_SEQ_CST);
    s_choosing |= ok;
    return ok;
}

static void turn_give(void)
{
    s_choosing = false;
    xSemaphoreGive(s_turn);
}

static esp_err_t connect_now(const char *ssid, const char *pass, int timeout_ms);

esp_err_t net_connect(const char *ssid, const char *pass, int timeout_ms)
{
    if (!turn_take()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t e = connect_now(ssid, pass, timeout_ms);
    if (e == ESP_OK) {
        nets_free(nets_new());          /* s_n_saved */
    }
    turn_give();
    return e;
}

esp_err_t net_connect_saved(const char *ssid, int timeout_ms)
{
    char pass[SN_WIFI_PASS_LEN];
    sn_wifilist_t *l = nets_new();
    int i = l ? sn_wifilist_find(l, ssid) : -1;
    if (l && i < 0) {
        sapp_networks_get(l);           /* also after "forget" in this app, which leaves the launcher's alone */
        i = sn_wifilist_find(l, ssid);
    }
    if (i >= 0) {
        memcpy(pass, l->net[i].pass, sizeof(pass));
    }
    nets_free(l);
    if (i < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t e = net_connect(ssid, pass, timeout_ms);
    memset(pass, 0, sizeof(pass));
    __asm__ __volatile__("" ::: "memory");
    return e;
}

int net_saved(char (*ssid)[33], int max)
{
    sn_wifilist_t *l = nets_new();
    int n = l ? l->n : 0;
    for (int i = 0; i < n && i < max; i++) {
        memcpy(ssid[i], l->net[i].ssid, 33);
    }
    nets_free(l);
    return n;
}

static esp_err_t connect_now(const char *ssid, const char *pass, int timeout_ms)
{
    /* Right after start the C6 is still coming up (about 4 s): wait for it rather than
     * refuse a "wifi connect" that arrives early. */
    for (int i = 0; i < 100 && s_state == NET_OFF && !s_dead && s_mode != MODE_ETH && s_ev; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (np_on()) {
        return np_connect(ssid, pass, timeout_ms);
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
        net_own_save(ssid, pass);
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

/* After a scan that stopped the C6's attempt: start it again. With a second radio, only if the
 * radio choice still wants the C6 (on the event task); without, rejoin the saved network. */
static void c6_resume(void)
{
    if (!np_on()) {
        rejoin_saved();
    } else if (esp_event_post(SN_NET_EVENT, SN_NET_PICK_RESUME, NULL, 0, pdMS_TO_TICKS(1000)) != ESP_OK) {
        ESP_LOGW(TAG, "event queue full: the C6 waits for its next retry");
    }
}

typedef struct {
    net_ap_t *out;
    int n, max;
    const sn_wifilist_t *saved;         /* may be NULL */
} scan_acc_t;

static bool is_saved(const scan_acc_t *a, const char *ssid)
{
    return a->saved && sn_wifilist_find(a->saved, ssid) >= 0;
}

static void x_found(void *arg, const char *ssid, int8_t rssi, uint8_t channel, bool secure)
{
    scan_acc_t *a = arg;
    net_ap_merge(a->out, &a->n, a->max, ssid, rssi, channel, secure, NET_AP_EXTRA, is_saved(a, ssid));
}

/* The C6's scan into a; false when it could not scan. */
static bool c6_scan(scan_acc_t *a)
{
    if (s_state == NET_OFF) {
        return false;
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
            c6_resume();
        }
        return false;
    }
    if (esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
        for (int i = 0; i < n; i++) {
            const char *ssid = (const char *)recs[i].ssid;
            net_ap_merge(a->out, &a->n, a->max, ssid, recs[i].rssi, recs[i].primary,
                         recs[i].authmode != WIFI_AUTH_OPEN, NET_AP_C6, is_saved(a, ssid));
        }
    }
    free(recs);
    if (interrupted) {
        c6_resume();
    }
    return true;
}

#define NET_X_SCAN_MS 20000

/* Both radios' scan; the caller has the turn. */
static int scan_now(net_ap_t *out, int max, const sn_wifilist_t *saved)
{
    scan_acc_t a = {.out = out, .n = 0, .max = max, .saved = saved};
    bool any = c6_scan(&a);
    /* The second radio (the C5) also lists the 5 GHz networks the C6 cannot hear. */
    const net_extra_t *x = np_on() && !s_x_gone ? net_extra_get(s_wx) : NULL;
    /* 20 s: the C5 scans both bands, and while it carries a network it returns to that
     * network's channel between channels; 5 GHz DFS channels are listened to, not probed.
     * On the bench (2026-12-13) that ran past 8 s. */
    if (x && x->scan && x->scan(x->ctx, x_found, &a, NET_X_SCAN_MS) >= 0) {
        any = true;
    }
    if (!any) {
        return -1;
    }
    net_ap_sort(out, a.n);
    return a.n;
}

int net_scan(net_ap_t *out, int max)
{
    if (!turn_take()) {
        return -1;
    }
    sn_wifilist_t *l = heap_caps_malloc(sizeof(*l), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (l && !nets_get(l)) {
        sapp_networks_get(l);           /* "forget" in this app: the launcher's can still be chosen without a password */
    }
    int n = scan_now(out, max, l);
    nets_free(l);
    turn_give();
    return n;
}

/* ------------------------------------------------------------ several saved networks */

#define SEARCH_APS   40
#define SEARCH_TRY_MS 15000

static bool search_on(void)
{
    return (np_on() ? s_np_want : s_want && !s_dead) && !s_leaving && !s_parked && !s_waiting;
}

static bool np_try(const char *ssid, const char *pass, int timeout_ms, esp_err_t *err);
static bool x_usable(void);

typedef enum { TRY_FAILED, TRY_UP, TRY_SLOW } try_t;

/* One try with one network, on whichever radio takes it. TRY_SLOW: it gave no address yet and there is no other one here (!more),
 * so it stays. */
static try_t try_one(const sn_wifi_net_t *w, bool more)
{
    if (np_on()) {
        esp_err_t e;
        return np_try(w->ssid, w->pass, x_usable() ? 2 * SEARCH_TRY_MS : SEARCH_TRY_MS, &e) ? TRY_UP :
               !more && e == ESP_ERR_TIMEOUT && np_slow(&s_np, x_usable()) ? TRY_SLOW : TRY_FAILED;
    }
    EventBits_t b = 0;
    s_max_retries = 1;
    if (join(w->ssid, w->pass) == ESP_OK) {
        for (int t = 0; t < SEARCH_TRY_MS && !(b & (BIT_GOT_IP | BIT_FAILED)) && search_on(); t += 200) {
            b = xEventGroupWaitBits(s_ev, BIT_GOT_IP | BIT_FAILED, pdFALSE, pdFALSE, pdMS_TO_TICKS(200));
        }
    } else {
        s_state = NET_FAILED;
    }
    s_max_retries = 4;
    if (!(b & (BIT_GOT_IP | BIT_FAILED)) && search_on() && s_state == NET_CONNECTING) {
        if (s_assoc && !more) {
            return TRY_SLOW;
        }
        /* On the network, or nearly, but no address: leave it, for the next one or the next look. */
        s_retries = s_max_retries;
        esp_wifi_disconnect();
        xEventGroupWaitBits(s_ev, BIT_FAILED, pdFALSE, pdFALSE, pdMS_TO_TICKS(1000));
        if (s_state == NET_CONNECTING) {
            s_state = NET_FAILED;
        }
    }
    return b & BIT_GOT_IP ? TRY_UP : TRY_FAILED;
}

/* One look around, then one try with each saved network that is here, and with the hidden ones. */
static void search_task(void *arg)
{
    (void)arg;
    net_ap_t *aps = heap_caps_calloc(SEARCH_APS, sizeof(*aps), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    sn_wifi_seen_t *seen = heap_caps_calloc(SEARCH_APS, sizeof(*seen), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (aps && seen && xSemaphoreTake(s_turn, 0) == pdTRUE) {
        s_choosing = true;
        sn_wifilist_t *l = nets_new();
        int n = l && l->n > 1 && search_on() ? scan_now(aps, SEARCH_APS, l) : -1;
        for (int i = 0; i < n; i++) {
            strlcpy(seen[i].ssid, aps[i].ssid, sizeof(seen[i].ssid));
            seen[i].rssi = aps[i].rssi;
        }
        uint8_t order[SN_WIFI_MAX];
        /* Asked after the scan: the address may have come meanwhile. */
        bool slow = np_on() ? np_slow(&s_np, x_usable()) : s_state == NET_CONNECTING && s_assoc;
        int m = n < 0 || (!slow && (np_on() ? s_np_active != NP_NONE : s_state == NET_CONNECTED)) ? 0 :
                slow ? sn_wifilist_order_slow(l, seen, n, s_ssid, order) : sn_wifilist_order(l, seen, n, order);
        try_t up = TRY_FAILED;
        if (slow && !m) {
            ESP_LOGI(TAG, "no address from \"%s\" yet, and no other saved network here: waiting", s_ssid);
        } else if (n >= 0) {
            ESP_LOGI(TAG, "%d of %d saved networks to try", m, l->n);
        }
        for (int i = 0; i < m && !up && search_on(); i++) {
            up = try_one(&l->net[order[i]], sn_wifilist_more(l, seen, n, order, m, i));
        }
        if (np_on() && m > 0 && !up && search_on()) {
            esp_event_post(SN_NET_EVENT, SN_NET_PICK_RESTORE, NULL, 0, pdMS_TO_TICKS(1000));
        }
        nets_free(l);
        turn_give();
    }
    free(aps);
    free(seen);
    s_searching = false;
    vTaskDelete(NULL);
}

/* Look for a saved network in the background. False when that is not possible now. */
static bool search(void)
{
    if (s_leaving || !s_turn || __atomic_exchange_n(&s_searching, true, __ATOMIC_SEQ_CST)) {
        return false;
    }
    if (xTaskCreate(search_task, "net-search", 6144, NULL, 4, NULL) != pdPASS) {
        s_searching = false;
        return false;
    }
    return true;
}

/* ------------------------------------------------------------ two Wi-Fi radios (net_pick.h) */

#define BIT_PICK_STARTED BIT5   /* np_connect(): the event task took the new network */

typedef struct {
    char ssid[33];
    char pass[65];
} pick_target_t;

static uint32_t fnv1a(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h;
}

/* The per-network radio setting: key "wr_" + the SSID's FNV-1a hash in hex (setting keys are at
 * most 15 characters), value "<pick> <learned>": pick "auto", "c6" or the second radio's key;
 * learned "-", "c6" or that key. No setting: auto, nothing learned. */
static void pref_key(const char *ssid, char key[12])
{
    snprintf(key, 12, "wr_%08lx", (unsigned long)fnv1a(ssid));
}

static const char *x_key(void)
{
    const net_extra_t *x = net_extra_get(s_wx);
    return x && x->key && x->key[0] ? x->key : "x";
}

static np_radio_t radio_named(const char *w)
{
    return !strcmp(w, "c6") ? NP_C6 : np_on() && !strcmp(w, x_key()) ? NP_X : NP_NONE;
}

static const char *radio_word(np_radio_t r)
{
    return r == NP_C6 ? "c6" : r == NP_X ? x_key() : "-";
}

/* The setting's two words as stored, so that one of them is rewritten without losing the other,
 * even a radio key this app does not know (the C5 pinned, and this boot without it). Defaults
 * "auto" and "-". Writers hold s_pref_lock around the read and the write. */
static void prefs_raw(const char *ssid, char pw[16], char lw[16])
{
    char key[12], v[40] = "";
    strlcpy(pw, "auto", 16);
    strlcpy(lw, "-", 16);
    if (!ssid || !ssid[0]) {
        return;
    }
    pref_key(ssid, key);
    if (!cfg_get_str(key, v, sizeof(v)) || !v[0]) {
        return;
    }
    char *sp = strchr(v, ' ');
    if (sp) {
        *sp = 0;
        if (sp[1]) {
            strlcpy(lw, sp + 1, 16);
        }
    }
    strlcpy(pw, v, 16);
}

/* Fails when the app's settings are unavailable (sapp_init() no longer erases an NVS it cannot
 * open, so the app can run without them). Erasing a setting that is not there is no failure (cfg_erase() says ESP_OK). */
static esp_err_t prefs_write(const char *ssid, const char *pw, const char *lw)
{
    char key[12], v[40];
    pref_key(ssid, key);
    if (!strcmp(pw, "auto") && !strcmp(lw, "-")) {
        return cfg_erase(key);          /* a key that is not there is not an error */
    }
    snprintf(v, sizeof(v), "%s %s", pw, lw);
    return cfg_set_str(key, v);
}

static void prefs_get(const char *ssid, np_pick_t *pick, np_radio_t *learned)
{
    char pw[16], lw[16];
    prefs_raw(ssid, pw, lw);
    *learned = radio_named(lw);
    np_radio_t r = radio_named(pw);
    *pick = r == NP_C6 ? NP_PIN_C6 : r == NP_X ? NP_PIN_X : NP_AUTO;
}

/* Learned radios are written from a short-lived task, not the event task: an NVS write is too
 * long and too deep for it. The last one asked for wins. */
static portMUX_TYPE s_learn_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    char ssid[33];
    char word[16];
    bool pending, running;
} s_learn;

static void learn_task(void *arg)
{
    (void)arg;
    for (;;) {
        char ssid[33], word[16], pw[16], lw[16];
        taskENTER_CRITICAL(&s_learn_mux);
        if (!s_learn.pending) {
            s_learn.running = false;
            taskEXIT_CRITICAL(&s_learn_mux);
            break;
        }
        memcpy(ssid, s_learn.ssid, sizeof(ssid));
        memcpy(word, s_learn.word, sizeof(word));
        s_learn.pending = false;
        taskEXIT_CRITICAL(&s_learn_mux);
        if (xSemaphoreTake(s_pref_lock, pdMS_TO_TICKS(1000)) == pdTRUE) {
            prefs_raw(ssid, pw, lw);
            if (strcmp(lw, word)) {
                prefs_write(ssid, pw, word);
            }
            xSemaphoreGive(s_pref_lock);
        }
    }
    vTaskDelete(NULL);
}

static void prefs_learn(const char *ssid, np_radio_t learned)
{
    if (!ssid[0]) {
        return;
    }
    const char *word = radio_word(learned);     /* outside: it may take net_extra's lock */
    taskENTER_CRITICAL(&s_learn_mux);
    strlcpy(s_learn.ssid, ssid, sizeof(s_learn.ssid));
    strlcpy(s_learn.word, word, sizeof(s_learn.word));
    s_learn.pending = true;
    bool start = !s_learn.running;
    s_learn.running = true;
    taskEXIT_CRITICAL(&s_learn_mux);
    if (start && xTaskCreate(learn_task, "net-learn", 3072, NULL, 2, NULL) != pdPASS) {
        taskENTER_CRITICAL(&s_learn_mux);
        s_learn.running = false;
        taskEXIT_CRITICAL(&s_learn_mux);
        ESP_LOGW(TAG, "no memory for a task: \"%s\" keeps the radio it learned before", ssid);
    }
}

/* The C6 joins the wanted network; before its bring-up finished, on_c6_ready() catches up. */
static void c6_join_now(void)
{
    if (!s_dead && s_state != NET_OFF && !s_c6_blocked && s_ssid[0]) {
        join(s_ssid, s_pass);
    }
}

/* The C6 leaves, and does not retry. */
static void c6_leave_now(void)
{
    bool leaving = s_state == NET_CONNECTED || s_state == NET_CONNECTING;
    s_want = false;
    s_ip[0] = 0;
    if (s_dead || s_state == NET_OFF) {
        return;
    }
    if (leaving) {
        /* If the C6 joins again before the disconnect event comes, that event is this leave,
         * not a failure of the new attempt (on_event). */
        s_self_leave = true;
        if (esp_wifi_disconnect() != ESP_OK) {
            s_self_leave = false;
        }
    }
    s_state = NET_IDLE;
}

/* np's inputs that follow the radios themselves. */
static void np_sync(void)
{
    s_np.c6_ok = !s_dead && s_state != NET_OFF && !s_c6_blocked;
    s_np.x_ok = np_on() && !s_x_gone;
}

static const char *np_name(np_radio_t r)
{
    const net_extra_t *x = net_extra_get(s_wx);
    return r == NP_C6 ? "the ESP32-C6" : r == NP_X && x ? x->name : "no radio";
}

/* Carry out what np asked for, then publish its state to other tasks. Event task. */
static void np_do(unsigned a)
{
    if (s_leaving) {
        return;     /* on the way out nothing joins: the C6's cut link would send the C5 to the network */
    }
    const net_extra_t *x = net_extra_get(s_wx);
    if (a & NP_C6_LEAVE) {
        ESP_LOGI(TAG, "the ESP32-C6 leaves \"%s\"", s_ssid);
        c6_leave_now();
    }
    if ((a & NP_X_LEAVE) && x) {
        ESP_LOGI(TAG, "%s leaves \"%s\"", x->name, s_ssid);
        x->leave(x->ctx);
    }
    if (a & NP_C6_JOIN) {
        c6_join_now();
    }
    if ((a & NP_X_JOIN) && x) {
        ESP_LOGI(TAG, "%s joins \"%s\"", x->name, s_ssid);
        const fixed_t *f = fixed_for(s_ssid);
        if (x->fixed) {
            esp_netif_ip_info_t i;
            net_addr_info(&f->ip, &i);
            s_x_told = f->ip.bits && !s_np.c6_on && !s_addr.netif;
            x->fixed(x->ctx, s_x_told ? &i : NULL);
        }
        if (!x->join(x->ctx, s_ssid, s_pass)) {
            ESP_LOGW(TAG, "%s refused to join \"%s\"", x->name, s_ssid);
        }
    }
    addr_pass_on();
    if (a & NP_LEARN) {
        prefs_learn(s_ssid, s_np.learned);
    }
    np_radio_t act = np_active(&s_np);
    if (act != (np_radio_t)s_np_active) {
        ESP_LOGI(TAG, "Wi-Fi \"%s\": %s carries it", s_ssid, np_name(act));
    }
    s_np_active = act;
    s_np_want = s_np.want;
    s_np_x_on = s_np.x_on;
    s_np_hopeless = np_hopeless(&s_np);
    if (act != NP_NONE) {
        xEventGroupSetBits(s_ev, BIT_PICK_UP);
    }
    if (s_np_hopeless) {
        xEventGroupSetBits(s_ev, BIT_PICK_FAIL);
    }
}

/* Start np on s_ssid / s_pass. fresh: net_connect() of a network, which races both radios unless
 * one is remembered for it. */
static void np_begin(bool fresh)
{
    np_sync();
    prefs_get(s_ssid, &s_np.pick, &s_np.learned);
    np_do(np_start(&s_np, now_ms(), fresh && s_np.learned == NP_NONE));
}

/* The C6 came up, or its link failed. */
static void np_c6_changed(void)
{
    if (!np_on()) {
        return;
    }
    np_sync();
    np_do(np_replan(&s_np, now_ms()));
}

/* Ethernet came (up) or went, with two radios: as on_eth(), for both. */
static void np_on_eth(bool up)
{
    if (up) {
        sntp_once();
        if (s_mode == MODE_AUTO && !s_parked) {
            s_parked = true;
            s_park_rejoin = s_np.want;
            if (s_np.want) {
                ESP_LOGI(TAG, "Ethernet is up: Wi-Fi leaves \"%s\"", s_ssid);
                np_do(np_stop(&s_np));
            }
        }
    } else if (s_parked) {
        s_parked = false;
        if (s_park_rejoin) {
            ESP_LOGI(TAG, "Ethernet is down: back to Wi-Fi");
            np_begin(false);
        }
        s_park_rejoin = false;
    }
}

/* Whether the second radio can join now. NET_C5_NONE with a second radio: one the app brought itself. */
static bool x_usable(void)
{
    net_c5_state_t c5 = net_c5_state();
    return np_on() && !s_x_gone && (c5 == NET_C5_READY || c5 == NET_C5_NONE);
}

static void on_np_timer(void *arg)
{
    (void)arg;
    if (s_np_want) {
        esp_event_post(SN_NET_EVENT, SN_NET_PICK_TICK, NULL, 0, 0);
    }
    /* Neither radio gets the network, and others are saved: look for one of them, then again some time after that search. */
    static int64_t next, down_at;
    int64_t now = now_ms();
    bool due = false;
    if (!s_np_want || s_np_active != NP_NONE) {
        down_at = 0;
    } else {
        down_at = down_at ? down_at : now;
        np_t p = s_np;          /* the event task's; one that is half changed is looked at again in a second */
        due = s_n_saved > 1 && np_search_due(&p, x_usable(), now - down_at);
    }
    if (np_search_now(&next, now, s_searching, due)) {
        search();
    }
}

static void on_pick(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    switch (id) {
    case SN_NET_PICK_ADOPT: {
        int x = *(const int *)data;
        if (s_wx >= 0 || s_mode == MODE_ETH) {
            return;     /* one second radio; with net = eth, no Wi-Fi at all */
        }
        const esp_timer_create_args_t ta = {.callback = on_np_timer, .name = "net-pick"};
        if (esp_timer_create(&ta, &s_np_timer) != ESP_OK || esp_timer_start_periodic(s_np_timer, 1000000) != ESP_OK) {
            ESP_LOGE(TAG, "no timer: the second Wi-Fi radio is not used");
            return;
        }
        s_wx = x;
        ESP_LOGI(TAG, "second Wi-Fi radio: %s", np_name(NP_X));
        if (!s_c6_settled) {
            return;     /* on_c6_ready() joins the saved network with both */
        }
        np_sync();
        if (s_want) {
            /* The C6 has the network or is joining it: carry on from there. */
            s_np.c6_on = true;
            s_np.c6_up = net_c6_connected();
            np_begin(false);
            if (s_state == NET_FAILED) {
                np_do(np_c6_lost(&s_np, now_ms(), s_state == NET_FAILED));
            }
        } else if (!s_park_rejoin && (s_dead || s_state == NET_OFF)) {
            auto_join();    /* the C6 cannot: the second radio joins the saved network */
        }
        return;
    }
    case SN_NET_PICK_TICK:
        if (np_on()) {
            np_c6_changed();
        }
        return;
    case SN_NET_PICK_CONNECT: {
        const pick_target_t *t = data;
        if (np_on()) {
            np_do(np_stop(&s_np));     /* both leave the network they are on */
        }
        strlcpy(s_ssid, t->ssid, sizeof(s_ssid));
        strlcpy(s_pass, t->pass, sizeof(s_pass));
        xEventGroupClearBits(s_ev, BIT_PICK_UP | BIT_PICK_FAIL);
        xEventGroupSetBits(s_ev, BIT_PICK_STARTED);
        if (np_on()) {
            np_begin(true);
        }
        return;
    }
    case SN_NET_PICK_RESTORE: {
        char ssid[33];
        if (!np_on()) {
            return;
        }
        np_do(np_stop(&s_np));
        if (cfg_get_str("wifi_ssid", ssid, sizeof(ssid)) && ssid[0]) {
            strlcpy(s_ssid, ssid, sizeof(s_ssid));
            net_own_pass(s_pass, sizeof(s_pass));
            np_begin(false);
        } else {
            s_ssid[0] = 0;
            memset(s_pass, 0, sizeof(s_pass));
        }
        return;
    }
    case SN_NET_PICK_STOP:
        if (np_on()) {
            np_do(np_stop(&s_np));
        }
        s_ssid[0] = 0;
        memset(s_pass, 0, sizeof(s_pass));
        s_park_rejoin = false;
        return;
    case SN_NET_PICK_CONFIG:
        if (np_on() && xSemaphoreTake(s_pref_lock, pdMS_TO_TICKS(1000)) == pdTRUE) {
            prefs_get(s_ssid, &s_np.pick, &s_np.learned);
            xSemaphoreGive(s_pref_lock);
            np_c6_changed();
        }
        return;
    case SN_NET_PICK_RESUME:
        if (np_on() && s_np.c6_on && !s_want) {
            c6_join_now();
        }
        return;
    case SN_NET_PICK_GONE:
        s_x_gone = true;
        if (np_on()) {
            ESP_LOGI(TAG, "%s is the app's now: the ESP32-C6 carries Wi-Fi", np_name(NP_X));
            np_c6_changed();    /* x_ok false: the C6 takes over, the C5 leaves (without radio calls) */
        }
        return;
    default:
        return;
    }
}

static atomic_bool s_np_ready;  /* net_start() registered on_pick */

static void np_register(void)
{
    if (!s_pref_lock) {
        s_pref_lock = xSemaphoreCreateMutex();
    }
    for (int id = SN_NET_PICK_ADOPT; id <= SN_NET_PICK_GONE; id++) {
        esp_event_handler_instance_register(SN_NET_EVENT, id, on_pick, NULL, NULL);
    }
    atomic_store(&s_np_ready, true);
    int x = s_wx_pending;
    if (x >= 0) {
        esp_event_post(SN_NET_EVENT, SN_NET_PICK_ADOPT, &x, sizeof(x), pdMS_TO_TICKS(1000));
    }
}

void net_wifi_radio_gone(void)
{
    if (esp_event_post(SN_NET_EVENT, SN_NET_PICK_GONE, NULL, 0, pdMS_TO_TICKS(1000)) != ESP_OK) {
        s_x_gone = true;        /* the next tick's np_sync() picks it up */
        ESP_LOGW(TAG, "event queue full: the C5 drops out at the next tick");
    }
}

bool net_wifi_radio_registered(void)
{
    return s_wx_pending >= 0 || s_wx >= 0;
}

void net_wifi_radio_added(int id)
{
    if (s_wx_pending >= 0) {
        ESP_LOGW(TAG, "only one second Wi-Fi radio: extra interface %d stays a plain one", id);
        return;
    }
    s_wx_pending = id;
    if (atomic_load(&s_np_ready)) {
        esp_event_post(SN_NET_EVENT, SN_NET_PICK_ADOPT, &id, sizeof(id), pdMS_TO_TICKS(1000));
    }
}

/* Both radios leave their network and go for this one. True: one of them carries it. */
static bool np_try(const char *ssid, const char *pass, int timeout_ms, esp_err_t *err)
{
    pick_target_t t = {0};
    strlcpy(t.ssid, ssid, sizeof(t.ssid));
    strlcpy(t.pass, pass ? pass : "", sizeof(t.pass));
    xEventGroupClearBits(s_ev, BIT_PICK_STARTED | BIT_PICK_UP | BIT_PICK_FAIL);
    *err = esp_event_post(SN_NET_EVENT, SN_NET_PICK_CONNECT, &t, sizeof(t), pdMS_TO_TICKS(1000));
    memset(&t, 0, sizeof(t));
    if (*err != ESP_OK) {
        return false;
    }
    *err = ESP_ERR_TIMEOUT;
    int64_t t0 = now_ms();
    if (!(xEventGroupWaitBits(s_ev, BIT_PICK_STARTED, pdFALSE, pdFALSE, pdMS_TO_TICKS(2000)) & BIT_PICK_STARTED)) {
        return false;       /* the event task is busy: the switch is still queued */
    }
    int left = timeout_ms - (int)(now_ms() - t0);
    return xEventGroupWaitBits(s_ev, BIT_PICK_UP | BIT_PICK_FAIL, pdFALSE, pdFALSE,
                               pdMS_TO_TICKS(left > 0 ? left : 0)) & BIT_PICK_UP;
}

static esp_err_t np_connect(const char *ssid, const char *pass, int timeout_ms)
{
    /* As without a second radio: the C6 is still coming up for about 4 s after start. */
    for (int i = 0; i < 100 && !s_c6_settled; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    esp_err_t e;
    if (np_try(ssid, pass, timeout_ms, &e)) {
        net_own_save(ssid, pass);
        return ESP_OK;
    }
    if (e == ESP_ERR_TIMEOUT) {
        /* Neither radio got the new network: back to the saved one, or with none saved, stop. Behind a switch that is
         * still queued, so the caller's "failed" holds. */
        esp_event_post(SN_NET_EVENT, SN_NET_PICK_RESTORE, NULL, 0, pdMS_TO_TICKS(1000));
    }
    return e;
}

bool net_test_c6_block(bool block)
{
    if (!np_on()) {
        return false;
    }
    s_c6_blocked = block;
    esp_event_post(SN_NET_EVENT, SN_NET_PICK_CONFIG, NULL, 0, pdMS_TO_TICKS(1000));
    return true;
}

net_pick_t net_wifi_pick(const char *ssid)
{
    np_pick_t p;
    np_radio_t l;
    if (!ssid) {
        ssid = s_ssid[0] ? s_ssid : NULL;
    }
    char saved[33];
    if (!ssid && cfg_get_str("wifi_ssid", saved, sizeof(saved)) && saved[0]) {
        ssid = saved;
    }
    if (!ssid || !s_pref_lock || xSemaphoreTake(s_pref_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return NET_PICK_AUTO;
    }
    prefs_get(ssid, &p, &l);
    xSemaphoreGive(s_pref_lock);
    return p == NP_PIN_C6 ? NET_PICK_C6 : p == NP_PIN_X ? NET_PICK_EXTRA : NET_PICK_AUTO;
}

esp_err_t net_wifi_set_pick(const char *ssid, net_pick_t pick)
{
    char cur[33];
    if (!ssid) {
        strlcpy(cur, s_ssid, sizeof(cur));
        if (!cur[0] && (!cfg_get_str("wifi_ssid", cur, sizeof(cur)) || !cur[0])) {
            return ESP_ERR_NOT_FOUND;
        }
        ssid = cur;
    }
    if (!ssid[0] || (pick == NET_PICK_EXTRA && !np_on()) || !s_pref_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    char pw[16], lw[16];
    if (xSemaphoreTake(s_pref_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    prefs_raw(ssid, pw, lw);
    esp_err_t e = prefs_write(ssid, pick == NET_PICK_C6 ? "c6" : pick == NET_PICK_EXTRA ? x_key() : "auto", lw);
    xSemaphoreGive(s_pref_lock);
    if (e != ESP_OK) {
        /* Not stored, so it would not apply either (SN_NET_PICK_CONFIG reads it back). */
        return e == ESP_ERR_INVALID_STATE ? ESP_ERR_NVS_INVALID_STATE : e;
    }
    if (np_on() && !strcmp(ssid, s_ssid)) {
        esp_event_post(SN_NET_EVENT, SN_NET_PICK_CONFIG, NULL, 0, pdMS_TO_TICKS(1000));
    }
    return ESP_OK;
}

const char *net_wifi_radio_key(net_radio_t r)
{
    return r == NET_RADIO_C6 ? "c6" : r == NET_RADIO_EXTRA && np_on() ? x_key() : "-";
}

const char *net_wifi_band(uint8_t channel)
{
    return !channel ? "?" : channel > 14 ? "5 GHz" : "2.4 GHz";
}

const char *net_wifi_phy_name(uint8_t gen)
{
    static const char *const names[] = {"?", "802.11b", "802.11a", "802.11g", "802.11n", "802.11ac", "802.11ax"};
    return gen < sizeof(names) / sizeof(names[0]) ? names[gen] : "?";
}

/* The top PHY rate of one spatial stream with the short guard interval, at the highest MCS the
 * ESP32-C6 and C5 support (802.11n MCS7, 802.11ac MCS8 at 20 MHz, 802.11ax MCS9). */
static uint32_t phy_kbps(uint8_t gen, uint8_t mhz)
{
    switch (gen) {
    case 1:
        return 11000;
    case 2:
    case 3:
        return 54000;
    case 4:
        return mhz >= 40 ? 150000 : 72200;
    case 5:
        return mhz >= 80 ? 433300 : mhz >= 40 ? 200000 : 86700;
    case 6:
        return mhz >= 80 ? 480400 : mhz >= 40 ? 229400 : 114700;
    default:
        return 0;
    }
}

bool net_wifi_link(net_wifi_link_t *out)
{
    memset(out, 0, sizeof(*out));
    net_radio_t r = net_wifi_radio();
    static net_wifi_link_t s_seen;      /* the C6's, as last read */
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    if (r == NET_RADIO_C6 && net_rpc_busy()) {
        /* A settings page asks from the UI's task, which must not stand still for a scan or for a C6 that hangs. */
        taskENTER_CRITICAL(&mux);
        *out = s_seen;
        taskEXIT_CRITICAL(&mux);
        return out->name && s_state == NET_CONNECTED && !strcmp(out->ssid, s_ssid);
    }
    if (r == NET_RADIO_C6) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
            return false;
        }
        out->channel = ap.primary;
        out->rssi = ap.rssi;
        wifi_phy_mode_t pm;
        if (esp_wifi_sta_get_negotiated_phymode(&pm) == ESP_OK) {
            static const uint8_t gen[] = {
                [WIFI_PHY_MODE_11B] = 1, [WIFI_PHY_MODE_11A] = 2, [WIFI_PHY_MODE_11G] = 3, [WIFI_PHY_MODE_HT20] = 4,
                [WIFI_PHY_MODE_HT40] = 4, [WIFI_PHY_MODE_VHT20] = 5, [WIFI_PHY_MODE_HE20] = 6,
            };
            out->wifi_gen = (unsigned)pm < sizeof(gen) ? gen[pm] : 0;
            out->bandwidth = pm == WIFI_PHY_MODE_HT40 ? 40 : out->wifi_gen ? 20 : 0;
        } else {
            out->wifi_gen = ap.phy_11ax ? 6 : ap.phy_11n ? 4 : ap.phy_11g ? 3 : ap.phy_11b ? 1 : 0;
            out->bandwidth = out->wifi_gen ? (ap.second ? 40 : 20) : 0;
        }
        out->name = "ESP32-C6";
    } else if (r == NET_RADIO_EXTRA) {
        const net_extra_t *x = net_extra_get(s_wx);
        if (!x || !x->assoc || !x->assoc(x->ctx, &out->channel, &out->bandwidth, &out->wifi_gen, &out->rssi)) {
            return false;
        }
        out->name = x->name;
    } else {
        return false;
    }
    out->radio = r;
    strlcpy(out->ssid, s_ssid, sizeof(out->ssid));
    out->phy_kbps = phy_kbps(out->wifi_gen, out->bandwidth);
    if (r == NET_RADIO_C6) {
        taskENTER_CRITICAL(&mux);
        s_seen = *out;
        taskEXIT_CRITICAL(&mux);
    }
    return true;
}
