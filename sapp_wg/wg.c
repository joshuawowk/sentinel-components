/*
 * sapp_wg: one WireGuard tunnel (see include/sapp_wg.h). The protocol is the code in wireguard/;
 * this file keeps the tunnel up: settings, the network and the clock, the endpoint's address,
 * routes, status and the console.
 *
 * lwIP: every call into wireguardif and the netif runs in the tcpip thread (tcpip_api_call).
 * The routes are written there too, and read there by the routing hook below, so they need
 * no lock of their own.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/netdb.h"
#include "lwip/netif.h"
#include "lwip/sockets.h"
#include "lwip/priv/tcpip_priv.h"
#include "lwip/tcpip.h"
#include "ping/ping_sock.h"
#include "sapp_auth.h"
#include "sapp_console.h"
#include "sapp_net.h"
#include "sapp_settings.h"
#include "sapp_wg.h"
#include "wg_core.h"
#include "crypto.h"
#include "wireguard.h"
#include "wireguardif.h"
#include "wireguard-platform.h"

static const char *TAG = "wg";

#define CLOCK_SET       1735689600      /* 2025-01-01: earlier means the clock was never set */
#define POLL_MS         500
#define RETRY_US        (10 * 1000000LL)
#define RERESOLVE_US    (120 * 1000000LL)
#define CONF_MAX        4096
#define DEF_KEEPALIVE   25

/* ---- tcpip-thread state ---- */
static struct netif s_nif;
static bool s_added;
static u8_t s_peer = WIREGUARDIF_INVALID_INDEX;
static wgc_route_t s_routes[WGC_ROUTES_MAX];
static int s_nroutes;
static uint32_t s_endpoint;             /* host byte order; never routed into the tunnel */

/* ---- task state ---- */
static TaskHandle_t s_task;
static SemaphoreHandle_t s_lock;        /* s_st */
static wg_status_t s_st;
static volatile bool s_want, s_reload;
static volatile uint32_t s_key_gen;

const char *wg_state_name(wg_state_t s)
{
    static const char *const n[] = {"off", "not-set-up", "wait-net", "wait-clock", "resolving",
                                    "connecting", "up"};
    return (unsigned)s < sizeof(n) / sizeof(n[0]) ? n[s] : "?";
}

/* ---- routing ---- */

struct netif *__real_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest);
struct netif *__wrap_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest);

/*
 * ESP-IDF's lwIP asks this hook (ip4_route_src_hook, wrapped at link time) after no interface's
 * own subnet matched, with src NULL, and with a source address first. The local network has
 * matched already by then, so it stays direct. While the tunnel is set up, its routes go
 * through it whether or not the peer answers: lab traffic never takes the normal route.
 */
struct netif *__wrap_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest)
{
    struct netif *n = __real_ip4_route_src_hook(src, dest);
    if (n || src != NULL || dest == NULL || s_nroutes == 0 || !s_added || !netif_is_up(&s_nif)) {
        return n;
    }
    uint32_t d = lwip_ntohl(ip4_addr_get_u32(dest));
    if (d == s_endpoint) {
        return NULL;                    /* the tunnel's own packets go the normal way */
    }
    return wgc_route_match(s_routes, s_nroutes, d) ? &s_nif : NULL;
}

/* ---- calls into the tcpip thread ---- */

typedef struct {
    struct tcpip_api_call_data call;
    const wgc_t *c;
    const uint8_t *psk;
    char ifname[8];
    uint32_t endpoint;
    const char *what;
} build_msg_t;

static void set_ip4(ip_addr_t *a, uint32_t host_order)
{
    ip_addr_set_ip4_u32(a, lwip_htonl(host_order));
}

