/* Between net.c (Wi-Fi, interface choice) and eth_usb.c (USB Ethernet). */
#pragma once
#include <stdbool.h>
#include "esp_netif.h"
#include "sapp_net.h"
#include "net_c5_rule.h"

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
/* The id of the up extra interface with the highest route priority above above_prio, leaving out
 * skip (-1: none), or -1; its address into ip (may be NULL). */
int net_extra_best(int above_prio, int skip, char ip[16]);
esp_netif_t *net_extra_netif(int id);   /* NULL for an id not registered */
const net_extra_t *net_extra_get(int id);       /* NULL for an id not registered */
bool net_extra_live(int id, char ip[16]);       /* up (provider and address); ip may be NULL */
void net_extra_addr(int id, char ip[16]);       /* its address while up, else "" */
/* On the event task: register an extra interface with mDNS and announce it (up), or withdraw it.
 * Only after mDNS started; net_extra_mdns_ready() catches up the ones already up. */
void net_extra_mdns(int id, bool up);
void net_extra_mdns_ready(void);
/* net.c: an extra interface changed; net.c acts on the event task (SNTP, mDNS). */
bool net_post_extra(int id, bool up);
/* net.c: an extra interface with join() and leave() was registered: a second Wi-Fi radio. */
void net_wifi_radio_added(int id);
/* net.c: the C6 has an address (for cmds_net.c, which asks the C6 about its access point). */
bool net_c6_connected(void);
/* net.c: the app claimed the C5 that net_c5.c registered (sapp_radio.h, "Sharing the C5"): the
 * radio choice stops using the second radio for the rest of the run. Any task. */
void net_wifi_radio_gone(void);
/* net.c: a second Wi-Fi radio is registered (or about to be adopted). */
bool net_wifi_radio_registered(void);
/* net_c5.c (CONFIG_SAPP_NET_C5): open the C5 and register it as the second radio; from net_start(). */
void net_c5_start(bool eth_only);
/* net_c5.c: whether something has looked for a C5 long enough to say that there is none: net_start(), or the app
 * itself. */
net_c5_look_t net_c5_look(void);
