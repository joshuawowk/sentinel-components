/* Between net.c (Wi-Fi, interface choice) and eth_usb.c (USB Ethernet). */
#pragma once
#include <stdbool.h>

/* eth_usb.c: Ethernet got an address (true) or lost its link or adapter (false). Posts an
 * event; net.c acts on it on the event task, in line with the Wi-Fi events. False if the
 * event could not be posted (queue full): the caller tries again later. */
bool net_post_eth(bool up);

/* net.c: mDNS has just started; eth_usb.c registers and announces its interface if it already
 * has an address (mdns_register_netif fails before mdns_init). */
void net_eth_mdns_ready(void);

/* wtrace.c: the Wi-Fi data path trace (CONFIG_SAPP_NET_TRACE; does nothing without it). */
void net_trace_init(void);