static err_t do_teardown(struct tcpip_api_call_data *call)
{
    (void)call;
    s_nroutes = 0;
    s_endpoint = 0;
    if (!s_added) {
        return ERR_OK;
    }
    if (s_peer != WIREGUARDIF_INVALID_INDEX) {
        wireguardif_disconnect(&s_nif, s_peer);
        wireguardif_remove_peer(&s_nif, s_peer);
        s_peer = WIREGUARDIF_INVALID_INDEX;
    }
    netif_set_down(&s_nif);
    wireguardif_shutdown(&s_nif);
    netif_remove(&s_nif);
    wireguardif_fini(&s_nif);           /* wipes the private key */
    s_added = false;
    return ERR_OK;
}

static err_t do_build(struct tcpip_api_call_data *call)
{
    build_msg_t *m = (build_msg_t *)call;
    const wgc_t *c = m->c;
    struct netif *bind = netif_find(m->ifname);
    if (!bind) {
        m->what = "no network interface";
        return ERR_IF;
    }
    ip4_addr_t ip, mask, gw;
    ip4_addr_set_u32(&ip, lwip_htonl(c->addr));
    ip4_addr_set_u32(&mask, lwip_htonl(wgc_mask(c->prefix)));
    ip4_addr_set_zero(&gw);
    struct wireguardif_init_data init = {.private_key = c->priv, .listen_port = 0, .bind_netif = bind};
    memset(&s_nif, 0, sizeof(s_nif));
    if (!netif_add(&s_nif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, &init, wireguardif_init, ip_input)) {
        m->what = "the private key was refused";
        return ERR_IF;
    }
    s_added = true;
    /* netif->state stays NULL: ESP-IDF takes it for its own handle (wireguard/PROVENANCE.md, 7). */
    netif_set_addr(&s_nif, &ip, &mask, &gw);
    netif_set_up(&s_nif);

    struct wireguardif_peer p;
    wireguardif_peer_init(&p);
    p.public_key = c->peer;
    p.preshared_key = m->psk;
    set_ip4(&p.endpoint_ip, m->endpoint);
    p.endport_port = c->port;
    p.keep_alive = c->keepalive;
    set_ip4(&p.allowed_ip, c->routes[0].net);
    set_ip4(&p.allowed_mask, wgc_mask(c->routes[0].prefix));
    if (wireguardif_add_peer(&s_nif, &p, &s_peer) != ERR_OK || s_peer == WIREGUARDIF_INVALID_INDEX) {
        m->what = "the peer's public key was refused";
        do_teardown(call);
        return ERR_ARG;
    }
    for (int i = 1; i < c->nroutes; i++) {
        ip_addr_t rip, rmask;
        set_ip4(&rip, c->routes[i].net);
        set_ip4(&rmask, wgc_mask(c->routes[i].prefix));
        if (wireguardif_add_allowed_ip(&s_nif, s_peer, rip, rmask) != ERR_OK) {
            m->what = "too many allowed IPs";
            do_teardown(call);
            return ERR_MEM;
        }
    }
    if (wireguardif_connect(&s_nif, s_peer) != ERR_OK) {
        m->what = "no endpoint";
        do_teardown(call);
        return ERR_ARG;
    }
    memcpy(s_routes, c->routes, sizeof(s_routes));
    s_endpoint = m->endpoint;
    s_nroutes = c->nroutes;
    return ERR_OK;
}

typedef struct {
    struct tcpip_api_call_data call;
    bool have, up;
    uint32_t now, hs, rx;
    ip_addr_t ip;
    u16_t port;
} poll_msg_t;

static err_t do_poll(struct tcpip_api_call_data *call)
{
    poll_msg_t *m = (poll_msg_t *)call;
    if (!s_added || s_peer == WIREGUARDIF_INVALID_INDEX) {
        return ERR_OK;
    }
    struct wireguard_peer *p = peer_lookup_by_peer_index(wireguardif_device(&s_nif), s_peer);
    if (!p) {
        return ERR_OK;
    }
    m->have = true;
    m->up = p->curr_keypair.valid || p->prev_keypair.valid;
    m->now = wireguard_sys_now();
    m->hs = p->latest_handshake_millis;
    m->rx = p->last_rx;
    m->ip = p->ip;
    m->port = p->port;
    return ERR_OK;
}

