/*
 * The way out of an app (net_stop_for_launch() in sapp_net/net.c, included to set its state): the
 * restart that follows must not call the ESP32-C6 after its power was cut, which cost 5 s on every
 * exit (issue 137), and the second radio must stay off the network it was told to leave. What the
 * fakes see is one string of steps.
 */
#include "t.h"
#include "../../sapp_net/net.c"

const char *const WIFI_EVENT = "WIFI", *const IP_EVENT = "IP", *const ESP_HOSTED_EVENT = "HOSTED";

static char s_steps[400];
static bool s_c6_on, s_handler;
static int s_waited_ms;

static void step(const char *w)
{
    strcat(s_steps, s_steps[0] ? " " : "");
    strcat(s_steps, w);
}

/* A call to the C6: esp_hosted answers after 5 s when the C6 does not. */
static esp_err_t c6_call(const char *w)
{
    step(w);
    if (!s_c6_on) {
        s_waited_ms += 5000;
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

/* net_rpc.c: the turn on the C6, for this task alone from now on. */
static bool s_c6_busy;
bool net_rpc_last(uint32_t ms)
{
    s_waited_ms += s_c6_busy ? (int)ms : 0;
    return !s_c6_busy;
}

bool net_rpc_busy(void) { return s_c6_busy; }

esp_err_t esp_wifi_disconnect(void) { return c6_call("disconnect"); }
esp_err_t esp_wifi_stop(void) { return c6_call("stop"); }
esp_err_t esp_wifi_connect(void) { return c6_call("connect"); }
static wifi_config_t s_asked;
esp_err_t esp_wifi_set_config(int i, wifi_config_t *c) { (void)i; s_asked = *c; return ESP_OK; }

esp_err_t esp_unregister_shutdown_handler(shutdown_handler_t h)
{
    if (h != (shutdown_handler_t)esp_wifi_stop || !s_handler) {
        return ESP_ERR_INVALID_STATE;
    }
    s_handler = false;
    return ESP_OK;
}

/* A C6 whose power came back starts anew: it does not answer the session of before. */
esp_err_t board_set_wifi_power(bool on)
{
    step(on ? "power-on" : "power-off");
    s_c6_on = false;
    return ESP_OK;
}

void vTaskDelay(TickType_t t) { s_waited_ms += (int)t; }

/* What sapp_return_to_launcher() ends in; esp_wifi_remote's handler is esp_wifi_stop(). */
static void fake_restart(void)
{
    vTaskDelay(50);
    if (s_handler) {
        esp_wifi_stop();
    }
    step("restart");
}

/* The second radio (the C5). */
static bool x_join(void *ctx, const char *ssid, const char *pass)
{
    (void)ctx; (void)ssid; (void)pass;
    step("c5-join");
    return true;
}
static void x_leave(void *ctx) { (void)ctx; step("c5-leave"); }
static const net_extra_t s_x5 = {.name = "C5 Wi-Fi", .join = x_join, .leave = x_leave, .key = "c5"};
const net_extra_t *net_extra_get(int id) { return id == 0 ? &s_x5 : NULL; }

EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t b) { (void)g; return b; }
EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t b) { (void)g; return b; }
int64_t esp_timer_get_time(void) { return 1000000 + (int64_t)s_waited_ms * 1000; }

/* The app's name and id, and what the network is told. */
static const sapp_info_t *s_app;
static char s_mdns_host[40], s_mdns_name[64];
const sapp_info_t *sapp_info(void) { return s_app; }
bool cfg_get_str(const char *key, char *out, size_t len) { (void)key; (void)len; out[0] = 0; return false; }
esp_err_t mdns_init(void) { return ESP_OK; }
esp_err_t mdns_hostname_set(const char *h) { snprintf(s_mdns_host, sizeof(s_mdns_host), "%s", h); return ESP_OK; }
esp_err_t mdns_instance_name_set(const char *n) { snprintf(s_mdns_name, sizeof(s_mdns_name), "%s", n); return ESP_OK; }
void net_eth_mdns_ready(void) {}
void net_extra_mdns_ready(void) {}
static bool named(const sapp_info_t *app, const char *host, const char *name)
{
    s_app = app;
    s_host[0] = 0;
    s_mdns_started = false;
    net_mdns_start();
    return !strcmp(s_mdns_host, host) && !strcmp(s_mdns_name, name);
}

