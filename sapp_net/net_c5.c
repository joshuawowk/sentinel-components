/*
 * The C5 as the second Wi-Fi radio without app code (CONFIG_SAPP_NET_C5; sapp_net.h, "The C5
 * without app code"). Without the option this file only answers net_c5_state().
 */
#include <string.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sapp_net.h"
#include "sapp_settings.h"
#include "net_c5_rule.h"
#include "net_priv.h"

#if CONFIG_SAPP_NET_C5
#if !__has_include("sapp_radio.h")
#error "CONFIG_SAPP_NET_C5 needs sapp_radio and sapp_usbserial in the app's EXTRA_COMPONENT_DIRS"
#endif
#include "sapp_radio.h"
#include "sapp_radio_wifi_netif.h"

static const char *TAG = "net";

static int s_id = -1;
static volatile bool s_off;             /* setting c5_wifi off, or net = eth */
static volatile bool s_app;             /* the app had opened the link before net_start() */
static volatile uint32_t s_look_ms;     /* when net_start() opened the link, 0: not */
static volatile bool s_look_failed;     /* net_start() could not open it */
static int64_t s_open_since;            /* ms; the link open and silent since, 0: not */

static void changed(void *ctx, bool up)
{
    (void)ctx;
    net_extra_changed(s_id, up);
}

static void claimed(void *ctx)
{
    (void)ctx;
    net_wifi_radio_gone();
}

void net_c5_start(bool eth_only)
{
    char v[8] = "usb";
    cfg_get_str("c5_wifi", v, sizeof(v));
    if (eth_only || !strcmp(v, "off")) {
        s_off = true;
        ESP_LOGI(TAG, "C5 Wi-Fi: off (%s)", eth_only ? "net is eth" : "setting c5_wifi");
        return;
    }
    radio_cfg_t rc = RADIO_CFG_DEFAULT();
    if (!strcmp(v, "uart")) {
        rc.link = RADIO_LINK_UART;
    } else {
        rc.link = RADIO_LINK_USB;
        rc.usb_vid = RADIO_USB_ANY;
        rc.usb_pid = RADIO_USB_ANY;
    }
    esp_err_t e = radio_init_shared(&rc);
    if (e == ESP_ERR_INVALID_STATE) {
        s_app = true;
        ESP_LOGI(TAG, "C5 Wi-Fi: the app has the C5");
        return;
    }
    if (e != ESP_OK) {
        s_look_failed = true;
        ESP_LOGW(TAG, "C5 Wi-Fi: no link (%s)", esp_err_to_name(e));
        return;
    }
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    s_look_ms = now ? now : UINT32_MAX;     /* a millisecond ago, not one ahead */
    radio_on_claim(claimed, NULL);
    e = radio_wifi_netif_start(&(radio_wifi_netif_cfg_t){.on_change = changed});
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "C5 Wi-Fi: no interface (%s)", esp_err_to_name(e));
        return;
    }
    s_id = net_extra_add(&(net_extra_t){RADIO_WIFI_NETIF_EXTRA});
    net_extra_changed(s_id, radio_wifi_netif_up());
    ESP_LOGI(TAG, "C5 Wi-Fi: looking for the C5 on %s", rc.link == RADIO_LINK_USB ? "USB-A" : "the UART");
}

net_c5_look_t net_c5_look(void)
{
    uint32_t since = s_look_ms;
    if (radio_claimed() || (since && (uint32_t)(esp_timer_get_time() / 1000) - since >= NET_C5_LOOK_MS)) {
        return NET_C5_LOOK_DONE;
    }
    return s_look_failed ? NET_C5_LOOK_FAILED : NET_C5_LOOK_NOT_YET;
}

net_c5_state_t net_c5_state(void)
{
    uint32_t caps = 0;
    bool open = radio_link_open(), hello = open && radio_caps(&caps);    /* never waits: UIs poll this */
    int64_t now = esp_timer_get_time() / 1000;
    if (!open || hello) {
        s_open_since = 0;
    } else if (!s_open_since) {
        s_open_since = now ? now : 1;
    }
    const net_c5_in_t in = {
        .built = true,
        .off = s_off,
        .app_has_it = s_app || radio_share_lost(),
        .link_open = open,
        .hello = hello,
        .caps_wifi = hello && (caps & SRP_CAP_WIFI),
        .open_ms = s_open_since ? (uint32_t)(now - s_open_since) : 0,
    };
    return net_c5_classify(&in);
}

#else

void net_c5_start(bool eth_only)
{
    (void)eth_only;
}

net_c5_look_t net_c5_look(void)
{
    return NET_C5_LOOK_DONE;    /* never absent here */
}

net_c5_state_t net_c5_state(void)
{
    /* An app that registered a second radio itself drives it; sapp_net only knows it is there. */
    const net_c5_in_t in = {.built = net_wifi_radio_registered(), .own_radio = true};
    return net_c5_classify(&in);
}

#endif
