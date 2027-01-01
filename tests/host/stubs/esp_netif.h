/* Host-test stand-in: only the handle type that sapp_net.h names. */
#pragma once
typedef struct esp_netif_obj esp_netif_t;
typedef struct { struct { unsigned addr; } ip, netmask, gw; } esp_netif_ip_info_t;
