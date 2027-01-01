/* A fixed address on an esp_netif, and the way back to DHCP when it is wrong (net_addr.h). */
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_timer.h"
#include "lwip/dns.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "net_addr.h"

static const char *TAG = "net-addr";

static int64_t ms(void) { return esp_timer_get_time() / 1000; }

static void dns(esp_netif_t *n, esp_netif_dns_type_t which, uint32_t a)
{
    esp_netif_dns_info_t d = {.ip.type = ESP_IPADDR_TYPE_V4, .ip.u_addr.ip4.addr = lwip_htonl(a)};
    esp_netif_set_dns_info(n, which, &d);
}

static void dns_servers(esp_netif_t *n, const sn_ip4_t *ip)
{
    dns(n, ESP_NETIF_DNS_MAIN, ip->dns[0] ? ip->dns[0] : ip->gw);
    if (ip->dns[1]) {
        dns(n, ESP_NETIF_DNS_BACKUP, ip->dns[1]);
    }
}

void net_addr_info(const sn_ip4_t *ip, esp_netif_ip_info_t *out)
{
    *out = (esp_netif_ip_info_t){
        .ip.addr = lwip_htonl(ip->addr),
        .gw.addr = lwip_htonl(ip->gw),
        .netmask.addr = lwip_htonl(0xFFFFFFFFu << (32 - ip->bits)),
    };
}

/* On lwIP's task. ESP-IDF forgets the DNS servers of all interfaces when it starts one's DHCP client. */
static esp_err_t dhcp_on(void *ctx)
{
    esp_netif_t *n = ctx, *def = esp_netif_get_default_netif();
    ip_addr_t was[2];
    for (int i = 0; i < 2; i++) {
        was[i] = *dns_getserver((u8_t)i);
    }
    esp_err_t e = esp_netif_dhcpc_start(n);
    for (int i = 0; def && def != n && i < 2; i++) {
        dns_setserver((u8_t)i, &was[i]);
    }
    return e;
}

static void set_fixed(esp_netif_t *n, const sn_ip4_t *ip)
{
    esp_netif_ip_info_t i;
    net_addr_info(ip, &i);
    esp_netif_dhcpc_stop(n);            /* an error says that it is off already */
    esp_err_t e = esp_netif_set_ip_info(n, &i);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "the fixed address was not set: %s", esp_err_to_name(e));
        esp_netif_tcpip_exec(dhcp_on, n);
        return;
    }
    dns_servers(n, ip);
}

static bool begin(net_addr_t *a, esp_netif_t *netif, const sn_ip4_t *ip, bool keep)
{
    a->netif = netif && ip && ip->bits ? netif : NULL;
    if (a->netif) {
        char t[SN_IP4_TEXT_LEN];
        ESP_LOGI(TAG, "fixed address %s", sn_ip4_format(ip, t));
        a->ip = *ip;
        sn_addr_start(&a->w, ms(), keep);
    }
    return a->netif != NULL;
}

void net_addr_up(net_addr_t *a, esp_netif_t *netif, const sn_ip4_t *ip, bool keep)
{
    if (begin(a, netif, ip, keep)) {
        set_fixed(netif, ip);
    }
}

void net_addr_watch(net_addr_t *a, esp_netif_t *netif, const sn_ip4_t *ip, bool keep)
{
    if (begin(a, netif, ip, keep)) {
        dns_servers(netif, ip);
    }
}

void net_addr_down(net_addr_t *a)
{
    if (a->netif) {
        esp_netif_tcpip_exec(dhcp_on, a->netif);
        a->netif = NULL;
        a->w = (sn_addr_watch_t){0};
    }
}

/* On lwIP's task: whether the gateway's hardware address is known, and the question for the next time. */
static esp_err_t ask_gateway(void *ctx)
{
    const net_addr_t *a = ctx;
    struct netif *n = esp_netif_get_netif_impl(a->netif);
    ip4_addr_t gw = {.addr = lwip_htonl(a->ip.gw)};
    struct eth_addr *eth;
    const ip4_addr_t *found;
    if (!n || etharp_find_addr(n, &gw, &eth, &found) >= 0) {
        return n ? ESP_OK : ESP_FAIL;
    }
    etharp_request(n, &gw);
    return ESP_ERR_NOT_FOUND;
}

sn_addr_act_t net_addr_tick(net_addr_t *a)
{
    if (!a->netif) {
        return SN_ADDR_NONE;
    }
    bool gw = false, lease = false;
    if (a->w.phase == SN_ADDR_CHECKING || a->w.phase == SN_ADDR_NO_GATEWAY || a->w.phase == SN_ADDR_ALONE) {
        gw = esp_netif_tcpip_exec(ask_gateway, a) == ESP_OK;
    } else if (a->w.phase == SN_ADDR_TRYING_AUTO) {
        esp_netif_ip_info_t i;
        lease = esp_netif_get_ip_info(a->netif, &i) == ESP_OK && i.ip.addr;
    }
    sn_addr_act_t act = sn_addr_step(&a->w, ms(), gw, lease);
    char g[16];
    switch (act) {
    case SN_ADDR_NOTICE:
        ESP_LOGW(TAG, "the gateway %s does not answer: the fixed address may be wrong", sn_ip4_dotted(a->ip.gw, g));
        break;
    case SN_ADDR_GO_AUTO:
        ESP_LOGW(TAG, "no gateway: an automatic address for this connection");
        esp_netif_tcpip_exec(dhcp_on, a->netif);
        break;
    case SN_ADDR_GO_FIXED:
        ESP_LOGW(TAG, "no DHCP server either: back to the fixed address");
        set_fixed(a->netif, &a->ip);
        break;
    default:
        break;
    }
    return act;
}

void net_addr_note(const net_addr_t *a, char *out, size_t len)
{
    char g[16];
    sn_addr_phase_t p = a->netif ? a->w.phase : SN_ADDR_OFF;
    sn_ip4_dotted(a->ip.gw, g);
    out[0] = 0;
    if (p == SN_ADDR_NO_GATEWAY || p == SN_ADDR_ALONE) {
        snprintf(out, len, "The gateway %s does not answer. The fixed address may be wrong.", g);
    } else if (p == SN_ADDR_TRYING_AUTO || p == SN_ADDR_AUTO) {
        snprintf(out, len, "The gateway %s did not answer: automatic address until the next connection.", g);
    }
}
