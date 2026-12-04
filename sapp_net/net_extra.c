/*
 * Extra interfaces (sapp_net.h): esp_netifs that other components bring, registered by the app.
 *
 * An entry is written once, under s_mux, before the count that makes it visible goes up, and
 * never changes afterwards, so readers on any task need no lock. The up flags are atomics.
 * mDNS state is touched only on the event task.
 */
#include "esp_idf_version.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "mdns.h"
#include "sapp_net.h"
#include "net_priv.h"

static const char *TAG = "net";

typedef struct {
    net_extra_t x;
    atomic_bool up;
    bool mdns;                  /* registered with mDNS (event task only) */
} extra_t;

static extra_t s_x[NET_EXTRA_MAX];
static atomic_int s_n;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static bool valid(int id)
{
    return id >= 0 && id < atomic_load(&s_n);
}

static bool addr(int id, char ip[16])
{
    esp_netif_ip_info_t i;
    if (esp_netif_get_ip_info(s_x[id].x.netif, &i) != ESP_OK || !i.ip.addr) {
        if (ip) {
            ip[0] = 0;
        }
        return false;
    }
    if (ip) {
        snprintf(ip, 16, IPSTR, IP2STR(&i.ip));
    }
    return true;
}

static bool live(int id, char ip[16])
{
    if (!atomic_load(&s_x[id].up)) {
        if (ip) {
            ip[0] = 0;
        }
        return false;
    }
    return addr(id, ip);
}

int net_extra_add(const net_extra_t *x)
{
    if (!x || !x->netif || !x->name) {
        return -1;
    }
    /* Set the priority before the entry is published. esp_netif_set_route_prio() is ESP-IDF 5.5+;
     * on 5.4 the netif keeps the route_prio it was created with. */
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
    if (x->route_prio > 0) {
        esp_netif_set_route_prio(x->netif, x->route_prio);
    }
#endif
    int id = -1;
    taskENTER_CRITICAL(&s_mux);
    int n = atomic_load(&s_n);
    if (n < NET_EXTRA_MAX) {
        id = n;
        s_x[id].x = *x;
        atomic_store(&s_x[id].up, false);
        s_x[id].mdns = false;
        atomic_store(&s_n, n + 1);
    }
    taskEXIT_CRITICAL(&s_mux);
    if (id < 0) {
        ESP_LOGW(TAG, "extra interface %s: table full", x->name);
        return -1;
    }
    esp_netif_set_hostname(x->netif, net_hostname());
    ESP_LOGI(TAG, "extra interface %d: %s, route priority %d%s", id, x->name, esp_netif_get_route_prio(x->netif),
             x->join && x->leave ? ", a Wi-Fi radio" : "");
    if (x->join && x->leave) {
        net_wifi_radio_added(id);
    }
    return id;
}

void net_extra_changed(int id, bool up)
{
    if (!valid(id) || atomic_exchange(&s_x[id].up, up) == up) {
        return;
    }
    char ip[16];
    addr(id, ip);
    ESP_LOGI(TAG, "%s %s%s%s", s_x[id].x.name, up ? "up" : "down", ip[0] ? ", address " : "", ip);
    if (!net_post_extra(id, up)) {
        ESP_LOGW(TAG, "%s: event queue full, mDNS not updated", s_x[id].x.name);
    }
}

int net_extra_count(void)
{
    return atomic_load(&s_n);
}

bool net_extra_info(int id, net_extra_info_t *out)
{
    if (!out || !valid(id)) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->name = s_x[id].x.name;
    out->up = live(id, out->ip);
    if (!out->up) {
        addr(id, out->ip);      /* an address the provider has not reported yet still shows */
    }
    out->route_prio = esp_netif_get_route_prio(s_x[id].x.netif);
    if (s_x[id].x.status) {
        s_x[id].x.status(s_x[id].x.ctx, out->status, sizeof(out->status));
    }
    return true;
}

int net_extra_best(int above_prio, int skip, char ip[16])
{
    int best = -1, best_prio = above_prio, n = atomic_load(&s_n);
    char a[16];
    for (int i = 0; i < n; i++) {
        if (i == skip) {
            continue;
        }
        int prio = esp_netif_get_route_prio(s_x[i].x.netif);
        if (prio > best_prio && live(i, a)) {
            best = i;
            best_prio = prio;
            if (ip) {
                memcpy(ip, a, 16);
            }
        }
    }
    return best;
}

esp_netif_t *net_extra_netif(int id)
{
    return valid(id) ? s_x[id].x.netif : NULL;
}

const net_extra_t *net_extra_get(int id)
{
    return valid(id) ? &s_x[id].x : NULL;
}

bool net_extra_live(int id, char ip[16])
{
    if (!valid(id)) {
        if (ip) {
            ip[0] = 0;
        }
        return false;
    }
    return live(id, ip);
}

void net_extra_addr(int id, char ip[16])
{
    if (!valid(id) || !live(id, ip)) {
        ip[0] = 0;
    }
}

void net_extra_mdns(int id, bool up)
{
    if (!valid(id)) {
        return;
    }
    extra_t *e = &s_x[id];
    if (up && live(id, NULL)) {
        if (!e->mdns && mdns_register_netif(e->x.netif) == ESP_OK) {
            e->mdns = true;
        }
        if (e->mdns) {
            mdns_netif_action(e->x.netif, MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4);
        }
    } else if (!up && e->mdns) {
        mdns_netif_action(e->x.netif, MDNS_EVENT_DISABLE_IP4);
    }
}

void net_extra_mdns_ready(void)
{
    int n = atomic_load(&s_n);
    for (int i = 0; i < n; i++) {
        net_extra_mdns(i, true);
    }
}
