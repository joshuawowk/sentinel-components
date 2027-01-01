/* Wi-Fi through the Tab5's ESP32-C6 co-processor. */
/*
 * Wi-Fi through the Tab5's ESP32-C6 (esp_hosted over SDIO), adapted from Sentinel
 * Bootloader's net.c. Credentials are the settings wifi_ssid / wifi_pass.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char ssid[33];
    int8_t rssi;            /* the strongest any radio heard */
    uint8_t channel;        /* ... on this channel; above 14: 5 GHz */
    bool secure;
    bool known;
    uint8_t radios;         /* NET_AP_C6 and/or NET_AP_EXTRA: which radios found it */
} net_ap_t;
#define NET_AP_C6    0x01u
#define NET_AP_EXTRA 0x02u  /* the second Wi-Fi radio (the C5): "Two Wi-Fi radios" below */

typedef enum {
    NET_OFF = 0,        /* co-processor link not up (yet) */
    NET_IDLE,           /* radio up, not connected */
    NET_CONNECTING,
    NET_CONNECTED,
    NET_FAILED,         /* last attempt failed */
} net_state_t;

/* Start bringing the radio up in the background; reconnects to the saved network. */
void net_start(void);

/*
 * Wired Ethernet (a USB adapter, see sapp_net_eth.h) and Wi-Fi. Setting "net":
 *   auto  (default) Ethernet when an adapter has an address, Wi-Fi otherwise: while
 *         Ethernet is up, Wi-Fi leaves its network, and it rejoins when Ethernet goes away
 *   wifi  Wi-Fi only; USB Ethernet adapters are ignored
 *   eth   Ethernet only; the ESP32-C6 is not started
 */
typedef enum { NET_IF_NONE = 0, NET_IF_WIFI, NET_IF_ETH, NET_IF_EXTRA } net_if_t;
const char *net_mode(void);         /* "auto", "wifi" or "eth" */
net_if_t net_active(void);          /* the interface the app is reachable on */
esp_netif_t *net_active_netif(void);    /* its esp_netif, NULL for none */
/* A network is set up: a saved Wi-Fi network, or net = eth. */
bool net_configured(void);
/* Wi-Fi left its network because Ethernet is up (net = auto). */
bool net_wifi_parked(void);
/* Leave the network on both radios and power-cycle the ESP32-C6. Only for the way out, from the
 * app's sapp_on_exit() function: Wi-Fi does not come back before the restart. Whatever the app
 * still has to send must be gone by now. */
void net_stop_for_launch(void);
/* The saved network's state. With a second Wi-Fi radio ("Two Wi-Fi radios" below): connected
 * while either radio carries it, connecting while one is trying. */
net_state_t net_state(void);
/* The link to the ESP32-C6 broke; only a restart brings it back (a second radio still works). */
bool net_failed(void);
const char *net_ssid(void);             /* network being joined / joined */
/* The address of the active interface (Ethernet or Wi-Fi), "" when there is none. */
void net_ip(char out[16]);
void net_wifi_ip(char out[16]);         /* Wi-Fi's own address, on whichever radio carries it */
int net_rssi(void);                     /* of the radio that carries Wi-Fi; 0 without */
/* Reconnect attempts used since the last join, and swallowed switch-network disconnects (for `wifi`). */
int net_retries(void);
int net_stale_leaves(void);
/*
 * After a drop used up its retries (NET_FAILED) while a connection is still wanted, start
 * over with the same network. False when there is nothing to retry. Long downloads call
 * this while they wait for the link to come back.
 */
bool net_reconnect(void);
void net_test_exhaust(void);        /* test hook: drop the link as if every retry had failed */
/* Test hook, with a second Wi-Fi radio: the radio choice treats the C6 as down (block) or up
 * again, as if its link had failed. False without a second radio. */
bool net_test_c6_block(bool block);
void net_c6_version(char *out, size_t len);
/* The C6's esp_hosted major.minor differs from the one this host was built for. False while unknown. */
bool net_c6_mismatch(void);
/* "c6 2.12.16 (host expects 2.12)", with " mismatch" appended when they differ. */
void net_c6_summary(char *out, size_t len);
/* "2.12": the version the host's esp_hosted component was built to talk to. */
void net_c6_expected(char *out, size_t len);

