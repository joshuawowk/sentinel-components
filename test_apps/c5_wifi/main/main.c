/*
 * C5 Wi-Fi probe for device tests of sapp_net's two Wi-Fi radios (sapp_net.h, "Two Wi-Fi radios").
 *
 * Not an app for people. It starts sapp_net (the ESP32-C6) and the C5 radio service's link, and
 * registers the C5's Wi-Fi bridge as sapp_net's second radio, the way an app does. The saved
 * network is the launcher's shared one unless the app has its own. Everything else is sapp_net's
 * and sapp_radio's console: wifi, wifi radio, netif, radio, tcpblast.
 *
 * Settings:
 *   radio_usb  "VID:PID": the C5 on the Tab5's USB-A port (a Waveshare C5 kit's CH343 is
 *              1a86:55d3, a C5's own USB port 303a:1001); unset, the wiring from Kconfig
 *   c5_off     1: do not register the C5 (sapp_net with the C6 only)
 *
 * The screen shows the state once a second, and has no controls.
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
#include "sapp.h"
#include "sapp_settings.h"
#include "sapp_net.h"
#include "sapp_radio.h"
#include "sapp_radio_wifi.h"
#include "sapp_radio_wifi_netif.h"

static const char *TAG = "c5probe";

static int s_c5 = -1;

static void c5_changed(void *ctx, bool up)
{
    (void)ctx;
    net_extra_changed(s_c5, up);
}

static void on_radio_event(void *ctx, const srp_frame_t *f)
{
    (void)ctx;
    radio_wifi_handle_event(f);
}

static void start_radio(void)
{
    radio_cfg_t rc = RADIO_CFG_DEFAULT();
    char usb[16];
    unsigned vid, pid;
    if (cfg_get_str("radio_usb", usb, sizeof(usb)) && sscanf(usb, "%x:%x", &vid, &pid) == 2) {
        rc.link = RADIO_LINK_USB;
        rc.usb_vid = (uint16_t)vid;
        rc.usb_pid = (uint16_t)pid;
    }
    esp_err_t e = radio_init(&rc);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "radio_init: %s", esp_err_to_name(e));
        return;
    }
    radio_on_event(on_radio_event, NULL);
    if (radio_wifi_netif_start(&(radio_wifi_netif_cfg_t){.on_change = c5_changed}) != ESP_OK) {
        ESP_LOGE(TAG, "no C5 Wi-Fi interface");
        return;
    }
    if (cfg_get_int("c5_off", 0)) {
        ESP_LOGI(TAG, "c5_off: the C5 is not a Wi-Fi radio for sapp_net");
        return;
    }
    s_c5 = net_extra_add(&(net_extra_t){RADIO_WIFI_NETIF_EXTRA});
    net_extra_changed(s_c5, radio_wifi_netif_up());
}

static void show(lv_obj_t *label)
{
    static const char *const states[] = {"off", "idle", "connecting", "connected", "failed"};
    char ip[16], text[320];
    net_ip(ip);
    int n = snprintf(text, sizeof(text), "C5 Wi-Fi probe\n\nWi-Fi %s \"%s\"\nradio %s, address %s\n",
                     states[net_state()], net_ssid(), net_wifi_radio_key(net_wifi_radio()), ip[0] ? ip : "-");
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
    sapp_init(&(sapp_info_t){.name = "C5 Wi-Fi probe", .id = "c5wifi"});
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
    net_start();
    net_register_cmds();
    start_radio();

    gfx_lock();
    lv_obj_t *label = lv_label_create(lv_screen_active());
    lv_obj_set_width(label, lv_pct(90));
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 24, 24);
    gfx_unlock();
    for (;;) {
        show(label);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
