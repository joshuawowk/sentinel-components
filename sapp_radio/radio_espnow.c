/* sapp_radio: typed calls for the ESP-NOW mode (sapp_radio_espnow.h). */
#include <string.h>
#include "sapp_radio_espnow.h"
#include "radio_priv.h"

#define CALL_TIMEOUT_MS 500

static radio_espnow_rx_cb_t s_rx_cb;
static void *s_rx_ctx;
static radio_espnow_sent_cb_t s_sent_cb;
static void *s_sent_ctx;

int radio_espnow_config(uint8_t channel, uint8_t flags, const uint8_t *filter, uint8_t filter_len)
{
    uint8_t req[SRP_ESPNOW_CONFIG_HDR_LEN + SRP_ESPNOW_FILTER_MAX];
    srp_espnow_config_t c = {.channel = channel, .flags = flags, .filter_len = filter_len};
    size_t n = 0;
    if (filter_len > SRP_ESPNOW_FILTER_MAX || (filter_len && !filter)) {
        return radio_refused_here();
    }
    if (filter_len) {
        memcpy(c.filter, filter, filter_len);
    }
    size_t len = srp_espnow_config_put(req, sizeof(req), &c);
    if (len == 0) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ESPNOW_CONFIG, req, len, NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_espnow_send(const uint8_t mac[SRP_ESPNOW_MAC_LEN], const uint8_t *data, size_t len, uint16_t *send_id)
{
    uint8_t req[SRP_ESPNOW_SEND_HDR_LEN + SRP_ESPNOW_DATA_MAX];
    uint8_t rsp[SRP_ESPNOW_SEND_REPLY_LEN + 8];
    size_t n = 0;
    if (!mac || !data || len < 1 || len > SRP_ESPNOW_DATA_MAX) {
        return radio_refused_here();
    }
    srp_espnow_send_t m = {.len = (uint8_t)len, .data = data};
    memcpy(m.dest, mac, SRP_ESPNOW_MAC_LEN);
    size_t req_len = srp_espnow_send_put(req, sizeof(req), &m);
    if (req_len == 0) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_ESPNOW_SEND, req, req_len, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    uint16_t id;
    if (!srp_espnow_send_id_get(rsp, n, &id)) {
        return SRP_E_REPLY;
    }
    if (send_id) {
        *send_id = id;
    }
    return SRP_OK;
}

int radio_espnow_stat(srp_espnow_stat_t *out)
{
    uint8_t rsp[SRP_ESPNOW_STAT_LEN + 8];
    size_t n = 0;
    if (!out) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_ESPNOW_STAT, NULL, 0, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && !srp_espnow_stat_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

void radio_espnow_on_rx(radio_espnow_rx_cb_t cb, void *ctx)
{
    s_rx_ctx = ctx;
    s_rx_cb = cb;
}

void radio_espnow_on_sent(radio_espnow_sent_cb_t cb, void *ctx)
{
    s_sent_ctx = ctx;
    s_sent_cb = cb;
}

bool radio_espnow_handle_event(const srp_frame_t *f)
{
    if (!(f->flags & SRP_F_EVENT)) {
        return false;
    }
    if (f->type == SRP_T_ESPNOW_RX) {
        srp_espnow_rx_t rx;
        if (s_rx_cb && srp_espnow_rx_get(f->payload, f->len, &rx)) {
            s_rx_cb(s_rx_ctx, &rx);
        }
        return true;
    }
    if (f->type == SRP_T_ESPNOW_SEND) {
        srp_espnow_sent_t st;
        if (s_sent_cb && srp_espnow_sent_get(f->payload, f->len, &st)) {
            s_sent_cb(s_sent_ctx, &st);
        }
        return true;
    }
    return false;
}