/* Blocking. Returns the number of networks found, strongest first, or -1 when the C6 is not up.
 * With a second Wi-Fi radio that can scan now (the C5), its networks are merged in, so 5 GHz-only
 * networks are listed too (net_ap_t.radios says which radio heard each); that adds up to 20 s
 * (the C5 scans both bands; while it carries a network, it returns to that channel between them).
 * Not from the event task. */
int net_scan(net_ap_t *out, int max);
/* Blocking. On success the credentials are saved and used at the next boot. */
esp_err_t net_connect(const char *ssid, const char *pass, int timeout_ms);
/* Join a network whose password is known: the app's own, or one the launcher shares. ESP_ERR_NOT_FOUND: neither. */
esp_err_t net_connect_saved(const char *ssid, int timeout_ms);

/* A network can have a fixed address, set in the launcher (docs/shared-settings.md). One sentence when that is not in order: its
 * gateway does not answer, or an automatic address is used instead. "" otherwise. Any task. */
void net_wifi_addr_note(char *out, size_t len);
/* One sentence when the time server has not answered for some minutes: which, and when the clock was last set. "" otherwise. Any task. */
void net_time_note(char *out, size_t len);
/* The names of the networks this app joins by itself, the one it tries first in front; returns their number. */
int net_saved(char (*ssid)[33], int max);
void net_forget(void);
bool net_has_saved(void);

/* Host name for DHCP and mDNS: setting "hostname", default "sentinel-<app id>". */
const char *net_hostname(void);
void net_mdns_start(void);

/* Register the "wifi" command. */
void net_register_cmds(void);

/* A TCP connection whose retransmission timer has fired and backed off (lwIP waits 3, 6, 12 s
 * between tries) resends at once and starts the timer afresh: call it when the peer is heard
 * from again, which shows the path works (after a Wi-Fi outage, say). Does nothing otherwise;
 * returns at once (the work runs in the tcpip thread). net_tcp_kicks() counts the resends. */
void net_tcp_kick(int fd);
uint32_t net_tcp_kicks(void);

/*
 * Extra interfaces: an esp_netif that another component brings (the ESP32-C5's Wi-Fi bridge in
 * sapp_radio, for example), registered by the app so that net_active(), net_ip(),
 * net_active_netif(), mDNS, SNTP and the `netif` command include it. sapp_net knows nothing
 * about the provider: it never joins or leaves networks on it, and only calls status() (but see
 * "Two Wi-Fi radios" below for an extra interface that brings join() and leave()).
 *
 * The netif's route priority ranks it, as it ranks lwIP's default route: USB Ethernet 150, the
 * ESP32-C6's Wi-Fi 100. Below 100 the extra interface carries traffic while Wi-Fi has no network;
 * above, it wins whenever it is up. An extra interface counts as up while its provider says so
 * (net_extra_changed) and it has an IPv4 address. Registering does not park Wi-Fi as Ethernet
 * does: an app may use both at once (sockets bound to one interface).
 *
 *   int id = net_extra_add(&(net_extra_t){.name = "C5 Wi-Fi", .netif = nif, .route_prio = 90});
 *   ... the provider got or lost its address:  net_extra_changed(id, true / false);
 */
#define NET_EXTRA_MAX 2

typedef struct {
    const char *name;           /* short, static: "C5 Wi-Fi" */
    esp_netif_t *netif;
    int route_prio;             /* set on the netif when registered (ESP-IDF 5.5+); 0 keeps the netif's own */
    /* Optional: one line of detail ("5 GHz ch 36, 802.11ax, -52 dBm"). Called from whichever
     * task asks (console, UI): it must be thread-safe and must not block. */
    void (*status)(void *ctx, char *out, size_t len);
    void *ctx;
    /* A second Wi-Fi radio sets join and leave (both, or neither): see "Two Wi-Fi radios". They
     * run on the default event task and must return at once (the provider's own task does the
     * work); join() copies ssid and pass, and returns false when it cannot take the request. */
    bool (*join)(void *ctx, const char *ssid, const char *pass);
    void (*leave)(void *ctx);
    /* Optional, for net_wifi_link(): the association now, false while there is none. channel is
     * the primary (above 14: 5 GHz), bandwidth the station's in MHz, wifi_gen as in
     * net_wifi_link_t. Same rules as status(). */
    bool (*assoc)(void *ctx, uint8_t *channel, uint8_t *bandwidth, uint8_t *wifi_gen, int8_t *rssi);
    /* The radio's word in the settings and on the console ("c5"); NULL: "x". */
    const char *key;
    /* Optional, for net_scan(): scan, wait up to timeout_ms, call add() for each network found;
     * the count, or -1 when the radio cannot scan now. Blocks; called from net_scan()'s task. */
    int (*scan)(void *ctx, void (*add)(void *arg, const char *ssid, int8_t rssi, uint8_t channel, bool secure),
                void *arg, uint32_t timeout_ms);
    /* Optional: the fixed address the interface has to come up with, for the joins from now on; NULL: DHCP. Called before
     * join(). Same rules as status(). Without it this radio always uses DHCP. */
    void (*fixed)(void *ctx, const esp_netif_ip_info_t *ip);
} net_extra_t;

