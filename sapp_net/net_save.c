#include "net_save.h"
#include "sapp_settings.h"

/* The name goes first and comes back last: without one, the password belongs to nobody. */
bool net_own_save(const char *ssid, const char *pass)
{
    return cfg_erase("wifi_ssid") == ESP_OK && cfg_set_str("wifi_pass", pass ? pass : "") == ESP_OK &&
           cfg_set_str("wifi_ssid", ssid) == ESP_OK;
}

void net_own_pass(char *pass, size_t n)
{
    pass[0] = 0;
    if (cfg_is_shared("wifi_ssid")) {
        cfg_get_shared("wifi_pass", pass, n);
    } else if (!cfg_is_shared("wifi_pass")) {
        cfg_get_str("wifi_pass", pass, n);
    }
}
