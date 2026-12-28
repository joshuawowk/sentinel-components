/* sapp_radio: typed calls for the Wi-Fi promiscuous mode (sapp_radio_wifi_promisc.h). */
#include <string.h>
#include "sapp_radio_wifi_promisc.h"
#include "radio_priv.h"

#define CALL_TIMEOUT_MS 500

static radio_wifi_promisc_frame_cb_t s_frame_cb;
static void *s_frame_ctx;

int radio_wifi_promisc_config(const srp_wifi_promisc_config_t *want, srp_wifi_promisc_config_t *applied)
{
    uint8_t req[SRP_WIFI_PROMISC_CONFIG_LEN];
    uint8_t rsp[SRP_WIFI_PROMISC_CONFIG_LEN + 8];
    size_t n = 0;
    if (!want || srp_wifi_promisc_config_put(req, sizeof(req), want) == 0) {
        return radio_refused_here();
    }
    /* The off switch quiets capture and ignores the channel/band; only a capturing CONFIG is
     * validated here, so an app can turn capture off with any channel. */
    if (!(want->flags & SRP_WIFI_PROMISC_CF_OFF) &&
        (!srp_wifi_promisc_channel_ok(want->channel) || want->band > SRP_WIFI_PROMISC_BAND_5G ||
         want->secondary > SRP_WIFI_PROMISC_SEC_BELOW)) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_WIFI_PROMISC_CONFIG, req, sizeof(req), rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_wifi_promisc_config_t got;
    if (!srp_wifi_promisc_config_get(rsp, n, &got)) {
        return SRP_E_REPLY;
    }
    if (applied) {
        *applied = got;
    }
    return SRP_OK;
}

int radio_wifi_promisc_stats(srp_wifi_promisc_stats_t *out)
{
    uint8_t rsp[SRP_WIFI_PROMISC_STATS_LEN + 8];
    size_t n = 0;
    int rc = radio_call(SRP_T_WIFI_PROMISC_STATS, NULL, 0, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && (!out || !srp_wifi_promisc_stats_get(rsp, n, out))) {
        rc = out ? SRP_E_REPLY : radio_refused_here();
    }
    return rc;
}

void radio_wifi_promisc_on_frame(radio_wifi_promisc_frame_cb_t cb, void *ctx)
{
    s_frame_ctx = ctx;
    s_frame_cb = cb;
}

bool radio_wifi_promisc_handle_event(const srp_frame_t *f)
{
    if (!(f->flags & SRP_F_EVENT) || f->type != SRP_T_WIFI_PROMISC_RX) {
        return false;
    }
    srp_wifi_promisc_rx_t rx;
    if (s_frame_cb && srp_wifi_promisc_rx_get(f->payload, f->len, &rx)) {
        s_frame_cb(s_frame_ctx, &rx);
    }
    return true;
}
