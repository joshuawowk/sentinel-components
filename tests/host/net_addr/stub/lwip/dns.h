#pragma once
#include "lwip/netif.h"
typedef struct { uint32_t addr; } ip_addr_t;
const ip_addr_t *dns_getserver(uint8_t i);
void dns_setserver(uint8_t i, const ip_addr_t *a);