typedef struct {
    const char *name;
    bool up;                    /* provider up and an address */
    char ip[16];                /* "" without an address */
    int route_prio;
    char status[120];           /* from status(), "" without one */
} net_extra_info_t;

/* Register before the provider can come up (sets the route priority and the DHCP host name).
 * Returns the id (0..NET_EXTRA_MAX-1), or -1 when the table is full or x is incomplete. */
int net_extra_add(const net_extra_t *x);
/* The provider's interface came up with an address (true) or went down (false). Any task. */
void net_extra_changed(int id, bool up);
int net_extra_count(void);
bool net_extra_info(int id, net_extra_info_t *out);
int net_active_extra(void);     /* the id when net_active() is NET_IF_EXTRA, else -1 */

/*
 * Two Wi-Fi radios. An extra interface registered with join() and leave() is a second radio for
 * the saved Wi-Fi network (the ESP32-C5's bridge: RADIO_WIFI_NETIF_EXTRA in
 * sapp_radio_wifi_netif.h has the fields). sapp_net then picks which radio carries the network,
 * per network, and fails over between them. The C6 does 2.4 GHz only; the C5 also joins 5 GHz
 * networks and those that steer clients off 2.4 GHz, but its link to the Tab5 is slower (a few
 * Mbit/s on UART), so the C6 is preferred where it works. Only the first such interface counts;
 * with net = eth neither radio is used.
 *
 * The pick, per network (net_wifi_set_pick(), console `wifi radio`):
 *   auto  (default) the C6 alone first, the second radio as well when the C6 reports the network
 *         missing or gives up, or after 15 s without an address. A network that last came up on
 *         the second radio (sapp_net remembers which radio worked, per network), and one being
 *         joined with net_connect(), start on both at once, and the C6 wins if it has an
 *         address within 20 s. The first radio with an address carries the traffic and the
 *         other leaves; one that carries is never dropped for the other, so open connections
 *         last as long as their radio. When it loses the network for 5 s (at once if the C6
 *         reports the network missing), the other joins too, and again the first with an
 *         address carries.
 *   c6    the C6 only, as without a second radio.
 *   c5    (the radio's key) the second radio only.
 * Settings: one per network, key "wr_" + a hash of the SSID, value "<pick> <learned>"; a radio
 * key the app does not have this time is kept as it is.
 *
 * The Wi-Fi calls above then describe the network on whichever radio carries it: net_state(),
 * net_wifi_ip(), net_rssi(); net_active() says NET_IF_WIFI for both, and net_active_netif()
 * gives the carrying radio's netif. net_scan() scans with the C6 and, when the radio has a
 * scan() and the choice is on, with it too (net_ap_t.radios). Register the radio after
 * net_start() or before; it joins the saved network at start like the C6. The choice runs on
 * the default event task, which makes the C6's join calls: give it the stack the apps use
 * (CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=4096, as test_apps/build_all).
 */
typedef enum { NET_RADIO_NONE = 0, NET_RADIO_C6, NET_RADIO_EXTRA } net_radio_t;

