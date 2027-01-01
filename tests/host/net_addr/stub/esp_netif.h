/* Stand-in for test_net_addr.c: interfaces with what ESP-IDF 6.1.1's esp_netif does to them. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_IPADDR_TYPE_V4 0
typedef struct { uint32_t addr; } ip4_addr_t;
typedef struct esp_netif_obj { uint32_t ip, gw; bool dhcp, refuse; } esp_netif_t;
typedef struct { ip4_addr_t ip, netmask, gw; } esp_netif_ip_info_t;
typedef struct { struct { struct { ip4_addr_t ip4; } u_addr; int type; } ip; } esp_netif_dns_info_t;
typedef enum { ESP_NETIF_DNS_MAIN, ESP_NETIF_DNS_BACKUP } esp_netif_dns_type_t;
static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return "error"; }
static inline uint32_t lwip_htonl(uint32_t a) { return __builtin_bswap32(a); }
esp_err_t esp_netif_set_dns_info(esp_netif_t *n, esp_netif_dns_type_t t, esp_netif_dns_info_t *d);
esp_err_t esp_netif_set_ip_info(esp_netif_t *n, const esp_netif_ip_info_t *i);
esp_err_t esp_netif_get_ip_info(esp_netif_t *n, esp_netif_ip_info_t *i);
esp_err_t esp_netif_dhcpc_start(esp_netif_t *n);
esp_err_t esp_netif_dhcpc_stop(esp_netif_t *n);
esp_netif_t *esp_netif_get_default_netif(void);
esp_err_t esp_netif_tcpip_exec(esp_err_t (*fn)(void *), void *ctx);
