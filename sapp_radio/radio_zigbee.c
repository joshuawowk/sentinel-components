/* sapp_radio: typed calls for the Zigbee mode (sapp_radio_zigbee.h). */
#include <string.h>
#include "sapp_radio_zigbee.h"
#include "radio_priv.h"

#define CALL_TIMEOUT_MS 500

static radio_zb_state_cb_t s_state_cb;
static void *s_state_ctx;
static radio_zb_scan_cb_t s_scan_cb;
static void *s_scan_ctx;
static radio_zb_link_cb_t s_link_cb;
static void *s_link_ctx;
static radio_zb_result_cb_t s_result_cb;
static void *s_result_ctx;
static radio_zb_permit_cb_t s_permit_cb;
static void *s_permit_ctx;
static radio_zb_lqi_cb_t s_lqi_cb;
static void *s_lqi_ctx;
static radio_zb_discover_cb_t s_disc_cb;
static void *s_disc_ctx;
static radio_zb_read_cb_t s_read_cb;
static void *s_read_ctx;

int radio_zb_net(uint8_t op, uint32_t channel_mask, uint8_t flags, int8_t tx_dbm, const uint8_t *ext_pan)
{
    uint8_t req[SRP_ZB_NET_LEN];
    size_t n = 0;
    srp_zb_net_t m = {.op = op, .channel_mask = channel_mask, .flags = flags, .tx_dbm = tx_dbm};
    if (ext_pan) {
        memcpy(m.ext_pan, ext_pan, SRP_ZB_ADDR_LEN);
    }
    if (srp_zb_net_put(req, sizeof(req), &m) == 0 || !srp_zb_net_get(req, sizeof(req), &m)) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ZB_NET, req, sizeof(req), NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_zb_state(srp_zb_state_t *out)
{
    uint8_t rsp[SRP_ZB_STATE_LEN + 8];
    size_t n = 0;
    if (!out) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_ZB_STATE, NULL, 0, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && !srp_zb_state_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_zb_nbr(uint16_t first, srp_zb_nbr_t *rec, uint8_t max, uint16_t *total, uint8_t *n)
{
    uint8_t req[SRP_ZB_PAGE_LEN];
    uint8_t rsp[SRP_ZB_LIST_HDR_LEN + SRP_ZB_LIST_MAX * SRP_ZB_NBR_LEN];
    size_t len = 0;
    srp_zb_page_t p = {.first = first, .max = max};
    if (!rec || !total || !n || max > SRP_ZB_LIST_MAX || srp_zb_page_put(req, sizeof(req), &p) == 0) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_ZB_NBR, req, sizeof(req), rsp, sizeof(rsp), &len, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && !srp_zb_nbr_list_get(rsp, len, total, rec, max ? max : SRP_ZB_LIST_MAX, n)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_zb_route(uint16_t first, srp_zb_route_t *rec, uint8_t max, uint16_t *total, uint8_t *n)
{
    uint8_t req[SRP_ZB_PAGE_LEN];
    uint8_t rsp[SRP_ZB_LIST_HDR_LEN + SRP_ZB_LIST_MAX * SRP_ZB_ROUTE_LEN];
    size_t len = 0;
    srp_zb_page_t p = {.first = first, .max = max};
    if (!rec || !total || !n || max > SRP_ZB_LIST_MAX || srp_zb_page_put(req, sizeof(req), &p) == 0) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_ZB_ROUTE, req, sizeof(req), rsp, sizeof(rsp), &len, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && !srp_zb_route_list_get(rsp, len, total, rec, max ? max : SRP_ZB_LIST_MAX, n)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_zb_link(bool on, uint16_t interval_s)
{
    uint8_t req[SRP_ZB_LINK_REQ_LEN];
    size_t n = 0;
    srp_zb_link_req_t m = {.on = on ? 1 : 0, .interval_s = interval_s};
    if (srp_zb_link_req_put(req, sizeof(req), &m) == 0 || !srp_zb_link_req_get(req, sizeof(req), &m)) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ZB_LINK, req, sizeof(req), NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_zb_scan(uint8_t kind, uint32_t channel_mask, uint16_t dwell_ms)
{
    uint8_t req[SRP_ZB_SCAN_REQ_LEN];
    size_t n = 0;
    srp_zb_scan_req_t m = {.kind = kind, .channel_mask = channel_mask, .dwell_ms = dwell_ms};
    if (srp_zb_scan_req_put(req, sizeof(req), &m) == 0 || !srp_zb_scan_req_get(req, sizeof(req), &m)) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ZB_SCAN, req, sizeof(req), NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_zb_stats(srp_zb_stats_t *out)
{
    uint8_t rsp[SRP_ZB_STATS_LEN + 8];
    size_t n = 0;
    if (!out) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_ZB_STATS, NULL, 0, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && !srp_zb_stats_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_zb_permit(uint8_t seconds, uint16_t target, uint16_t token)
{
    uint8_t req[SRP_ZB_PERMIT_LEN];
    size_t n = 0;
    srp_zb_permit_t m = {.seconds = seconds, .target = target, .token = token};
    if (srp_zb_permit_put(req, sizeof(req), &m) == 0 || !srp_zb_permit_get(req, sizeof(req), &m)) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ZB_PERMIT, req, sizeof(req), NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_zb_leave(uint16_t token)
{
    uint8_t req[SRP_ZB_LEAVE_LEN];
    size_t n = 0;
    srp_zb_leave_t m = {.target = SRP_ZB_TARGET_SELF, .flags = 0, .token = token};
    if (srp_zb_leave_put(req, sizeof(req), &m) == 0 || !srp_zb_leave_get(req, sizeof(req), &m)) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ZB_LEAVE, req, sizeof(req), NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_zb_mgmt_lqi(uint16_t target, uint8_t start, uint16_t token)
{
    uint8_t req[SRP_ZB_LQI_REQ_LEN];
    size_t n = 0;
    srp_zb_lqi_req_t m = {.target = target, .start = start, .token = token};
    if (srp_zb_lqi_req_put(req, sizeof(req), &m) == 0 || !srp_zb_lqi_req_get(req, sizeof(req), &m)) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ZB_MGMT_LQI, req, sizeof(req), NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_zb_devices(uint16_t first, srp_zb_dev_t *rec, uint8_t max, uint16_t *total, uint8_t *n)
{
    uint8_t req[SRP_ZB_PAGE_LEN];
    uint8_t rsp[SRP_MAX_PAYLOAD];     /* a later image's records may be longer (rec_len) */
    size_t len = 0;
    srp_zb_page_t p = {.first = first, .max = max};
    if (!rec || !total || !n || max > SRP_ZB_LIST_MAX || srp_zb_page_put(req, sizeof(req), &p) == 0) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_ZB_DEVICES, req, sizeof(req), rsp, sizeof(rsp), &len, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && !srp_zb_dev_list_get(rsp, len, total, rec, max ? max : SRP_ZB_LIST_MAX, n)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_zb_discover(uint16_t short_addr, uint8_t what, uint8_t endpoint, uint16_t token)
{
    uint8_t req[SRP_ZB_DISCOVER_LEN];
    size_t n = 0;
    srp_zb_discover_t m = {.short_addr = short_addr, .what = what, .endpoint = endpoint, .cluster = 0, .token = token};
    if (srp_zb_discover_put(req, sizeof(req), &m) == 0 || !srp_zb_discover_get(req, sizeof(req), &m)) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ZB_DISCOVER, req, sizeof(req), NULL, 0, &n, CALL_TIMEOUT_MS);
}

int radio_zb_zcl_read(uint16_t short_addr, uint8_t endpoint, uint16_t cluster, const uint16_t *attr, uint8_t n_attr,
                      uint16_t manuf, uint16_t token)
{
    uint8_t req[SRP_ZB_READ_FIXED_LEN + 2 * SRP_ZB_READ_MAX];
    size_t n = 0, len;
    srp_zb_read_t m = {.short_addr = short_addr, .endpoint = endpoint, .cluster = cluster, .n = n_attr, .manuf = manuf,
                       .token = token};
    if (!attr || n_attr < 1 || n_attr > SRP_ZB_READ_MAX) {
        return radio_refused_here();
    }
    memcpy(m.attr, attr, (size_t)n_attr * sizeof(uint16_t));
    len = srp_zb_read_put(req, sizeof(req), &m);
    if (len == 0 || !srp_zb_read_get(req, len, &m)) {
        return radio_refused_here();
    }
    return radio_call(SRP_T_ZB_ZCL_READ, req, len, NULL, 0, &n, CALL_TIMEOUT_MS);
}

void radio_zb_on_state(radio_zb_state_cb_t cb, void *ctx)
{
    s_state_ctx = ctx;
    s_state_cb = cb;
}

int radio_zb_scan_tok(uint8_t kind, uint32_t channel_mask, uint16_t dwell_ms, uint16_t token)
{
    uint8_t req[SRP_ZB_SCAN_REQ_TOK_LEN];
    size_t n = 0, len;
    srp_zb_scan_req_t m = {.kind = kind, .channel_mask = channel_mask, .dwell_ms = dwell_ms, .token = token};
    if (token == 0 || (len = srp_zb_scan_req_put(req, sizeof(req), &m)) == 0 || !srp_zb_scan_req_get(req, len, &m)) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    return radio_call(SRP_T_ZB_SCAN, req, len, NULL, 0, &n, CALL_TIMEOUT_MS);
}

void radio_zb_on_scan(radio_zb_scan_cb_t cb, void *ctx)
{
    s_scan_ctx = ctx;
    s_scan_cb = cb;
}

void radio_zb_on_link(radio_zb_link_cb_t cb, void *ctx)
{
    s_link_ctx = ctx;
    s_link_cb = cb;
}

void radio_zb_on_result(radio_zb_result_cb_t cb, void *ctx)
{
    s_result_ctx = ctx;
    s_result_cb = cb;
}

void radio_zb_on_permit(radio_zb_permit_cb_t cb, void *ctx)
{
    s_permit_ctx = ctx;
    s_permit_cb = cb;
}

void radio_zb_on_lqi(radio_zb_lqi_cb_t cb, void *ctx)
{
    s_lqi_ctx = ctx;
    s_lqi_cb = cb;
}

void radio_zb_on_discover(radio_zb_discover_cb_t cb, void *ctx)
{
    s_disc_ctx = ctx;
    s_disc_cb = cb;
}

void radio_zb_on_read(radio_zb_read_cb_t cb, void *ctx)
{
    s_read_ctx = ctx;
    s_read_cb = cb;
}

bool radio_zb_handle_event(const srp_frame_t *f)
{
    if (!(f->flags & SRP_F_EVENT)) {
        return false;
    }
    switch (f->type) {
    case SRP_T_ZB_STATE: {
        srp_zb_state_t st;
        if (s_state_cb && srp_zb_state_get(f->payload, f->len, &st)) {
            s_state_cb(s_state_ctx, &st);
        }
        return true;
    }
    case SRP_T_ZB_SCAN: {
        srp_zb_scan_ev_t ev;
        if (s_scan_cb && srp_zb_scan_ev_get(f->payload, f->len, &ev)) {
            s_scan_cb(s_scan_ctx, &ev);
        }
        return true;
    }
    case SRP_T_ZB_LINK: {
        srp_zb_link_ev_t ev;
        if (s_link_cb && srp_zb_link_ev_get(f->payload, f->len, &ev)) {
            s_link_cb(s_link_ctx, &ev);
        }
        return true;
    }
    case SRP_T_ZB_RESULT: {
        srp_zb_result_t r;
        if (s_result_cb && srp_zb_result_get(f->payload, f->len, &r)) {
            s_result_cb(s_result_ctx, &r);
        }
        return true;
    }
    case SRP_T_ZB_PERMIT: {
        uint8_t secs;
        if (s_permit_cb && srp_zb_permit_ev_get(f->payload, f->len, &secs)) {
            s_permit_cb(s_permit_ctx, secs);
        }
        return true;
    }
    case SRP_T_ZB_MGMT_LQI: {
        srp_zb_lqi_ev_t ev;
        if (s_lqi_cb && srp_zb_lqi_ev_get(f->payload, f->len, &ev)) {
            s_lqi_cb(s_lqi_ctx, &ev);
        }
        return true;
    }
    case SRP_T_ZB_DISCOVER: {
        srp_zb_disc_ev_t ev;
        if (s_disc_cb && srp_zb_disc_ev_get(f->payload, f->len, &ev)) {
            s_disc_cb(s_disc_ctx, &ev);
        }
        return true;
    }
    case SRP_T_ZB_ZCL_READ: {
        srp_zb_read_ev_t ev;
        if (s_read_cb && srp_zb_read_ev_get(f->payload, f->len, &ev)) {
            s_read_cb(s_read_ctx, &ev);
        }
        return true;
    }
    default:
        return false;
    }
}
