#pragma once
#include "lwip/netif.h"
struct eth_addr { uint8_t addr[6]; };
long etharp_find_addr(struct netif *n, const ip4_addr_t *ip, struct eth_addr **eth, const ip4_addr_t **found);
signed char etharp_request(struct netif *n, const ip4_addr_t *ip);
