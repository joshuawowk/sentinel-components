/*
 * One Wi-Fi interface's fixed address (sn_ipv4.h, docs/shared-settings.md). The launcher compiles net_addr.c too.
 * Everything runs on the default event task. In front of it, the interface is an ordinary one with DHCP.
 */
#pragma once
#include <stdbool.h>
#include "esp_netif.h"
#include "sn_ipv4.h"

typedef struct {
    esp_netif_t *netif;     /* NULL: no fixed address now */
    sn_ip4_t ip;
    sn_addr_watch_t w;
} net_addr_t;

/* On WIFI_EVENT_STA_CONNECTED, after ESP-IDF's handler has started DHCP: this address instead, and watch over it. Not earlier: an
 * interface that is up reports it at once, which would count for the network before. ip with bits 0: nothing to do.
 * keep: it stays also when the gateway does not answer. */
void net_addr_up(net_addr_t *a, esp_netif_t *netif, const sn_ip4_t *ip, bool keep);
/* The same when the interface came up with the address already: its DNS servers, and the watch. */
void net_addr_watch(net_addr_t *a, esp_netif_t *netif, const sn_ip4_t *ip, bool keep);
/* After the network is gone: DHCP for the next one. The DNS servers of another interface that carries the traffic stay. */
void net_addr_down(net_addr_t *a);
/* Every few seconds while a->netif is set. It has done what it returns. */
sn_addr_act_t net_addr_tick(net_addr_t *a);
/* One sentence about an address that is not in order, "" otherwise. */
void net_addr_note(const net_addr_t *a, char *out, size_t len);
/* As ESP-IDF writes it, for a radio that sets it itself. */
void net_addr_info(const sn_ip4_t *ip, esp_netif_ip_info_t *out);
