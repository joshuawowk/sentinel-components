/* sapp_radio: the Wi-Fi mode's typed calls and events (sapp_radio_wifi.h). */
#include <string.h>
#include "sapp_radio.h"
#include "sapp_radio_wifi.h"
#include "radio_wifi_priv.h"
#include "radio_priv.h"

#define CALL_MS 500u
#define SEND_MS 200u

static struct {
    radio_wifi_scan_cb_t scan;
    void *scan_ctx;
    radio_wifi_state_cb_t state;
    void *state_ctx;
    radio_wifi_data_cb_t data;
    void *data_ctx;
    radio_wifi_ftm_cb_t ftm;
    void *ftm_ctx;
    radio_wifi_csi_cb_t csi;
    void *csi_ctx;
    radio_wifi_ping_cb_t ping;
    void *ping_ctx;
} s_cb;

/* A request that is just a codec's bytes, and a reply of nothing. */
static int call_put(uint8_t type, const uint8_t *req, size_t n, uint32_t timeout_ms)
{
    if (n == 0) {
        return SRP_E_TOO_BIG;           /* the codec refused its own input */
    }
    return radio_call(type, req, n, NULL, 0, NULL, timeout_ms);
}

int radio_wifi_config(int8_t max_tx_dbm, bool power_save, srp_wifi_config_t *applied)
{
    srp_wifi_config_t c = {.max_tx_dbm = max_tx_dbm, .flags = power_save ? SRP_WIFI_CFG_PS : 0};
    uint8_t req[SRP_WIFI_CONFIG_LEN];
    uint8_t rsp[SRP_WIFI_CONFIG_LEN + 8];
    size_t n = 0;
    int rc = radio_call(SRP_T_WIFI_CONFIG, req, srp_wifi_config_put(req, sizeof(req), &c), rsp, sizeof(rsp), &n,
                        CALL_MS);
    if (rc == SRP_OK) {
        srp_wifi_config_t a;
        if (!srp_wifi_config_get(rsp, n, &a)) {
            return SRP_E_REPLY;
        }
        if (applied) {
            *applied = a;
        }
    }
    return rc;
}

int radio_wifi_scan(const srp_wifi_scan_req_t *r)
{
    uint8_t b[SRP_WIFI_SCAN_REQ_LEN];
    return call_put(SRP_T_WIFI_SCAN, b, srp_wifi_scan_req_put(b, sizeof(b), r), CALL_MS);
}

