/*
 * Wired Ethernet through a USB adapter on the Tab5's USB-A port (directly or behind a USB
 * hub): CDC-ECM and CDC-NCM adapters. The app owns the USB host library (it installs it,
 * with net_eth_enum_filter as its enumeration filter, and runs its event task); this is one
 * more client of it, so a capture dongle and an adapter can share a hub.
 *
 * Adapters whose first configuration is the chip vendor's own protocol (Realtek RTL8152 /
 * RTL8153 / RTL8156 and others) usually have a second, standard configuration. The first
 * time such an adapter is seen, its configurations are read, the standard one is remembered
 * (setting eth_cfgs) and USB-A is re-enumerated once; from then on the enumeration filter
 * picks it. Adapters with no standard configuration at all (ASIX AX88179, AX88772) are not
 * supported.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"
#include "usb/usb_types_ch9.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NET_ETH_NONE = 0,   /* no adapter */
    NET_ETH_NO_LINK,    /* adapter attached, no cable or no link partner */
    NET_ETH_DHCP,       /* link up, waiting for an address */
    NET_ETH_UP,         /* has an address */
} net_eth_state_t;

/* Before usb_host_install(): loads the remembered adapter configurations. */
void net_eth_init(void);
/* The enumeration filter for usb_host_config_t.enum_filter_cb (needs
 * CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK). Enumerates every device; picks the
 * remembered configuration for adapters that need one. */
bool net_eth_enum_filter(const usb_device_desc_t *dev_desc, uint8_t *bConfigurationValue);
/* After usb_host_install(): registers the USB client and its tasks. */
esp_err_t net_eth_start(void);

net_eth_state_t net_eth_state(void);
void net_eth_ip(char out[16]);
/* "0bda:8153 ECM USB 10/100/1000 LAN" while an adapter is attached, "" otherwise. */
const char *net_eth_name(void);
/* Link speed the adapter reported in Mbit/s, 0 if unknown. */
int net_eth_mbps(void);

/* Register the "eth" console command. */
void net_eth_register_cmds(void);

/*
 * Raw frames, for diagnostic apps (LLDP/CDP listeners, a DHCP server scan, ARP probes) that
 * need frames lwIP drops or never sends.
 *
 * The hook sees every frame the adapter delivers (14..1600 bytes, as received: destination
 * MAC first, no FCS) before lwIP does; lwIP still gets every frame. It runs in the USB
 * client task, once per frame: copy what you need and return, never block or call lwIP.
 * The adapter's filter passes directed, broadcast and all multicast frames (promiscuous when
 * it has no MAC address of its own). NULL removes the hook; after net_eth_set_rx_hook(NULL,
 * NULL) returns, the old hook may still be running for at most the current frame.
 */
typedef void (*net_eth_rx_hook_t)(const uint8_t *frame, size_t len, void *ctx);
void net_eth_set_rx_hook(net_eth_rx_hook_t hook, void *ctx);

/* Send one whole Ethernet frame (destination MAC first, no FCS; 14..1514 bytes) as given,
 * beside lwIP's traffic. The frame is copied. ESP_ERR_INVALID_STATE without an adapter or a
 * link, ESP_ERR_INVALID_SIZE for a bad length, ESP_FAIL when every transfer is busy (try
 * again later). Any task except the USB client task. */
esp_err_t net_eth_send_raw(const uint8_t *frame, size_t len);

/* The adapter's esp_netif (created the first time an adapter comes up; NULL before). Use it
 * to read the address, gateway and DNS, or to bind sockets to Ethernet. */
esp_netif_t *net_eth_netif(void);
/* The MAC address in use (the adapter's own, or a made-up one when it has none); all zero
 * before the first adapter came up. */
void net_eth_mac(uint8_t mac[6]);

typedef struct {
    uint32_t rx_frames;     /* delivered to lwIP */
    uint32_t tx_frames;
    uint32_t tx_drops;      /* every transfer busy, no link, or the adapter refused */
    uint32_t rx_bad;        /* too short or long, malformed NCM block, no memory */
    uint32_t recoveries;    /* halted endpoints cleared */
    uint32_t link_changes;  /* link up/down transitions since start; an adapter unplugged with its link up is one */
    int64_t link_changed_us;    /* esp_timer_get_time() at the last of them; 0 before the first */
    bool link_assumed;      /* up only because this adapter never reported a link state: a pulled cable goes unseen */
    /* Why there is no adapter (NET_ETH_NONE) although one is plugged in: */
    bool adapter_taken;     /* another USB driver of the app has its interfaces; after a few tries only a replug helps */
    bool needs_restart;     /* a transfer got stuck: USB Ethernet is off until the app starts again */
} net_eth_counters_t;
void net_eth_counters(net_eth_counters_t *out);

#ifdef __cplusplus
}
#endif