typedef struct {
    struct tcpip_api_call_data call;
    uint32_t endpoint;
    uint16_t port;
} ep_msg_t;

static err_t do_endpoint(struct tcpip_api_call_data *call)
{
    ep_msg_t *m = (ep_msg_t *)call;
    if (!s_added || s_peer == WIREGUARDIF_INVALID_INDEX) {
        return ERR_OK;
    }
    ip_addr_t ip;
    set_ip4(&ip, m->endpoint);
    wireguardif_update_endpoint(&s_nif, s_peer, &ip, m->port);
    wireguardif_connect(&s_nif, s_peer);
    s_endpoint = m->endpoint;
    return ERR_OK;
}

static void teardown(void)
{
    struct tcpip_api_call_data call = {0};
    tcpip_api_call(do_teardown, &call);
}

/* ---- settings ---- */

static bool load(wgc_t *c, char *err, size_t cap)
{
    char buf[256];
    memset(c, 0, sizeof(*c));
    if (!cfg_get_str("wg_priv_key", c->priv, sizeof(c->priv)) || !c->priv[0]) {
        snprintf(err, cap, "no private key (wg genkey or wg import)");
        return false;
    }
    if (!wgc_key_valid(c->priv)) {
        snprintf(err, cap, "wg_priv_key is not a WireGuard key");
        return false;
    }
    if (!cfg_get_str("wg_peer", c->peer, sizeof(c->peer)) || !wgc_key_valid(c->peer)) {
        snprintf(err, cap, c->peer[0] ? "wg_peer is not a WireGuard key" : "no peer (wg_peer)");
        return false;
    }
    if (cfg_get_str("wg_psk_key", c->psk, sizeof(c->psk)) && c->psk[0] && !wgc_key_valid(c->psk)) {
        snprintf(err, cap, "wg_psk_key is not a WireGuard key");
        return false;
    }
    if (!cfg_get_str("wg_addr", buf, sizeof(buf)) || !wgc_cidr(buf, &c->addr, &c->prefix)) {
        snprintf(err, cap, buf[0] ? "wg_addr must be like 10.8.0.2/24" : "no tunnel address (wg_addr)");
        return false;
    }
    if (!cfg_get_str("wg_endpoint", buf, sizeof(buf)) ||
        !wgc_endpoint(buf, c->host, sizeof(c->host), &c->port)) {
        snprintf(err, cap, buf[0] ? "wg_endpoint must be host:port" : "no endpoint (wg_endpoint)");
        return false;
    }
    int32_t ka = cfg_get_int("wg_keepalive", DEF_KEEPALIVE);
    c->keepalive = (uint16_t)(ka < 0 ? 0 : ka > 65535 ? 65535 : ka);
    if (cfg_get_str("wg_allowed", buf, sizeof(buf)) && buf[0]) {
        int n = wgc_routes(buf, c->routes, WGC_ROUTES_MAX, &c->skipped);
        if (n <= 0) {
            snprintf(err, cap, n == -2 ? "wg_allowed: more than %d routes" : "wg_allowed must be like 10.8.0.0/24,192.168.10.0/24",
                     WGC_ROUTES_MAX);
            return false;
        }
        c->nroutes = n;
    } else {
        c->routes[0].prefix = c->prefix;
        c->routes[0].net = c->addr & wgc_mask(c->prefix);
        c->nroutes = 1;
    }
    return true;
}

/* ---- the task ---- */

static void st_set(wg_state_t state, const char *err)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_st.on = s_want;
    s_st.state = state;
    snprintf(s_st.error, sizeof(s_st.error), "%s", err ? err : "");
    if (state != WG_CONNECTING && state != WG_UP) {
        s_st.peer_ip[0] = 0;
        s_st.handshake_s = s_st.rx_s = -1;
    }
    xSemaphoreGive(s_lock);
}

