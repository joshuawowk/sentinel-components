/*
 * sapp_radio, Wi-Fi mode: the C5's Wi-Fi as a network interface of the Tab5. In bridge mode
 * (SRP_WIFI_CONN_BRIDGE) the C5 has no IP stack of its own: it joins the network (2.4 or 5 GHz,
 * Wi-Fi 6) and passes Ethernet frames between it and this esp_netif, so the Tab5's own lwIP
 * talks through it with DHCP, sockets, TLS and mDNS as on any interface. Throughput is what the
 * C5 link carries: a few Mbit/s.
 *
 *   radio_wifi_netif_start(&(radio_wifi_netif_cfg_t){.on_change = changed});   // after radio_init()
 *   int id = net_extra_add(&(net_extra_t){.name = "C5 Wi-Fi", .netif = radio_wifi_netif(),
 *                                         .status = radio_wifi_netif_status});   // sapp_net, optional
 *   ... changed(ctx, up) calls net_extra_changed(id, up)
 *   radio_set_mode(SRP_MODE_WIFI);
 *   radio_wifi_connect(&req);                 // req.flags with SRP_WIFI_CONN_BRIDGE
 *
 * The interface follows the C5: it comes up when a STATE event says "connected, bridge" (with the
 * C5's station MAC, which the network knows as this interface's MAC), starts DHCP, and goes down
 * on any other state, when the C5 leaves Wi-Fi mode or restarts, or when the link to it drops
 * (checked every few seconds while up). radio_wifi_handle_event() feeds it before the app's own
 * state and data callbacks, which still fire as before.
 *
 * Threads: frames from lwIP go into a PSRAM ring (a full ring drops the frame: TCP resends) and a
 * task sends them to the C5, so lwIP's thread never waits on the radio link. Received frames are
 * handed to lwIP from the link task without waiting. It never makes app-visible radio calls other
 * than radio_wifi_send() and radio_wifi_state(), and, once radio_wifi_netif_join() was called,
 * radio_set_mode(), radio_wifi_connect() and radio_wifi_disconnect().
 *
 * sapp_net's second Wi-Fi radio (sapp_net.h, "Two Wi-Fi radios"): sapp_net joins the saved network
 * on the C5 and leaves it, as it picks the radio and fails over. The app registers the interface
 * with join() and leave(); everything else follows. sapp_radio does not depend on sapp_net: the
 * app has both headers.
 *
 *   static int s_c5 = -1;
 *   static void c5_changed(void *ctx, bool up) { net_extra_changed(s_c5, up); }
 *   ...
 *   net_start();
 *   radio_init(NULL);
 *   radio_wifi_netif_start(&(radio_wifi_netif_cfg_t){.on_change = c5_changed});
 *   s_c5 = net_extra_add(&(net_extra_t){RADIO_WIFI_NETIF_EXTRA});
 *   net_extra_changed(s_c5, radio_wifi_netif_up());     // an address it got in between
 *
 * The app's radio_on_event callback still calls radio_wifi_handle_event(), and the C5 is then
 * sapp_net's while a network is wanted: the app does not set another mode on it.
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
    int route_prio;             /* 0: 90, below the Tab5's own Wi-Fi (100) */
    const char *hostname;       /* DHCP host name; NULL keeps esp_netif's (net_extra_add sets one) */
    /* Up with an IPv4 address (true) or down (false). Runs on the event task or the interface's
     * own task: keep it short, and make no radio calls from it. */
    void (*on_change)(void *ctx, bool up);
    void *ctx;
} radio_wifi_netif_cfg_t;

typedef struct {
    bool up;                    /* has an IPv4 address */
    bool linked;                /* the C5 reports connected in bridge mode */
    uint32_t tx_frames, tx_drops, tx_errors;    /* drops: ring full; errors: the C5 refused or no link */
    uint32_t rx_frames, rx_drops;               /* drops: no memory, or lwIP refused */
} radio_wifi_netif_stats_t;

/* Create the interface and its sender task (once; later calls return ESP_OK). cfg NULL: defaults. */
esp_err_t radio_wifi_netif_start(const radio_wifi_netif_cfg_t *cfg);
esp_netif_t *radio_wifi_netif(void);    /* NULL before radio_wifi_netif_start() */
bool radio_wifi_netif_up(void);
void radio_wifi_netif_ip(char out[16]); /* "" without an address */
void radio_wifi_netif_get_stats(radio_wifi_netif_stats_t *out);
/* One line about the bridged network: "MyNet 5 GHz ch 36, 802.11ax 20 MHz, -52 dBm, link UART
 * 2000 kbit/s". Thread-safe; the shape of sapp_net's net_extra_t.status, so it can be passed there
 * with ctx NULL. */
void radio_wifi_netif_status(void *ctx, char *out, size_t len);

/* Join ssid in bridge mode (sets the C5's Wi-Fi mode first), and keep it joined: again after the
 * C5 restarted or another mode was set. Returns at once (the interface's task does it); false
 * before radio_wifi_netif_start(), or for an SSID of 0 or over 32 bytes or a password that is not
 * empty or 8 to 64 characters. The shape of net_extra_t.join. */
bool radio_wifi_netif_join(void *ctx, const char *ssid, const char *pass);
/* Leave the network and stop keeping it. Returns at once. The shape of net_extra_t.leave. */
void radio_wifi_netif_fixed(void *ctx, const esp_netif_ip_info_t *ip);     /* net_extra_t.fixed */
void radio_wifi_netif_leave(void *ctx);
/* The bridged association: primary channel, the station's width in MHz, the 802.11 generation (1 b,
 * 2 a, 3 g, 4 n, 5 ac, 6 ax) and RSSI from the C5's latest state. False while not bridged.
 * Thread-safe. The shape of net_extra_t.assoc. */
bool radio_wifi_netif_assoc(void *ctx, uint8_t *channel, uint8_t *bandwidth, uint8_t *wifi_gen, int8_t *rssi);

/* Scan with the C5, both bands, for sapp_net's network list: sets the C5's Wi-Fi mode if needed,
 * waits up to timeout_ms for the scan, then calls add() once per network found (hidden ones left
 * out; secure: not open). Returns the count, or -1 when the C5 cannot scan now: no C5, not the
 * radio service with Wi-Fi, joining a network, or the app claimed it (on a link sapp_net opened).
 * Blocks: not from the event task. About 3 KB of stack. The shape of net_extra_t.scan. */
typedef void (*radio_wifi_netif_add_t)(void *arg, const char *ssid, int8_t rssi, uint8_t channel, bool secure);
int radio_wifi_netif_scan(void *ctx, radio_wifi_netif_add_t add, void *arg, uint32_t timeout_ms);

/* net_extra_t's fields for sapp_net's second Wi-Fi radio (after radio_wifi_netif_start()). */
#define RADIO_WIFI_NETIF_EXTRA                                                                          \
    .name = "C5 Wi-Fi", .key = "c5", .netif = radio_wifi_netif(), .status = radio_wifi_netif_status,   \
    .join = radio_wifi_netif_join, .leave = radio_wifi_netif_leave, .assoc = radio_wifi_netif_assoc,   \
    .scan = radio_wifi_netif_scan, .fixed = radio_wifi_netif_fixed

#ifdef __cplusplus
}
#endif
