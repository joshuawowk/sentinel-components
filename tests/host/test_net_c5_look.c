/* What the `wifi` command says of an absent C5 (issue 128, point 5): not before something has looked for it, and that
 * the look failed when it did. net_c5.c over stubs of sapp_radio and the clock. */
#define CONFIG_SAPP_NET_C5 1
#include "../../sapp_net/net_c5.c"
#include "t.h"

static int64_t s_now;
static esp_err_t s_init;
static bool s_claimed;
static const char *s_setting;

int64_t esp_timer_get_time(void) { return s_now; }
const char *esp_err_to_name(esp_err_t e) { return e == ESP_FAIL ? "ESP_FAIL" : "?"; }
bool cfg_get_str(const char *key, char *out, size_t len)
{
    (void)key;
    if (!s_setting) {
        return false;
    }
    snprintf(out, len, "%s", s_setting);
    return true;
}
esp_err_t radio_init_shared(const radio_cfg_t *cfg) { (void)cfg; return s_init; }
bool radio_share_lost(void) { return false; }
bool radio_claimed(void) { return s_claimed; }
bool radio_caps(uint32_t *caps) { (void)caps; return false; }
bool radio_link_open(void) { return false; }        /* no C5 is plugged in */
void radio_on_claim(void (*cb)(void *ctx), void *ctx) { (void)cb; (void)ctx; }
esp_err_t radio_wifi_netif_start(const radio_wifi_netif_cfg_t *cfg) { (void)cfg; return ESP_OK; }
bool radio_wifi_netif_up(void) { return false; }
int net_extra_add(const net_extra_t *x) { (void)x; return 0; }
void net_extra_changed(int id, bool up) { (void)id; (void)up; }
void net_wifi_radio_gone(void) {}

static void fresh(int64_t now_ms, esp_err_t init, const char *setting)
{
    s_off = s_app = s_look_failed = s_claimed = false;
    s_look_ms = 0;
    s_open_since = 0;
    s_now = now_ms * 1000;
    s_init = init;
    s_setting = setting;
}

static bool says(const char *word)
{
    const char *text = NULL;
    return !strcmp(net_c5_console_word(net_c5_state(), net_c5_look(), &text), word) && text && text[0];
}

/* Not checked before net_start(), nor until the link has had NET_C5_LOOK_MS to find the C5. */
static void test_timing(void)
{
    /* also with the clock at 0 and as its 32 bits of ms wrap */
    static const int64_t starts[] = {0, 1, 5000, (int64_t)UINT32_MAX - 1000, (int64_t)UINT32_MAX + 1};
    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
        fresh(starts[i], ESP_OK, NULL);
        CHECK(says("unchecked"));
        net_c5_start(false);
        CHECK(says("unchecked"));
        s_now += (NET_C5_LOOK_MS - 2) * 1000;
        CHECK(says("unchecked"));
        s_now += 2 * 1000;                  /* a start at 0 counts as 1 ms before */
        CHECK(says("absent"));
    }
    fresh(60000, ESP_OK, NULL);             /* up for a minute, Wi-Fi not started */
    CHECK(says("unchecked"));
    s_claimed = true;                       /* the app looks itself */
    CHECK(says("absent"));
}

/* The link did not start: that is said, at once and for good. The app's own radio_init() may still find the C5. */
static void test_failed(void)
{
    fresh(5000, ESP_FAIL, "uart");
    net_c5_start(false);
    CHECK(says("failed"));
    s_now += 3600 * 1000000LL;
    CHECK(says("failed"));
    s_claimed = true;
    CHECK(says("absent"));
}

/* Neither is a failed look. */
static void test_off_and_app(void)
{
    fresh(5000, ESP_FAIL, "off");
    net_c5_start(false);
    CHECK(says("off"));
    fresh(5000, ESP_FAIL, NULL);
    net_c5_start(true);
    CHECK(says("off"));
    fresh(5000, ESP_ERR_INVALID_STATE, NULL);
    net_c5_start(false);
    CHECK(says("app"));
}

int main(void)
{
    test_timing();
    test_failed();
    test_off_and_app();
    return DONE();
}
