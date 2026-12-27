/*
 * One of ESP-IDF's shutdown handlers for all of these components (board_on_restart(), board.h).
 *
 * ESP-IDF has room for five, and an app needs some itself: its own timekeeping, Wi-Fi's esp_wifi_stop(), the app's own.
 * With none left esp_netif_create_default_wifi_sta() aborts the app. So the components share one, and run_all() calls
 * their functions as ESP-IDF calls its handlers, the newest first.
 *
 * It has the place of the component that asked first (sapp_init(), as a rule): whatever ESP-IDF and the app register
 * later runs before all of them, and ESP-IDF's timekeeping, registered before app_main(), after them. Nothing here has to
 * run between two of ESP-IDF's. The wait for the SD card (sd_bus.c) comes after a handler of the app's that still writes.
 */
#include <stdbool.h>
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "board.h"

#define MAX_FNS 8

static const char *TAG = "shutdown";
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static void (*s_fns[MAX_FNS])(void);
static volatile int s_nfns;
static volatile bool s_registered;

static void run_all(void)
{
    for (int i = s_nfns - 1; i >= 0; i--) {
        s_fns[i]();
    }
}

esp_err_t board_on_restart(void (*fn)(void))
{
    bool there = false;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < s_nfns; i++) {
        there |= s_fns[i] == fn;
    }
    if (!there && s_nfns < MAX_FNS) {
        s_fns[s_nfns] = fn;
        s_nfns = s_nfns + 1;
        there = true;
    }
    portEXIT_CRITICAL(&s_mux);
    if (!there) {
        ESP_LOGE(TAG, "all %d places are taken: %p will not run at a restart", MAX_FNS, (void *)fn);
        return ESP_ERR_NO_MEM;
    }
    if (!s_registered) {        /* also after a failure: a place may be free now, and then all of them run */
        esp_err_t err = esp_register_shutdown_handler(run_all);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {        /* INVALID_STATE: another task was faster */
            ESP_LOGE(TAG, "ESP-IDF has no shutdown handler left: %p will not run at a restart", (void *)fn);
            return err;
        }
        s_registered = true;
    }
    return ESP_OK;
}
