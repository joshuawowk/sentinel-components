/* Between net.c (Wi-Fi, interface choice) and eth_usb.c (USB Ethernet). */
#pragma once
#include <stdbool.h>
#include "esp_netif.h"

/* eth_usb.c: Ethernet got an address (true) or lost its link or adapter (false). Posts an
 * event; net.c acts on it on the event task, in line with the Wi-Fi events. False if the
 * event could not be posted (queue full): the caller tries again later. */
bool net_post_eth(bool up);

/* net.c: mDNS has just started; eth_usb.c registers and announces its interface if it already
 * has an address (mdns_register_netif fails before mdns_init). */
void net_eth_mdns_ready(void);

/* wtrace.c: the Wi-Fi data path trace (CONFIG_SAPP_NET_TRACE; does nothing without it). */
void net_trace_init(void);

/* net_extra.c: the registered extra interfaces (sapp_net.h). */
/* The id of the up extra interface with the highest route priority above above_prio, or -1;
 * its address into ip (may be NULL). */
int net_extra_best(int above_prio, char ip[16]);
esp_netif_t *net_extra_netif(int id);   /* NULL for an id not registered */
/* On the event task: register an extra interface with mDNS and announce it (up), or withdraw it.
 * Only after mDNS started; net_extra_mdns_ready() catches up the ones already up. */
void net_extra_mdns(int id, bool up);
void net_extra_mdns_ready(void);
/* net.c: an extra interface changed; net.c acts on the event task (SNTP, mDNS). */
bool net_post_extra(int id, bool up);
