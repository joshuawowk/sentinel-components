/*
 * WireGuard client: one tunnel from the app to one WireGuard peer, for reaching a lab network
 * without Tailscale. It runs on lwIP next to Wi-Fi or USB Ethernet, whichever is active, and
 * follows a switch between them.
 *
 * Traffic for the peer's allowed IPs goes through the tunnel; everything else, and the local
 * network itself, goes the usual way. With 0.0.0.0/0 allowed, everything except the local
 * network goes through the tunnel. Once the tunnel is set up its routes stay while the peer
 * does not answer, so lab traffic does not fall back to the normal route; before that (while
 * waiting for the clock or the endpoint's address) it goes the usual way. IPv4 only; host
 * names resolve through the local network's DNS (a DNS line in the configuration is not used).
 * The peer's own name is always looked up outside the tunnel.
 *
 * Set up, either:
 *  - a wg-quick file: `wg import [FILE]` (default /sdcard/sentinel/wg0.conf). The settings are
 *    saved, and the file is renamed to FILE.done with its keys blanked; or
 *  - `wg genkey` (the Tab5 makes its key pair and shows the public key to give the peer), then
 *    the settings below with `cfg`, then `wg on`.
 *
 * Settings: wg (1 = on at start), wg_priv_key (secret), wg_psk_key (secret, optional),
 * wg_peer (the peer's public key), wg_addr (10.8.0.2/24), wg_endpoint (host:port),
 * wg_allowed (10.8.0.0/24,192.168.10.0/24; default the wg_addr subnet), wg_keepalive
 * (seconds, default 25, 0 = off).
 * Console: wg [on | off | genkey | pubkey | import [FILE] | ping IP [COUNT]].
 *
 * The handshake carries the time, and a peer refuses one older than the last it saw: the
 * tunnel waits until the clock is set (SNTP or the RTC).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WG_DEFAULT_CONF "/sdcard/sentinel/wg0.conf"

/* After net_start(): registers the console command "wg" and starts the tunnel if the setting
 * "wg" is 1. */
void wg_init(void);

/* Turn the tunnel on (re-reading the settings) or off, and remember it in the setting "wg". */
esp_err_t wg_set_on(bool on);
bool wg_is_on(void);

/* Read a wg-quick file into the settings; on success the file becomes FILE.done with its keys
 * overwritten, and a running tunnel restarts with the new settings. err gets the reason on failure.
 * With ESP_OK, err is "" or says that the keys could not be overwritten (a read-only file): tell the
 * owner. A flash card may keep old copies of what was overwritten. */
esp_err_t wg_import(const char *path, char *err, size_t errcap);

/* A new key pair for this Tab5 (the private key goes into wg_priv_key); out gets the public key. */
esp_err_t wg_genkey(char out[45]);
/* This Tab5's public key, "" without a private key. */
void wg_pubkey(char out[45]);

typedef enum {
    WG_OFF = 0,
    WG_NOT_SET_UP,      /* a setting is missing or wrong: see error */
    WG_WAIT_NET,        /* no network address yet */
    WG_WAIT_CLOCK,      /* the clock is not set yet */
    WG_RESOLVING,       /* looking up the endpoint */
    WG_CONNECTING,      /* handshakes sent, no answer yet */
    WG_UP,              /* keys agreed with the peer */
} wg_state_t;

typedef struct {
    bool on;
    wg_state_t state;
    char addr[20];          /* "10.8.0.2/24" */
    char endpoint[72];      /* as set: "vpn.example.net:51820" */
    char peer_ip[22];       /* where the peer was last heard from: "203.0.113.5:51820" */
    int32_t handshake_s;    /* seconds since the last handshake, -1 for none */
    int32_t rx_s;           /* seconds since the last packet from the peer, -1 for none */
    uint32_t handshakes;    /* handshakes completed since the tunnel was set up */
    uint8_t routes;
    uint32_t key_gen;       /* changes when the private key does */
    char error[80];
} wg_status_t;

void wg_status(wg_status_t *out);
const char *wg_state_name(wg_state_t s);    /* "off", "not-set-up", ... */

/*
 * For an app's settings page: "VPN (WireGuard)" with an on/off switch, the tunnel's state, this
 * Tab5's public key, and a button to import /sdcard/sentinel/wg0.conf when the file is there.
 * Full width, as tall as its content; text colour and font come from the parent. On the UI task
 * or with gfx_lock() held.
 */
lv_obj_t *wg_panel_create(lv_obj_t *parent);

#ifdef __cplusplus
}
#endif