int radio_wifi_scan_get(uint16_t offset, uint8_t max, srp_wifi_ap_t *out, size_t cap, uint16_t *total, size_t *n)
{
    if (n) {
        *n = 0;
    }
    if (total) {
        *total = 0;
    }
    size_t most = cap < SRP_WIFI_SCAN_GET_MAX ? cap : SRP_WIFI_SCAN_GET_MAX;
    if (max && max < most) {
        most = max;
    }
    if (most == 0) {
        return SRP_OK;
    }
    srp_wifi_scan_get_req_t r = {.offset = offset, .max = (uint8_t)most};
    uint8_t req[SRP_WIFI_SCAN_GET_REQ_LEN];
    uint8_t rsp[SRP_WIFI_SCAN_GET_HDR_LEN + SRP_WIFI_SCAN_GET_MAX * SRP_WIFI_AP_LEN];
    size_t len = 0;
    int rc = radio_call(SRP_T_WIFI_SCAN_GET, req, srp_wifi_scan_get_req_put(req, sizeof(req), &r), rsp,
                        sizeof(rsp), &len, CALL_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    if (len < SRP_WIFI_SCAN_GET_HDR_LEN) {
        return SRP_E_REPLY;
    }
    size_t got = rsp[2];
    if (got > most || len < SRP_WIFI_SCAN_GET_HDR_LEN + got * SRP_WIFI_AP_LEN) {
        return SRP_E_REPLY;
    }
    for (size_t i = 0; i < got; i++) {
        if (!srp_wifi_ap_get(rsp + SRP_WIFI_SCAN_GET_HDR_LEN + i * SRP_WIFI_AP_LEN, SRP_WIFI_AP_LEN, &out[i])) {
            return SRP_E_REPLY;
        }
    }
    if (total) {
        *total = srp_get16(rsp);
    }
    if (n) {
        *n = got;
    }
    return SRP_OK;
}

int radio_wifi_connect(const srp_wifi_connect_t *r)
{
    uint8_t b[SRP_WIFI_CONNECT_LEN];
    int rc = call_put(SRP_T_WIFI_CONNECT, b, srp_wifi_connect_put(b, sizeof(b), r), CALL_MS);
    memset(b, 0, sizeof(b));            /* the passphrase does not stay on the stack */
    return rc;
}

int radio_wifi_disconnect(void)
{
    return radio_call(SRP_T_WIFI_DISCONNECT, NULL, 0, NULL, 0, NULL, CALL_MS);
}

int radio_wifi_state(srp_wifi_status_t *out)
{
    uint8_t rsp[SRP_WIFI_STATUS_LEN + 16];
    size_t n = 0;
    int rc = radio_call(SRP_T_WIFI_STATE, NULL, 0, rsp, sizeof(rsp), &n, CALL_MS);
    if (rc == SRP_OK && !srp_wifi_status_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_wifi_send(const uint8_t *frame, size_t len)
{
    if (!frame || len < SRP_WIFI_ETH_MIN || len > SRP_WIFI_ETH_MAX) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_WIFI_DATA, frame, len, NULL, 0, NULL, SEND_MS);
}

int radio_wifi_ftm(const srp_wifi_ftm_req_t *r)
{
    uint8_t b[SRP_WIFI_FTM_REQ_LEN];
    return call_put(SRP_T_WIFI_FTM, b, srp_wifi_ftm_req_put(b, sizeof(b), r), CALL_MS);
}

int radio_wifi_csi(const srp_wifi_csi_req_t *r)
{
    uint8_t b[SRP_WIFI_CSI_REQ_LEN];
    return call_put(SRP_T_WIFI_CSI, b, srp_wifi_csi_req_put(b, sizeof(b), r), CALL_MS);
}

int radio_wifi_ping(const srp_wifi_ping_req_t *r)
{
    uint8_t b[SRP_WIFI_PING_REQ_LEN];
    return call_put(SRP_T_WIFI_PING, b, srp_wifi_ping_req_put(b, sizeof(b), r), CALL_MS);
}

void radio_wifi_on_scan_done(radio_wifi_scan_cb_t cb, void *ctx)
{
    s_cb.scan_ctx = ctx;
    s_cb.scan = cb;
}

void radio_wifi_on_state(radio_wifi_state_cb_t cb, void *ctx)
{
    s_cb.state_ctx = ctx;
    s_cb.state = cb;
}

void radio_wifi_on_data(radio_wifi_data_cb_t cb, void *ctx)
{
    s_cb.data_ctx = ctx;
    s_cb.data = cb;
}

void radio_wifi_on_ftm(radio_wifi_ftm_cb_t cb, void *ctx)
{
    s_cb.ftm_ctx = ctx;
    s_cb.ftm = cb;
}

void radio_wifi_on_csi(radio_wifi_csi_cb_t cb, void *ctx)
{
    s_cb.csi_ctx = ctx;
    s_cb.csi = cb;
}

void radio_wifi_on_ping(radio_wifi_ping_cb_t cb, void *ctx)
{
    s_cb.ping_ctx = ctx;
    s_cb.ping = cb;
}

bool radio_wifi_handle_event(const srp_frame_t *f)
{
    if (!f || !(f->flags & SRP_F_EVENT) || f->type < SRP_T_WIFI_SCAN || f->type > SRP_T_WIFI_CONFIG) {
        return false;
    }
    switch (f->type) {
    case SRP_T_WIFI_SCAN: {
        srp_wifi_scan_done_t d;
        if (srp_wifi_scan_done_get(f->payload, f->len, &d)) {
            radio_wifi_netif_on_scan_done();    /* a scan sapp_net asked for (net_scan) */
            if (s_cb.scan) {
                s_cb.scan(s_cb.scan_ctx, &d);
            }
        }
        break;
    }
    case SRP_T_WIFI_STATE: {
        srp_wifi_status_t st;
        if (srp_wifi_status_get(f->payload, f->len, &st)) {
            radio_wifi_netif_on_state(&st);     /* the bridge interface first, then the app */
            if (s_cb.state) {
                s_cb.state(s_cb.state_ctx, &st);
            }
        }
        break;
    }
    case SRP_T_WIFI_DATA:
        if (f->len >= SRP_WIFI_ETH_MIN && f->len <= SRP_WIFI_ETH_MAX) {
            radio_wifi_netif_on_data(f->payload, f->len);
            if (s_cb.data) {
                s_cb.data(s_cb.data_ctx, f->payload, f->len);
            }
        }
        break;
    case SRP_T_WIFI_FTM: {
        srp_wifi_ftm_t m;
        if (s_cb.ftm && srp_wifi_ftm_get(f->payload, f->len, &m)) {
            s_cb.ftm(s_cb.ftm_ctx, &m);
        }
        break;
    }
    case SRP_T_WIFI_CSI: {
        srp_wifi_csi_t c;
        if (s_cb.csi && srp_wifi_csi_get(f->payload, f->len, &c)) {
            s_cb.csi(s_cb.csi_ctx, &c);
        }
        break;
    }
    case SRP_T_WIFI_PING: {
        srp_wifi_ping_t p;
        if (s_cb.ping && srp_wifi_ping_get(f->payload, f->len, &p)) {
            s_cb.ping(s_cb.ping_ctx, &p);
        }
        break;
    }
    default:
        break;
    }
    return true;
}
