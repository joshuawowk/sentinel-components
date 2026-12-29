/*
 * C5 Wi-Fi probe for device tests of sapp_net's two Wi-Fi radios (sapp_net.h, "Two Wi-Fi radios").
 *
 * Not an app for people. It is built the way a Wi-Fi app adopts the C5 (CONFIG_SAPP_NET_C5, with
 * sapp_radio and sapp_usbserial in its component dirs): no radio code of its own, sapp_net opens
 * the C5 and registers its bridge. The saved network is the launcher's shared one unless the app
 * has its own. Everything else is sapp_net's and sapp_radio's console: wifi, wifi radio, netif,
 * radio, tcpblast.
 *
 * Settings (sapp_net's): c5_wifi  usb (default: any C5 adapter on USB-A), uart (the wiring from
 * Kconfig) or off.
 *
 * Console, for the device test: c5claim  the app claims the C5 the way an app with its own radio
 * use does (radio_set_mode() to 802.15.4, or idle on an image without it); sapp_net must then
 * leave the C5 alone (sapp_radio.h, "Sharing the C5 with sapp_net").
 *
 * The screen shows the state once a second. Its Wi-Fi button opens the shared Wi-Fi screen
 * (sapp_netui): scan with both radios, join, and the Wi-Fi radio choice (Auto, C6, C5).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "lvgl.h"
#include "board.h"
#include "gfx.h"
#include "gfx_theme.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sapp_net.h"
#include "sapp_netui.h"
#include "sapp_radio.h"

static const char *TAG = "c5probe";

static void cmd_c5claim(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    srp_hello_t h;
    uint8_t mode = radio_info(&h) && (h.caps & SRP_CAP_802154) ? SRP_MODE_802154 : SRP_MODE_IDLE;
    int rc = radio_set_mode(mode);
    if (rc != SRP_OK) {
        console_err("c5claim: %s", srp_err_str(rc));
        return;
    }
    console_ok("c5claim mode %s claimed %d", srp_mode_str(mode), radio_claimed());
}

static void open_wifi(lv_event_t *e)
{
    (void)e;
    netui_wifi_open(NULL);
}

static void show(lv_obj_t *label)
{
    static const char *const states[] = {"off", "idle", "connecting", "connected", "failed"};
    char ip[16], text[320];
    net_ip(ip);
    int n = snprintf(text, sizeof(text), "C5 Wi-Fi probe\n\nWi-Fi %s \"%s\"\nradio %s, address %s\n%s\n",
                     states[net_state()], net_ssid(), net_wifi_radio_key(net_wifi_radio()), ip[0] ? ip : "-",
                     net_c5_state_text(net_c5_state()));
    net_wifi_link_t l;
    if (net_wifi_link(&l) && n > 0 && n < (int)sizeof(text)) {
        snprintf(text + n, sizeof(text) - n, "%s: %s channel %u, %s %u MHz, %d dBm, PHY up to %lu Mbit/s\n",
                 l.name, net_wifi_band(l.channel), l.channel, net_wifi_phy_name(l.wifi_gen), l.bandwidth, l.rssi,
                 (unsigned long)(l.phy_kbps / 1000));
    }
    gfx_lock();
    lv_label_set_text(label, text);
    gfx_unlock();
}

void app_main(void)
{
    gfx_early_init();
    /* sapp_core keeps the pointer: static, not a compound literal that dies with app_main. */
    static const sapp_info_t info = {.name = "C5 Wi-Fi probe", .id = "c5wifi"};
    sapp_init(&info);
    /* The order every app uses: gfx_init() needs the panel (board_display_init()) and touch. */
    esp_err_t err = board_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "board init failed: %s", esp_err_to_name(err));
        return;
    }
    err = board_display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
        return;
    }
    board_touch_init();
    gfx_init();
    gfx_register_cmds();    /* shot, tap: the device test takes screenshots of the Wi-Fi screen */
    net_start();       /* opens the C5 too (CONFIG_SAPP_NET_C5) */
    net_register_cmds();
    console_register("c5claim", "c5claim: claim the C5 for the app (device test)", cmd_c5claim);
    ESP_LOGI(TAG, "C5: %s", net_c5_state_text(net_c5_state()));

    gfx_lock();
    lv_obj_t *label = lv_label_create(lv_screen_active());
    lv_obj_set_width(label, lv_pct(70));
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 24, 24);
    lv_obj_t *wifi = gfx_button(lv_screen_active(), LV_SYMBOL_WIFI "  Wi-Fi", GFX_BTN_PRIMARY, open_wifi, NULL);
    lv_obj_align(wifi, LV_ALIGN_TOP_RIGHT, -24, 16);
    gfx_unlock();
    for (;;) {
        show(label);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
