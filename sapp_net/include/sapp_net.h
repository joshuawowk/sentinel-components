/* Wi-Fi through the Tab5's ESP32-C6 co-processor. */
/*
 * Wi-Fi through the Tab5's ESP32-C6 (esp_hosted over SDIO), adapted from Sentinel
 * Bootloader's net.c. Credentials are the settings wifi_ssid / wifi_pass.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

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
/* Disconnect and stop Wi-Fi before the launcher restarts into a firmware. */
void net_stop_for_launch(void);
net_state_t net_state(void);
/* The link to the co-processor broke; only a restart brings Wi-Fi back. */
bool net_failed(void);
const char *net_ssid(void);             /* network being joined / joined */
void net_ip(char out[16]);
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

/*
 * The network console: Sentinel's line protocol over TCP (setting con_port, default 2323,
 * 0 = off). A connection must send "auth <password>" (the app password) first.
 */
void netcon_start(void);