static bool resolve(const char *host, uint32_t *out)
{
    if (wgc_ip4(host, out)) {
        return true;
    }
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *res = NULL;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        return false;
    }
    *out = lwip_ntohl(((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(res);
    return true;
}

/*
 * The same while the tunnel is there: the usual lookup would go into it when the DNS server is beyond the local network,
 * and a server that moved would never be found. This one asks the active interface's DNS servers through that interface.
 */
static bool resolve_direct(const char *host, uint32_t *out)
{
    size_t hl = strlen(host);
    esp_netif_t *h = net_active_netif();
    struct ifreq ifr = {0};
    char name[8] = "";
    uint8_t q[WGC_DNS_QUERY_MAX], r[512];
    size_t n = wgc_dns_query(host, (uint16_t)esp_random(), q, sizeof(q));
    if (hl > 6 && !strcasecmp(host + hl - 6, ".local")) {
        return resolve(host, out);          /* mDNS: no server */
    }
    if (!n || !h || esp_netif_get_netif_impl_name(h, name) != ESP_OK) {
        return resolve(host, out);
    }
    strlcpy(ifr.ifr_name, name, sizeof(ifr.ifr_name));
    for (int i = 0; i < 4; i++) {
        esp_netif_dns_info_t d;
        if (esp_netif_get_dns_info(h, i & 1 ? ESP_NETIF_DNS_BACKUP : ESP_NETIF_DNS_MAIN, &d) != ESP_OK ||
            d.ip.type != ESP_IPADDR_TYPE_V4 || !d.ip.u_addr.ip4.addr) {
            continue;
        }
        int s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s < 0) {
            return false;
        }
        struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = lwip_htons(53), .sin_addr.s_addr = d.ip.u_addr.ip4.addr};
        struct timeval tv = {.tv_sec = 2};
        bool ok = setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, &ifr, sizeof(ifr)) == 0 &&
                  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 &&
                  connect(s, (struct sockaddr *)&to, sizeof(to)) == 0 && send(s, q, n, 0) == (ssize_t)n;
        ssize_t got = ok ? recv(s, r, sizeof(r), 0) : -1;
        close(s);
        if (got > 0 && wgc_dns_answer(r, (size_t)got, q, n, out)) {
            return true;
        }
    }
    /* lwIP keeps one list of servers for all interfaces, and one may be IPv6: the usual way may still know. */
    return resolve(host, out);
}

