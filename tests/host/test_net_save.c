/* The app's own network (sapp_net/net_save.c) when the power goes after any single write. */
#include <stdio.h>
#include <string.h>
#include "net_save.h"
#include "sapp_settings.h"
#include "t.h"

typedef struct { char val[2][80]; bool there[2]; } nvs_t;       /* [0] wifi_ssid, [1] wifi_pass */
static nvs_t s_own, s_shared;
static int s_left;

static int slot(const char *key) { return !strcmp(key, "wifi_pass"); }
static bool may_write(void) { return s_left < 0 || (s_left > 0 && s_left--); }

esp_err_t cfg_set_str(const char *key, const char *val)
{
    if (!may_write()) {
        return ESP_FAIL;
    }
    s_own.there[slot(key)] = true;
    snprintf(s_own.val[slot(key)], 80, "%s", val);
    return ESP_OK;
}
esp_err_t cfg_erase(const char *key)
{
    if (s_own.there[slot(key)] && !may_write()) {
        return ESP_FAIL;
    }
    s_own.there[slot(key)] = false;
    return ESP_OK;
}
bool cfg_is_shared(const char *key) { return !s_own.there[slot(key)] && s_shared.there[slot(key)]; }
bool cfg_get_shared(const char *key, char *out, size_t n)
{
    if (out && s_shared.there[slot(key)]) {
        snprintf(out, n, "%s", s_shared.val[slot(key)]);
    }
    return s_shared.there[slot(key)];
}
bool cfg_get_str(const char *key, char *out, size_t n)
{
    const nvs_t *f = s_own.there[slot(key)] ? &s_own : &s_shared;
    if (f->there[slot(key)]) {
        snprintf(out, n, "%s", f->val[slot(key)]);
    }
    return f->there[slot(key)];
}

static void put(nvs_t *f, const char *ssid, const char *pass)
{
    memset(f, 0, sizeof(*f));
    f->there[0] = f->there[1] = ssid != NULL;
    snprintf(f->val[0], 80, "%s", ssid ? ssid : "");
    snprintf(f->val[1], 80, "%s", pass ? pass : "");
}

int main(void)
{
    static const char *const own[][2] = {{NULL, NULL}, {"old", "password-old"}, {"old", ""}, {"", ""}, {"new", "password-before"}};
    for (int o = 0; o < 5; o++) {
        for (int shared = 0; shared < 2; shared++) {
            for (int open = 0; open < 2; open++) {
                const char *want = open ? "" : "password-new";
                for (int k = 0; k <= 4; k++) {
                    put(&s_own, own[o][0], own[o][1]);
                    put(&s_shared, shared ? "launcher" : NULL, "password-launcher");
                    s_left = k;
                    bool ok = net_own_save("new", want);
                    char ssid[33] = "", pass[65] = "";
                    bool have = cfg_get_str("wifi_ssid", ssid, sizeof(ssid)) && ssid[0];
                    net_own_pass(pass, sizeof(pass));
                    bool is_new = !strcmp(ssid, "new") && !strcmp(pass, want);
                    bool is_old = o && !strcmp(ssid, own[o][0]) && (!ssid[0] || !strcmp(pass, own[o][1]));
                    bool is_launchers = shared && !strcmp(ssid, "launcher") && !strcmp(pass, "password-launcher");
                    CHECK(is_new || is_old || is_launchers || (!have && !shared));
                    CHECK(ok == (k >= (o ? 3 : 2)) && (!ok || is_new));
                }
            }
        }
    }
    return DONE();
}
