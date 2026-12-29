/* sapp_radio: typed calls for the raw IEEE 802.15.4 mode (sapp_radio_154.h). */
#include <string.h>
#include "sapp_radio_154.h"
#include "radio_priv.h"

#define CALL_TIMEOUT_MS 500

static radio_154_frame_cb_t s_frame_cb;
static void *s_frame_ctx;
static radio_154_ed_cb_t s_ed_cb;
static void *s_ed_ctx;

int radio_154_config(const srp_154_config_t *want, srp_154_config_t *applied)
{
    uint8_t req[SRP_154_CONFIG_LEN];
    uint8_t rsp[SRP_154_CONFIG_LEN + 8];
    size_t n = 0;
    if (!want || srp_154_config_put(req, sizeof(req), want) == 0) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_154_CONFIG, req, sizeof(req), rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_154_config_t got;
    if (!srp_154_config_get(rsp, n, &got)) {
        return SRP_E_REPLY;
    }
    if (applied) {
        *applied = got;
    }
    return SRP_OK;
}

int radio_154_rx(bool on)
{
    uint8_t req = on ? 1 : 0;
    size_t n = 0;
    return radio_call(SRP_T_154_RX, &req, 1, NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_154_ed_scan(uint32_t mask, uint16_t dwell_ms)
{
    uint8_t req[SRP_154_ED_REQ_LEN];
    srp_154_ed_req_t r = {.channel_mask = mask, .dwell_ms = dwell_ms};
    size_t n = 0;
    if (!srp_154_mask_ok(mask) || dwell_ms < 1 || dwell_ms > 1000) {
        return radio_refused_here();
    }
    srp_154_ed_req_put(req, sizeof(req), &r);
    return radio_call(SRP_T_154_ED_SCAN, req, sizeof(req), NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_154_tx(const uint8_t *frame, size_t len, bool cca, srp_154_tx_result_t *result)
{
    uint8_t req[1 + SRP_154_PSDU_MAX - SRP_154_FCS_LEN];
    uint8_t rsp[4];
    size_t n = 0;
    if (!frame || len < 3 || len > sizeof(req) - 1) {
        return radio_refused_here();
    }
    req[0] = cca ? SRP_154_TX_CCA : 0;
    memcpy(req + 1, frame, len);
    int rc = radio_call(SRP_T_154_TX, req, 1 + len, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    if (n < 1) {
        return SRP_E_REPLY;
    }
    if (result) {
        *result = (srp_154_tx_result_t)rsp[0];
    }
    return SRP_OK;
}

int radio_154_stats(srp_154_stats_t *out)
{
    uint8_t rsp[SRP_154_STATS_LEN + 8];
    size_t n = 0;
    int rc = radio_call(SRP_T_154_STATS, NULL, 0, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && (!out || !srp_154_stats_get(rsp, n, out))) {
        rc = out ? SRP_E_REPLY : radio_refused_here();
    }
    return rc;
}

void radio_154_on_frame(radio_154_frame_cb_t cb, void *ctx)
{
    s_frame_ctx = ctx;
    s_frame_cb = cb;
}

void radio_154_on_ed(radio_154_ed_cb_t cb, void *ctx)
{
    s_ed_ctx = ctx;
    s_ed_cb = cb;
}

bool radio_154_handle_event(const srp_frame_t *f)
{
    if (!(f->flags & SRP_F_EVENT)) {
        return false;
    }
    if (f->type == SRP_T_154_RX) {
        srp_154_frame_t fr;
        if (s_frame_cb && srp_154_frame_get(f->payload, f->len, &fr)) {
            s_frame_cb(s_frame_ctx, &fr);
        }
        return true;
    }
    if (f->type == SRP_T_154_ED_SCAN) {
        srp_154_ed_t ed;
        if (s_ed_cb && srp_154_ed_get(f->payload, f->len, &ed)) {
            s_ed_cb(s_ed_ctx, &ed);
        }
        return true;
    }
    return false;
}