static void wg_task(void *arg)
{
    (void)arg;
    static wgc_t c;
    static uint8_t psk[WGC_KEY_LEN];
    bool built = false;
    net_if_t built_if = NET_IF_NONE;
    char built_ip[16] = "";
    int64_t retry_at = 0, last_up = 0, resolved_at = 0;
    uint32_t last_hs = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(POLL_MS));
        int64_t now = esp_timer_get_time();
        if (s_reload) {
            s_reload = false;
            retry_at = 0;
            if (built) {
                teardown();
                built = false;
                ESP_LOGI(TAG, "tunnel closed to apply new settings");
            }
        }
        if (!s_want) {
            if (built) {
                teardown();
                built = false;
                ESP_LOGI(TAG, "tunnel closed");
            }
            st_set(WG_OFF, NULL);
            continue;
        }
        char err[80], ip[16];
        if (!built && !load(&c, err, sizeof(err))) {
            st_set(WG_NOT_SET_UP, err);
            continue;
        }
        net_ip(ip);
        net_if_t nif = net_active();
        if (built && (nif != built_if || strcmp(ip, built_ip))) {
            teardown();
            built = false;
            ESP_LOGI(TAG, "network changed: tunnel set up again");
        }
        if (!ip[0] || nif == NET_IF_NONE) {
            st_set(WG_WAIT_NET, NULL);
            continue;
        }
        if (time(NULL) < CLOCK_SET) {
            st_set(WG_WAIT_CLOCK, NULL);
            continue;
        }
        if (!built) {
            if (now < retry_at) {
                continue;
            }
            uint32_t ep;
            st_set(WG_RESOLVING, NULL);
            if (!resolve(c.host, &ep)) {
                snprintf(err, sizeof(err), "can't look up %.60s", c.host);
                st_set(WG_RESOLVING, err);
                retry_at = now + RETRY_US;
                continue;
            }
            build_msg_t m = {.c = &c};
            if (c.psk[0] && wgc_key_decode(c.psk, psk)) {
                m.psk = psk;
            }
            m.endpoint = ep;
            esp_netif_t *h = net_active_netif();
            if (!h || esp_netif_get_netif_impl_name(h, m.ifname) != ESP_OK) {
                st_set(WG_WAIT_NET, NULL);
                continue;
            }
            err_t e = tcpip_api_call(do_build, &m.call);
            crypto_zero(psk, sizeof(psk));
            if (e != ERR_OK) {
                snprintf(err, sizeof(err), "%s", m.what ? m.what : "can't set up the tunnel");
                ESP_LOGW(TAG, "%s", err);
                st_set(WG_NOT_SET_UP, err);
                retry_at = now + RETRY_US;
                continue;
            }
            built = true;
            built_if = nif;
            strcpy(built_ip, ip);
            last_up = resolved_at = now;
            last_hs = 0;
            char a[16], e4[16];
            wgc_ip4_str(c.addr, a);
            wgc_ip4_str(ep, e4);
            ESP_LOGI(TAG, "tunnel %s/%u over %s to %s (%s:%u), %d route(s)", a, c.prefix,
                     nif == NET_IF_ETH ? "Ethernet" : nif == NET_IF_EXTRA ? "an extra interface" : "Wi-Fi", c.host, e4,
                     c.port, c.nroutes);
            xSemaphoreTake(s_lock, portMAX_DELAY);
            snprintf(s_st.addr, sizeof(s_st.addr), "%s/%u", a, c.prefix);
            snprintf(s_st.endpoint, sizeof(s_st.endpoint), "%s:%u", c.host, c.port);
            s_st.routes = (uint8_t)c.nroutes;
            s_st.handshakes = 0;
            xSemaphoreGive(s_lock);
        }

        poll_msg_t pm = {0};
        tcpip_api_call(do_poll, &pm.call);
        if (!pm.have) {
            continue;
        }
        if (pm.up) {
            last_up = now;
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_st.on = true;
        s_st.state = pm.up ? WG_UP : WG_CONNECTING;
        s_st.error[0] = 0;
        if (pm.hs && pm.hs != last_hs) {
            last_hs = pm.hs;
            s_st.handshakes++;
        }
        s_st.handshake_s = pm.hs ? (int32_t)((pm.now - pm.hs) / 1000) : -1;
        s_st.rx_s = pm.rx ? (int32_t)((pm.now - pm.rx) / 1000) : -1;
        char pip[16];
        wgc_ip4_str(lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&pm.ip))), pip);
        snprintf(s_st.peer_ip, sizeof(s_st.peer_ip), "%s:%u", pip, pm.port);
        xSemaphoreGive(s_lock);

        /* A dynamic-DNS endpoint may have moved: look it up again after two quiet minutes. */
        uint32_t tmp;
        if (!pm.up && now - last_up > RERESOLVE_US && now - resolved_at > RERESOLVE_US &&
            !wgc_ip4(c.host, &tmp)) {
            resolved_at = now;
            uint32_t ep;
            if (resolve_direct(c.host, &ep) && ep != s_endpoint) {
                ep_msg_t em = {.endpoint = ep, .port = c.port};
                tcpip_api_call(do_endpoint, &em.call);
                char e4[16];
                wgc_ip4_str(ep, e4);
                ESP_LOGI(TAG, "%s is now %s", c.host, e4);
            }
        }
    }
}

