/* The fixed address on an interface (sapp_net/net_addr.c, included) over a model of ESP-IDF's interfaces: whose DNS servers stay, and
 * what becomes of an address whose gateway is silent. */
#include <string.h>
#include "../../sapp_net/net_addr.c"
#include "t.h"

static esp_netif_t s_wifi, s_eth, *s_def;
static ip_addr_t s_dns[3];
static bool s_gw_here;
static int s_asked;
static int64_t s_now = 1000;
static struct netif s_impl;

int64_t esp_timer_get_time(void) { return s_now * 1000; }
esp_netif_t *esp_netif_get_default_netif(void) { return s_def; }
esp_err_t esp_netif_tcpip_exec(esp_err_t (*fn)(void *), void *ctx) { return fn(ctx); }
void *esp_netif_get_netif_impl(esp_netif_t *n) { (void)n; return &s_impl; }
const ip_addr_t *dns_getserver(uint8_t i) { return &s_dns[i]; }
void dns_setserver(uint8_t i, const ip_addr_t *a) { s_dns[i].addr = a ? a->addr : 0; }
esp_err_t esp_netif_set_dns_info(esp_netif_t *n, esp_netif_dns_type_t t, esp_netif_dns_info_t *d)
{
    (void)n;                                /* one list for all interfaces */
    s_dns[t].addr = d->ip.u_addr.ip4.addr;
    return ESP_OK;
}
esp_err_t esp_netif_set_ip_info(esp_netif_t *n, const esp_netif_ip_info_t *i)
{
    if (n->dhcp || n->refuse) {
        return ESP_FAIL;
    }
    n->ip = i->ip.addr;
    n->gw = i->gw.addr;
    return ESP_OK;
}
esp_err_t esp_netif_get_ip_info(esp_netif_t *n, esp_netif_ip_info_t *i) { i->ip.addr = n->ip; return ESP_OK; }
esp_err_t esp_netif_dhcpc_start(esp_netif_t *n)
{
    if (n->dhcp) {
        return ESP_FAIL;                    /* on already */
    }
    n->dhcp = true;
    n->ip = n->gw = 0;
    s_dns[0].addr = s_dns[1].addr = 0;      /* dns_clear_servers(true): everybody's, all but the last */
    return ESP_OK;
}
esp_err_t esp_netif_dhcpc_stop(esp_netif_t *n) { n->dhcp = false; return ESP_OK; }
long etharp_find_addr(struct netif *n, const ip4_addr_t *ip, struct eth_addr **eth, const ip4_addr_t **found)
{
    (void)n, (void)ip, (void)eth, (void)found;
    return s_gw_here ? 0 : -1;
}
signed char etharp_request(struct netif *n, const ip4_addr_t *ip) { (void)n; (void)ip; s_asked++; return 0; }

static void fresh(net_addr_t *a, const sn_ip4_t *ip, bool keep)
{
    s_wifi = (esp_netif_t){.dhcp = true};
    s_eth = (esp_netif_t){.dhcp = true, .ip = 5};
    s_def = &s_wifi;
    s_gw_here = false;
    s_dns[0].addr = s_dns[1].addr = 0;
    s_dns[2].addr = 77;
    *a = (net_addr_t){0};
    net_addr_up(a, &s_wifi, ip, keep);
}

static sn_addr_act_t pass(net_addr_t *a, int s)
{
    sn_addr_act_t last = SN_ADDR_NONE;
    for (; s > 0; s -= 5) {
        s_now += 5000;
        sn_addr_act_t x = net_addr_tick(a);
        last = x ? x : last;
    }
    return last;
}

int main(void)
{
    sn_ip4_t ip;
    net_addr_t a;
    char note[112];
    CHECK(sn_ip4_parse("10.0.0.5/24 10.0.0.1 9.9.9.9 8.8.4.4", &ip) == SN_IP4_OK);
    uint32_t d0 = lwip_htonl(ip.dns[0]), d1 = lwip_htonl(ip.dns[1]);

    /* Set, and off again with nothing else there. */
    fresh(&a, &ip, false);
    CHECK(!s_wifi.dhcp && s_wifi.ip == lwip_htonl(ip.addr) && s_wifi.gw == lwip_htonl(ip.gw) && s_dns[0].addr == d0 && s_dns[1].addr == d1);
    s_def = NULL;
    net_addr_down(&a);
    CHECK(s_wifi.dhcp && !s_wifi.ip && !a.netif && !s_dns[0].addr && !s_dns[1].addr && s_dns[2].addr == 77);
    net_addr_down(&a);                      /* twice, and without one */

    /* Ethernet (or the C5) has got its address and its DNS servers and carries the traffic: they stay when Wi-Fi leaves ... */
    fresh(&a, &ip, false);
    s_def = &s_eth;
    s_dns[0].addr = 11;
    s_dns[1].addr = 12;
    net_addr_down(&a);
    CHECK(s_wifi.dhcp && !s_wifi.ip && s_dns[0].addr == 11 && s_dns[1].addr == 12);

    /* ... when a wrong address gives way to DHCP, and when ESP-IDF refuses the address. */
    fresh(&a, &ip, false);
    s_def = &s_eth;
    s_dns[0].addr = 11;
    CHECK(pass(&a, 65) == SN_ADDR_GO_AUTO && s_wifi.dhcp && s_dns[0].addr == 11);
    s_eth.refuse = true;
    s_def = &s_wifi;
    s_dns[0].addr = 13;
    net_addr_up(&a, &s_eth, &ip, false);
    CHECK(s_eth.dhcp && s_dns[0].addr == 13);

    /* No gateway and no DHCP server: back to the address, and the note goes when the router is back. */
    fresh(&a, &ip, false);
    CHECK(pass(&a, 20) == SN_ADDR_NOTICE);
    net_addr_note(&a, note, sizeof(note));
    CHECK(strstr(note, "10.0.0.1 does not answer"));
    CHECK(pass(&a, 60) == SN_ADDR_GO_FIXED && s_wifi.ip == lwip_htonl(ip.addr) && s_dns[0].addr == d0);
    int asked = s_asked;
    CHECK(pass(&a, 3600) == SN_ADDR_NONE && s_asked > asked);
    net_addr_note(&a, note, sizeof(note));
    CHECK(note[0]);
    s_gw_here = true;
    pass(&a, 5);
    net_addr_note(&a, note, sizeof(note));
    CHECK(!note[0]);
    asked = s_asked;
    pass(&a, 60);
    CHECK(s_asked == asked);                /* it fits: nothing is asked any more */

    /* To be kept: never a notice, never DHCP, and the note says how it is. */
    fresh(&a, &ip, true);
    CHECK(pass(&a, 3600) == SN_ADDR_NONE && !s_wifi.dhcp && s_wifi.ip == lwip_htonl(ip.addr));
    net_addr_note(&a, note, sizeof(note));
    CHECK(note[0]);

    /* DHCP gave one: it stays until the next connection. */
    fresh(&a, &ip, false);
    CHECK(pass(&a, 60) == SN_ADDR_GO_AUTO);
    s_wifi.ip = 9;
    CHECK(pass(&a, 600) == SN_ADDR_NONE && s_wifi.ip == 9);
    net_addr_note(&a, note, sizeof(note));
    CHECK(strstr(note, "automatic address"));

    /* No fixed address: nothing is touched. */
    sn_ip4_t none = {0};
    fresh(&a, &none, false);
    CHECK(s_wifi.dhcp && !a.netif && pass(&a, 100) == SN_ADDR_NONE);
    return DONE();
}
