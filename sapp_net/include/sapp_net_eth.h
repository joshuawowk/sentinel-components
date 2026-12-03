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
#include <stdint.h>
#include "esp_err.h"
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

#ifdef __cplusplus
}
#endif