static void kick(void)
{
    if (s_task) {
        xTaskNotifyGive(s_task);
    }
}

/* ---- public ---- */

esp_err_t wg_set_on(bool on)
{
    cfg_set_int("wg", on ? 1 : 0);
    s_want = on;
    if (on) {
        s_reload = true;
    }
    kick();
    return s_task ? ESP_OK : ESP_ERR_INVALID_STATE;
}

bool wg_is_on(void)
{
    return s_want;
}

void wg_status(wg_status_t *out)
{
    memset(out, 0, sizeof(*out));
    out->handshake_s = out->rx_s = -1;
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_lock);
    out->key_gen = s_key_gen;
}

void wg_pubkey(char out[45])
{
    char b64[WGC_KEY_B64];
    uint8_t priv[WGC_KEY_LEN], pub[WGC_KEY_LEN];
    out[0] = 0;
    if (cfg_get_str("wg_priv_key", b64, sizeof(b64)) && wgc_key_decode(b64, priv) && wgc_key_public(priv, pub)) {
        wgc_key_encode(pub, out);
    }
    crypto_zero(priv, sizeof(priv));
    crypto_zero(b64, sizeof(b64));
}

esp_err_t wg_genkey(char out[45])
{
    uint8_t priv[WGC_KEY_LEN], pub[WGC_KEY_LEN];
    char b64[WGC_KEY_B64];
    esp_err_t err = ESP_FAIL;
    out[0] = 0;
    sapp_random(priv, sizeof(priv));
    wgc_key_clamp(priv);
    if (wgc_key_public(priv, pub)) {
        wgc_key_encode(priv, b64);
        err = cfg_set_str("wg_priv_key", b64);
        if (err == ESP_OK) {
            wgc_key_encode(pub, out);
            s_key_gen++;
            s_reload = true;
            kick();
        }
    }
    crypto_zero(priv, sizeof(priv));
    crypto_zero(b64, sizeof(b64));
    return err;
}

esp_err_t wg_import(const char *path, char *err, size_t errcap)
{
    if (!path || !*path) {
        path = WG_DEFAULT_CONF;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, errcap, "can't open %s", path);
        return ESP_ERR_NOT_FOUND;
    }
    char *text = calloc(1, CONF_MAX + 1);
    wgc_t *c = calloc(1, sizeof(*c));
    esp_err_t ret = ESP_FAIL;
    if (!text || !c) {
        snprintf(err, errcap, "no memory");
        fclose(f);
        goto out;
    }
    size_t n = fread(text, 1, CONF_MAX + 1, f);
    fclose(f);
    if (n > CONF_MAX) {
        snprintf(err, errcap, "%s is larger than %d bytes", path, CONF_MAX);
        goto out;
    }
    text[n] = 0;
    if (strlen(text) != n) {
        snprintf(err, errcap, "%s is not a text file", path);
        goto out;
    }
    if (!wgc_parse_conf(text, c, err, errcap)) {
        ret = ESP_ERR_INVALID_ARG;
        goto out;
    }
    char buf[192], a[16];
    wgc_ip4_str(c->addr, a);
    snprintf(buf, sizeof(buf), "%s/%u", a, c->prefix);
    ret = cfg_set_str("wg_priv_key", c->priv);
    ret = ret ?: (c->psk[0] ? cfg_set_str("wg_psk_key", c->psk) : (cfg_erase("wg_psk_key"), ESP_OK));
    ret = ret ?: cfg_set_str("wg_peer", c->peer);
    ret = ret ?: cfg_set_str("wg_addr", buf);
    snprintf(buf, sizeof(buf), "%s:%u", c->host, c->port);
    ret = ret ?: cfg_set_str("wg_endpoint", buf);
    if (!wgc_routes_str(c->routes, c->nroutes, buf, sizeof(buf))) {
        ret = ESP_ERR_INVALID_SIZE;
    }
    ret = ret ?: cfg_set_str("wg_allowed", buf);
    if (ret == ESP_OK) {
        ret = c->keepalive_set ? cfg_set_int("wg_keepalive", c->keepalive) : (cfg_erase("wg_keepalive"), ESP_OK);
    }
    if (ret != ESP_OK) {
        snprintf(err, errcap, "can't save the settings: %s", esp_err_to_name(ret));
        goto out;
    }

    /* Don't leave the keys on the card: overwrite them where they are, and rename the file to FILE.done. */
    wgc_blank_secrets(text);
    char done[160];
    snprintf(done, sizeof(done), "%s.done", path);
    err[0] = 0;
    if (!wgc_overwrite(path, text, n)) {
        snprintf(err, errcap, "the keys are still in the file on the card: delete it");
        ESP_LOGW(TAG, "imported %s, but %s", path, err);
    } else {
        unlink(done);
        if (rename(path, done) != 0) {
            ESP_LOGW(TAG, "%s has no keys any more, but could not be renamed", path);
        }
    }
    ESP_LOGI(TAG, "imported %s: %s, %d route(s)%s%s", path, c->host, c->nroutes,
             c->skipped ? ", IPv6 entries left out" : "", c->dns ? ", DNS not used" : "");
    s_key_gen++;
    s_reload = true;
    kick();
