/* Host test stub (see README.md). */
#pragma once
#include <stdbool.h>
#include "esp_err.h"
typedef struct {
    void (*on_change)(void *ctx, bool up);
} radio_wifi_netif_cfg_t;
#define RADIO_WIFI_NETIF_EXTRA .name = "C5 Wi-Fi"
esp_err_t radio_wifi_netif_start(const radio_wifi_netif_cfg_t *cfg);
bool radio_wifi_netif_up(void);
