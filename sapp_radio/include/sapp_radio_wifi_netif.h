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
 * than radio_wifi_send() and radio_wifi_state().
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
/* One line about the bridged network: "MyNet 5 GHz ch 36, 802.11ax, -52 dBm". Thread-safe; the
 * shape of sapp_net's net_extra_t.status, so it can be passed there with ctx NULL. */
void radio_wifi_netif_status(void *ctx, char *out, size_t len);

#ifdef __cplusplus
}
#endif