out:
    if (text) {
        crypto_zero(text, CONF_MAX + 1);
        free(text);
    }
    if (c) {
        crypto_zero(c, sizeof(*c));
        free(c);
    }
    return ret;
}

/* ---- console ---- */

typedef struct {
    SemaphoreHandle_t done;
    uint32_t recv, min_ms, max_ms;
} ping_ctx_t;

static void ping_ok(esp_ping_handle_t h, void *arg)
{
    ping_ctx_t *p = arg;
    uint32_t ms = 0;
    esp_ping_get_profile(h, ESP_PING_PROF_TIMEGAP, &ms, sizeof(ms));
    if (p->recv == 0 || ms < p->min_ms) {
        p->min_ms = ms;
    }
    if (ms > p->max_ms) {
        p->max_ms = ms;
    }
    p->recv++;
}

static void ping_end(esp_ping_handle_t h, void *arg)
{
    (void)h;
    xSemaphoreGive(((ping_ctx_t *)arg)->done);
}

static void cmd_ping(const char *host, int count)
{
    uint32_t ip;
    if (!wgc_ip4(host, &ip)) {
        console_err("ping: give an IPv4 address");
        return;
    }
    if (count < 1 || count > 100) {
        console_err("ping: COUNT 1..100");
        return;
    }
    ping_ctx_t ctx = {.done = xSemaphoreCreateBinary()};
    if (!ctx.done) {
        console_err("ping: no memory");
        return;
    }
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    set_ip4(&cfg.target_addr, ip);
    cfg.count = (uint32_t)count;
    cfg.interval_ms = 500;
    cfg.timeout_ms = 1500;
    esp_ping_callbacks_t cbs = {.cb_args = &ctx, .on_ping_success = ping_ok, .on_ping_end = ping_end};
    esp_ping_handle_t h;
    if (esp_ping_new_session(&cfg, &cbs, &h) != ESP_OK) {
        vSemaphoreDelete(ctx.done);
        console_err("ping: can't start");
        return;
    }
    esp_ping_start(h);
    bool ended = xSemaphoreTake(ctx.done, pdMS_TO_TICKS(count * 500 + 5000)) == pdTRUE;
    uint32_t sent = 0;
    esp_ping_get_profile(h, ESP_PING_PROF_REQUEST, &sent, sizeof(sent));
    esp_ping_stop(h);
    esp_ping_delete_session(h);
    vSemaphoreDelete(ctx.done);
    console_ok("ping %s sent %" PRIu32 " received %" PRIu32 " min_ms %" PRIu32 " max_ms %" PRIu32 "%s", host,
               sent, ctx.recv, ctx.recv ? ctx.min_ms : 0, ctx.max_ms, ended ? "" : " (cut short)");
}