/*
 * The C5 without app code (CONFIG_SAPP_NET_C5, menu "Sentinel app networking"). An app built with
 * it, and with sapp_radio and sapp_usbserial in its component dirs, gets the C5 as its second
 * Wi-Fi radio when one is attached: net_start() opens the C5's link (any C5 adapter on USB-A, or
 * the UART wiring with the setting c5_wifi uart; c5_wifi off: never) and registers the bridge
 * (RADIO_WIFI_NETIF_EXTRA). The rule for sharing the C5 is in sapp_radio.h ("Sharing the C5"):
 * the C5 carries Wi-Fi only while it runs Sentinel's radio service with the Wi-Fi mode and the app
 * has not claimed it (radio_init(), radio_set_mode() or radio_on_event()). After a claim the C6
 * carries every network, a network pinned to c5 included, until the app restarts. Apps that use
 * the C5, or a USB serial adapter, for something else leave CONFIG_SAPP_NET_C5 off.
 * net_c5_state() says where the C5 stands, and net_c5_state_text() says it in one line for a
 * Wi-Fi screen (sapp_netui shows it).
 */
typedef enum {
    NET_C5_NONE = 0,    /* not built in (CONFIG_SAPP_NET_C5 off) and no second radio registered */
    NET_C5_OFF,         /* setting c5_wifi off, or net = eth */
    NET_C5_APP,         /* the app uses the C5 for something else */
    NET_C5_ABSENT,      /* no C5 adapter on USB-A (or the UART is not set up) */
    NET_C5_WAIT,        /* a C5 adapter is there and has not answered yet */
    NET_C5_OTHER,       /* it does not answer as the radio service with Wi-Fi: another image */
    NET_C5_READY,       /* the C5 can carry Wi-Fi */
} net_c5_state_t;
net_c5_state_t net_c5_state(void);
const char *net_c5_state_text(net_c5_state_t s);    /* one short sentence */
typedef enum { NET_PICK_AUTO = 0, NET_PICK_C6, NET_PICK_EXTRA } net_pick_t;

/* Which radio carries Wi-Fi now. */
net_radio_t net_wifi_radio(void);
/* "c6", the second radio's key ("c5"), or "-". */
const char *net_wifi_radio_key(net_radio_t r);

/* The pick for a network (NULL: the network in use, else the saved one). Without a setting, auto. */
net_pick_t net_wifi_pick(const char *ssid);
/* Set it; takes effect at once for the network in use. NET_PICK_EXTRA needs a second radio
 * (ESP_ERR_INVALID_STATE); NULL with no saved network: ESP_ERR_NOT_FOUND. When the app runs
 * without its settings (sapp_init() failed to open NVS): ESP_ERR_NVS_INVALID_STATE, and the
 * pick is neither stored nor applied. */
esp_err_t net_wifi_set_pick(const char *ssid, net_pick_t pick);

/* The association of the radio that carries Wi-Fi. */
typedef struct {
    net_radio_t radio;
    const char *name;           /* "ESP32-C6", or the extra interface's name */
    char ssid[33];
    uint8_t channel;            /* primary; above 14: 5 GHz */
    uint8_t bandwidth;          /* the station's, MHz; 0 unknown */
    uint8_t wifi_gen;           /* 802.11 generation: 1 b, 2 a, 3 g, 4 n, 5 ac, 6 ax; 0 unknown */
    int8_t rssi;                /* dBm */
    /* The top PHY rate of the association: one spatial stream, short guard interval, the
     * highest MCS the radio supports; kbit/s, 0 unknown. What reaches the app is less, and on
     * the second radio it is set by its link to the Tab5 (its status() line names the link). */
    uint32_t phy_kbps;
} net_wifi_link_t;
/* False while no radio carries Wi-Fi. May ask the C6 (a few milliseconds); not from an ISR. */
bool net_wifi_link(net_wifi_link_t *out);
const char *net_wifi_band(uint8_t channel);     /* "2.4 GHz", "5 GHz", "?" for 0 */
const char *net_wifi_phy_name(uint8_t wifi_gen);    /* "802.11ax" */

/*
 * The network console: Sentinel's line protocol over TCP (setting con_port). Off by default
 * since v0.21.0 (con_port 0; it was 2323): set con_port, for example to 2323, to turn it on.
 * A connection must send "auth <password>" (the app password) first. It is clear text: the
 * password and every command can be read by anyone who sees the network traffic, so turn it
 * on only on a network you trust. Wrong passwords count toward the device-wide lockout
 * (sapp_auth.h) and each one makes that connection wait a second.
 */
void netcon_start(void);

#ifdef __cplusplus
}
#endif
