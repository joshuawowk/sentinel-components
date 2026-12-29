/* sapp_radio: typed calls for the FPV video mode (sapp_radio_fpv.h). */
#include <string.h>
#include "sapp_radio_fpv.h"
#include "radio_priv.h"

#define CALL_TIMEOUT_MS 500

static radio_fpv_part_cb_t s_part_cb;
static void *s_part_ctx;
static radio_fpv_air_cb_t s_air_cb;
static void *s_air_ctx;
static radio_fpv_scan_cb_t s_scan_cb;
static void *s_scan_ctx;

int radio_fpv_config(uint8_t channel, uint8_t flags, uint16_t air_id, uint8_t max_fps, srp_fpv_config_t *applied)
{
    uint8_t req[SRP_FPV_CONFIG_LEN];
    uint8_t rsp[SRP_FPV_CONFIG_LEN + 8];
    size_t n = 0;
    if (!srp_fpv_channel_ok(channel) || (flags & (uint8_t)~SRP_FPV_F_ALL)) {
        return radio_refused_here();
    }
    srp_fpv_config_t c = {.channel = channel, .flags = flags, .air_id = air_id, .max_fps = max_fps};
    size_t len = srp_fpv_config_put(req, sizeof(req), &c);
    int rc = radio_call(SRP_T_FPV_CONFIG, req, len, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_fpv_config_t got;
    if (!srp_fpv_config_get(rsp, n, &got)) {
        return SRP_E_REPLY;
    }
    if (applied) {
        *applied = got;
    }
    return SRP_OK;
}

int radio_fpv_stat(srp_fpv_stat_t *out)
{
    uint8_t rsp[SRP_FPV_STAT_LEN + 8];
    size_t n = 0;
    if (!out) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_FPV_STAT, NULL, 0, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && !srp_fpv_stat_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_fpv_scan(uint8_t bands, uint16_t dwell_ms, uint8_t *channels)
{
    uint8_t req[SRP_FPV_SCAN_LEN];
    uint8_t rsp[8];
    size_t n = 0;
    srp_fpv_scan_t sc = {.bands = bands, .dwell_ms = dwell_ms};
    size_t len = srp_fpv_scan_put(req, sizeof(req), &sc);
    srp_fpv_scan_t check;
    if (!srp_fpv_scan_get(req, len, &check)) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_FPV_SCAN, req, len, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    if (n < 1) {
        return SRP_E_REPLY;
    }
    if (channels) {
        *channels = rsp[0];
    }
    return SRP_OK;
}

void radio_fpv_on_part(radio_fpv_part_cb_t cb, void *ctx)
{
    s_part_ctx = ctx;
    s_part_cb = cb;
}

void radio_fpv_on_air(radio_fpv_air_cb_t cb, void *ctx)
{
    s_air_ctx = ctx;
    s_air_cb = cb;
}

void radio_fpv_on_scan(radio_fpv_scan_cb_t cb, void *ctx)
{
    s_scan_ctx = ctx;
    s_scan_cb = cb;
}

bool radio_fpv_handle_event(const srp_frame_t *f)
{
    if (!(f->flags & SRP_F_EVENT)) {
        return false;
    }
    switch (f->type) {
    case SRP_T_FPV_FRAME: {
        srp_fpv_part_t p;
        if (s_part_cb && srp_fpv_part_get(f->payload, f->len, &p)) {
            s_part_cb(s_part_ctx, &p);
        }
        return true;
    }
    case SRP_T_FPV_AIR: {
        srp_fpv_air_t a;
        if (s_air_cb && srp_fpv_air_get(f->payload, f->len, &a)) {
            s_air_cb(s_air_ctx, &a);
        }
        return true;
    }
    case SRP_T_FPV_SCAN: {
        srp_fpv_found_t found[SRP_FPV_FOUND_MAX];
        int n = srp_fpv_found_get(f->payload, f->len, found, SRP_FPV_FOUND_MAX);
        if (s_scan_cb && n >= 0) {
            s_scan_cb(s_scan_ctx, found, (size_t)n);
        }
        return true;
    }
    default:
        return false;
    }
}