static void print_status(void)
{
    wg_status_t st;
    char pub[WGC_KEY_B64], routes[192] = "";
    wg_status(&st);
    wg_pubkey(pub);
    if (cfg_get_str("wg_allowed", routes, sizeof(routes)) && routes[0]) {
        console_line("routes %s", routes);
    }
    console_line("pubkey %s", pub[0] ? pub : "-");
    console_ok("wg %s state %s addr %s endpoint %s peer %s handshake_s %" PRId32 " rx_s %" PRId32
               " handshakes %" PRIu32 " routes %u%s%s",
               st.on ? "on" : "off", wg_state_name(st.state), st.addr[0] ? st.addr : "-",
               st.endpoint[0] ? st.endpoint : "-", st.peer_ip[0] ? st.peer_ip : "-", st.handshake_s, st.rx_s,
               st.handshakes, st.routes, st.error[0] ? " error " : "", st.error);
}

/*
 * wg                  status: a "routes" line (if set), a "pubkey" line, then the state
 * wg on | off         turn the tunnel on (re-reading the settings) or off
 * wg genkey           a new key pair for this Tab5; prints the public key
 * wg pubkey           this Tab5's public key
 * wg import [FILE]    read a wg-quick file (default /sdcard/sentinel/wg0.conf)
 * wg ping IP [COUNT]  ping an address (through the tunnel when it is routed there)
 */
static void cmd_wg(int argc, char **argv)
{
    if (argc < 2) {
        print_status();
        return;
    }
    const char *a = argv[1];
    if (!strcmp(a, "on") || !strcmp(a, "off")) {
        wg_set_on(!strcmp(a, "on"));
        vTaskDelay(pdMS_TO_TICKS(50));
        print_status();
    } else if (!strcmp(a, "genkey")) {
        char pub[WGC_KEY_B64];
        if (wg_genkey(pub) != ESP_OK) {
            console_err("genkey: can't save the key");
            return;
        }
        console_ok("pubkey %s", pub);
    } else if (!strcmp(a, "pubkey")) {
        char pub[WGC_KEY_B64];
        wg_pubkey(pub);
        if (!pub[0]) {
            console_err("no private key (wg genkey or wg import)");
            return;
        }
        console_ok("pubkey %s", pub);
    } else if (!strcmp(a, "import")) {
        char err[96];
        if (wg_import(argc > 2 ? argv[2] : NULL, err, sizeof(err)) != ESP_OK) {
            console_err("import: %s", err);
            return;
        }
        if (err[0]) {
            console_line("warning: %s", err);
        }
        console_ok("imported; wg on starts the tunnel");
    } else if (!strcmp(a, "ping") && argc >= 3) {
        cmd_ping(argv[2], argc > 3 ? atoi(argv[3]) : 4);
    } else {
        console_err("usage: wg [on | off | genkey | pubkey | import [FILE] | ping IP [COUNT]]");
    }
}

void wg_init(void)
{
    if (s_task) {
        return;
    }
    s_lock = xSemaphoreCreateMutex();
    s_st.handshake_s = s_st.rx_s = -1;
    if (wireguard_platform_init() != ESP_OK) {
        ESP_LOGE(TAG, "random number generator: init failed");
    }
    console_register("wg", "wg [on | off | genkey | pubkey | import [FILE] | ping IP [COUNT]]: WireGuard tunnel",
                     cmd_wg);
    s_want = cfg_get_int("wg", 0) != 0;
    if (xTaskCreate(wg_task, "wg", 6144, NULL, 4, &s_task) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the task");
        s_task = NULL;
    }
}