static void fresh(net_state_t st, bool dead)
{
    s_steps[0] = 0;
    s_waited_ms = 0;
    s_c6_on = s_handler = true;
    s_c6_busy = false;
    s_state = st;
    s_dead = dead;
    s_leaving = false;
    s_want = st == NET_CONNECTED;
    s_wx = -1;
    s_np_x_on = false;
    s_np_active = NP_NONE;
    memset(&s_np, 0, sizeof(s_np));
    strcpy(s_ssid, "net");
}

int main(void)
{
    /* One radio, connected: a polite leave, the C6 power-cycled, and nothing asked of it after. */
    fresh(NET_CONNECTED, false);
    net_stop_for_launch();
    fake_restart();
    CHECK(!strcmp(s_steps, "disconnect stop power-off power-on restart"));
    CHECK(s_waited_ms < 500);

    /* The C6's link had failed before the exit: no call to it at all. */
    fresh(NET_OFF, true);
    net_stop_for_launch();
    fake_restart();
    CHECK(!strcmp(s_steps, "power-off power-on restart"));
    CHECK(s_waited_ms < 500);

    /* Another task's question holds the C6 (a scan, or it is dead): two seconds, then off without a goodbye. */
    fresh(NET_CONNECTED, false);
    s_c6_busy = true;
    net_stop_for_launch();
    fake_restart();
    CHECK(!strcmp(s_steps, "power-off power-on restart"));
    CHECK(s_waited_ms < 2500);
    fresh(NET_OFF, true);
    s_c6_busy = true;
    net_stop_for_launch();
    CHECK(s_waited_ms < 500);

    /* Two radios, the C6 carrying the network: its cut link is no reason for the C5 to join (as the
     * log of a Tab5 showed), nor is the radio choice's next tick. */
    fresh(NET_CONNECTED, false);
    s_wx = 0;
    s_np.want = s_np.c6_on = s_np.c6_up = s_np.x_ok = s_np.c6_ok = true;
    s_np_want = true;
    net_stop_for_launch();
    on_link_failure(NULL, NULL, 0, NULL);
    s_waited_ms += 60000;
    np_c6_changed();
    CHECK(!strcmp(s_steps, "disconnect stop power-off power-on"));

    /* The C5 on the network: it is told to leave, first. */
    fresh(NET_IDLE, false);
    s_wx = 0;
    s_np.want = s_np.x_on = s_np.x_up = s_np.x_ok = s_np.c6_ok = true;
    s_np_want = s_np_x_on = true;
    net_stop_for_launch();
    np_do(np_x_up(&s_np, now_ms(), false));
    on_link_failure(NULL, NULL, 0, NULL);
    CHECK(!strcmp(s_steps, "c5-leave disconnect stop power-off power-on"));

    /* A link failure at any other time still moves the network to the C5. */
    fresh(NET_CONNECTED, false);
    s_wx = 0;
    s_np.want = s_np.c6_on = s_np.c6_up = s_np.x_ok = s_np.c6_ok = true;
    on_link_failure(NULL, NULL, 0, NULL);
    CHECK(strstr(s_steps, "c5-join") != NULL);

    /* A join asks for the strongest access point, and for more than one try at it: one that was left without a
     * goodbye refuses the first, and the C6 went on to a far one. */
    fresh(NET_IDLE, false);
    CHECK(join("net", "password") == ESP_OK && !strcmp(s_steps, "connect"));
    CHECK(s_asked.sta.scan_method == WIFI_ALL_CHANNEL_SCAN && s_asked.sta.sort_method == WIFI_CONNECT_AP_BY_SIGNAL);
    CHECK(s_asked.sta.failure_retry_cnt == 2);

    /* The names on the network, also of an app that has set none (issue 189). */
    CHECK(named(&(sapp_info_t){.name = "Sentinel TAK", .id = "tak"}, "sentinel-tak", "Sentinel TAK"));
    CHECK(named(NULL, "sentinel-tab5", "sentinel-tab5"));
    CHECK(named(&(sapp_info_t){.name = "", .id = ""}, "sentinel-tab5", "sentinel-tab5"));
    return DONE();
}
