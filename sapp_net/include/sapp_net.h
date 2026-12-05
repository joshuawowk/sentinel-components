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
    int8_t rssi;
    uint8_t channel;
    bool secure;
    bool known;
} net_ap_t;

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
/* Disconnect and stop Wi-Fi before Sentinel restarts into a firmware. */
void net_stop_for_launch(void);
net_state_t net_state(void);
/* The link to the co-processor broke; only a restart brings Wi-Fi back. */
bool net_failed(void);
const char *net_ssid(void);             /* network being joined / joined */
/* The address of the active interface (Ethernet or Wi-Fi), "" when there is none. */
void net_ip(char out[16]);
void net_wifi_ip(char out[16]);         /* Wi-Fi's own address */
int net_rssi(void);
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
void net_c6_version(char *out, size_t len);
/* The C6's esp_hosted major.minor differs from the one this host was built for. False while unknown. */
bool net_c6_mismatch(void);
/* "c6 2.12.16 (host expects 2.12)", with " mismatch" appended when they differ. */
void net_c6_summary(char *out, size_t len);
/* "2.12": the version the host's esp_hosted component was built to talk to. */
void net_c6_expected(char *out, size_t len);

/* Blocking. Returns the number of networks found, strongest first. */
int net_scan(net_ap_t *out, int max);
/* Blocking. On success the credentials are saved and used at the next boot. */
esp_err_t net_connect(const char *ssid, const char *pass, int timeout_ms);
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
 * about the provider: it never joins or leaves networks on it, and only calls status().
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
} net_extra_t;

typedef struct {
    const char *name;
    bool up;                    /* provider up and an address */
    char ip[16];                /* "" without an address */
    int route_prio;
    char status[72];            /* from status(), "" without one */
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
