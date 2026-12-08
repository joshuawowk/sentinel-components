/* sapp_radio: typed calls for the BLE mode (sapp_radio_ble.h). */
#include <string.h>
#include "sapp_radio_ble.h"
#include "radio_priv.h"

#define CALL_TIMEOUT_MS 500
#define MESH_TIMEOUT_MS 6000        /* MESH_START reads the network from NVS (twice when fresh) and
                                       waits for provisioning to be enabled; MESH_STOP stores it */

static radio_ble_cbs_t s_cbs;
static void *s_ctx;

static int call_empty(uint8_t type, const void *req, size_t len, uint32_t timeout_ms)
{
    size_t n = 0;
    return radio_call(type, req, len, NULL, 0, &n, timeout_ms);
}

int radio_ble_scan(bool on, uint8_t flags, uint16_t duration_s, int8_t min_rssi)
{
    uint8_t req[SRP_BLE_SCAN_LEN];
    srp_ble_scan_t s = {.on = on ? 1 : 0, .flags = flags, .duration_s = duration_s, .min_rssi = min_rssi};
    size_t len = srp_ble_scan_put(req, sizeof(req), &s);
    if (len == 0) {
        return radio_refused_here();
    }
    return call_empty(SRP_T_BLE_SCAN, req, len, CALL_TIMEOUT_MS);
}

int radio_ble_connect(uint8_t addr_type, const uint8_t addr[SRP_BLE_ADDR_LEN], uint16_t timeout_ms, uint16_t mtu)
{
    uint8_t req[SRP_BLE_CONNECT_LEN];
    if (!addr) {
        return radio_refused_here();
    }
    srp_ble_connect_t c = {.addr_type = addr_type, .timeout_ms = timeout_ms, .mtu = mtu};
    memcpy(c.addr, addr, SRP_BLE_ADDR_LEN);
    size_t len = srp_ble_connect_put(req, sizeof(req), &c);
    if (len == 0) {
        return radio_refused_here();
    }
    return call_empty(SRP_T_BLE_CONNECT, req, len, CALL_TIMEOUT_MS);
}

int radio_ble_disconnect(void)
{
    return call_empty(SRP_T_BLE_DISCONNECT, NULL, 0, CALL_TIMEOUT_MS);
}

int radio_ble_discover(void)
{
    return call_empty(SRP_T_BLE_DISCOVER, NULL, 0, CALL_TIMEOUT_MS);
}

int radio_ble_read(uint16_t handle)
{
    uint8_t req[SRP_BLE_READ_REQ_LEN];
    size_t len = srp_ble_handle_put(req, sizeof(req), handle);
    return call_empty(SRP_T_BLE_READ, req, len, CALL_TIMEOUT_MS);
}

int radio_ble_write(uint16_t handle, uint8_t flags, const uint8_t *data, size_t len)
{
    uint8_t req[SRP_BLE_WRITE_REQ_HDR + SRP_BLE_ATTR_MAX];
    if (!data || len < 1 || len > SRP_BLE_ATTR_MAX) {
        return radio_refused_here();
    }
    srp_ble_value_t v = {.handle = handle, .flags = flags, .len = (uint16_t)len, .data = data};
    size_t n = srp_ble_write_put(req, sizeof(req), &v);
    if (n == 0) {
        return radio_refused_here();
    }
    return call_empty(SRP_T_BLE_WRITE, req, n, CALL_TIMEOUT_MS);
}

static int info_call(const uint8_t *req, size_t req_len, srp_ble_info_t *out)
{
    uint8_t rsp[SRP_BLE_INFO_LEN + 8];
    size_t n = 0;
    int rc = radio_call(SRP_T_BLE_INFO, req, req_len, rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && out && !srp_ble_info_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_ble_info(srp_ble_info_t *out)
{
    if (!out) {
        return radio_refused_here();
    }
    return info_call(NULL, 0, out);
}

int radio_ble_set_tx(int8_t dbm, srp_ble_info_t *out)
{
    if (dbm < SRP_BLE_TX_MIN_DBM || dbm > SRP_BLE_TX_MAX_DBM) {
        return radio_refused_here();
    }
    uint8_t req[1] = {(uint8_t)dbm};
    return info_call(req, sizeof(req), out);
}

int radio_ble_mesh_start(uint16_t own_addr, uint8_t flags, srp_mesh_started_t *out)
{
    uint8_t req[SRP_MESH_START_LEN];
    uint8_t rsp[SRP_MESH_STARTED_LEN + 8];
    size_t n = 0;
    srp_mesh_start_t s = {.own_addr = own_addr, .flags = flags};
    size_t len = srp_mesh_start_put(req, sizeof(req), &s);
    if (len == 0) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_MESH_START, req, len, rsp, sizeof(rsp), &n, MESH_TIMEOUT_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    srp_mesh_started_t m;
    if (!srp_mesh_started_get(rsp, n, &m)) {
        return SRP_E_REPLY;
    }
    if (out) {
        *out = m;
    }
    return SRP_OK;
}

int radio_ble_mesh_stop(uint8_t flags)
{
    if (flags & ~SRP_BLE_MESH_ERASE) {
        return radio_refused_here();
    }
    uint8_t req[1] = {flags};
    return call_empty(SRP_T_MESH_STOP, req, sizeof(req), MESH_TIMEOUT_MS);
}

int radio_ble_mesh_prov(const srp_mesh_prov_t *dev)
{
    uint8_t req[SRP_MESH_PROV_LEN];
    if (!dev) {
        return radio_refused_here();
    }
    size_t len = srp_mesh_prov_put(req, sizeof(req), dev);
    if (len == 0) {
        return radio_refused_here();
    }
    return call_empty(SRP_T_MESH_PROV, req, len, CALL_TIMEOUT_MS);
}

int radio_ble_mesh_nodes(uint16_t first, srp_mesh_node_t *out, size_t max, uint16_t *total, size_t *count)
{
    uint8_t req[2];
    uint8_t rsp[SRP_MAX_PAYLOAD];
    size_t n = 0;
    if ((max && !out) || !count) {
        return radio_refused_here();
    }
    *count = 0;
    srp_put16(req, first);
    int rc = radio_call(SRP_T_MESH_NODES, req, sizeof(req), rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc != SRP_OK) {
        return rc;
    }
    if (n < SRP_MESH_NODES_HDR || n < SRP_MESH_NODES_HDR + (size_t)rsp[2] * SRP_MESH_NODE_LEN) {
        return SRP_E_REPLY;
    }
    if (total) {
        *total = srp_get16(rsp);
    }
    size_t k = rsp[2] < max ? rsp[2] : max;
    for (size_t i = 0; i < k; i++) {
        srp_mesh_node_get(rsp + SRP_MESH_NODES_HDR + i * SRP_MESH_NODE_LEN, SRP_MESH_NODE_LEN, &out[i]);
    }
    *count = k;
    return SRP_OK;
}

static int mesh_req(uint8_t type, uint8_t op, uint16_t dst, uint16_t app_idx, const uint8_t *params, size_t plen,
                    bool with_app)
{
    uint8_t req[SRP_MESH_MSG_REQ_HDR + SRP_MESH_PARAMS_MAX];
    if (plen > SRP_MESH_PARAMS_MAX || (plen && !params)) {
        return radio_refused_here();
    }
    srp_mesh_req_t r = {.op = op, .dst = dst, .app_idx = app_idx, .plen = (uint8_t)plen};
    if (plen) {
        memcpy(r.params, params, plen);
    }
    size_t len = srp_mesh_req_put(req, sizeof(req), &r, with_app);
    if (len == 0) {
        return radio_refused_here();
    }
    return call_empty(type, req, len, CALL_TIMEOUT_MS);
}

int radio_ble_mesh_cfg(uint8_t op, uint16_t dst, const uint8_t *params, size_t plen)
{
    return mesh_req(SRP_T_MESH_CFG, op, dst, 0, params, plen, false);
}

int radio_ble_mesh_msg(uint8_t op, uint16_t dst, uint16_t app_idx, const uint8_t *params, size_t plen)
{
    return mesh_req(SRP_T_MESH_MSG, op, dst, app_idx, params, plen, true);
}

int radio_ble_mesh_keys(srp_mesh_keys_t *out)
{
    uint8_t req[1] = {SRP_MESH_ADMIN_KEYS};
    uint8_t rsp[SRP_MESH_KEYS_LEN + 8];
    size_t n = 0;
    if (!out) {
        return radio_refused_here();
    }
    int rc = radio_call(SRP_T_MESH_ADMIN, req, sizeof(req), rsp, sizeof(rsp), &n, CALL_TIMEOUT_MS);
    if (rc == SRP_OK && !srp_mesh_keys_get(rsp, n, out)) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int radio_ble_mesh_node_del(uint16_t unicast)
{
    if (unicast == 0 || unicast > 0x7FFF) {
        return radio_refused_here();
    }
    uint8_t req[3] = {SRP_MESH_ADMIN_NODE_DEL};
    srp_put16(req + 1, unicast);
    return call_empty(SRP_T_MESH_ADMIN, req, sizeof(req), CALL_TIMEOUT_MS);
}

void radio_ble_on_events(const radio_ble_cbs_t *cbs, void *ctx)
{
    s_ctx = ctx;
    if (cbs) {
        s_cbs = *cbs;
    } else {
        memset(&s_cbs, 0, sizeof(s_cbs));
    }
}

bool radio_ble_handle_event(const srp_frame_t *f)
{
    if (!(f->flags & SRP_F_EVENT) || f->type < SRP_T_BLE_SCAN || f->type > SRP_T_MESH_ADMIN) {
        return false;
    }
    const uint8_t *p = f->payload;
    size_t n = f->len;
    switch (f->type) {
    case SRP_T_BLE_SCAN: {
        srp_ble_scan_ev_t e;
        if (s_cbs.scan && srp_ble_scan_ev_get(p, n, &e)) {
            s_cbs.scan(s_ctx, &e);
        }
        return true;
    }
    case SRP_T_BLE_CONN: {
        srp_ble_conn_t c;
        if (s_cbs.conn && srp_ble_conn_get(p, n, &c)) {
            s_cbs.conn(s_ctx, &c);
        }
        return true;
    }
    case SRP_T_BLE_DISCOVER: {
        srp_ble_attr_t a;
        if (s_cbs.attr && srp_ble_attr_get(p, n, &a)) {
            s_cbs.attr(s_ctx, &a);
        }
        return true;
    }
    case SRP_T_BLE_READ: {
        srp_ble_value_t v;
        if (s_cbs.read && srp_ble_read_ev_get(p, n, &v)) {
            s_cbs.read(s_ctx, &v);
        }
        return true;
    }
    case SRP_T_BLE_WRITE: {
        srp_ble_value_t v;
        if (s_cbs.write && srp_ble_write_ev_get(p, n, &v)) {
            s_cbs.write(s_ctx, &v);
        }
        return true;
    }
    case SRP_T_BLE_NOTIFY: {
        srp_ble_value_t v;
        if (s_cbs.notify && srp_ble_notify_get(p, n, &v)) {
            s_cbs.notify(s_ctx, &v);
        }
        return true;
    }
    case SRP_T_MESH_UNPROV: {
        srp_mesh_unprov_t u;
        if (s_cbs.unprov && srp_mesh_unprov_get(p, n, &u)) {
            s_cbs.unprov(s_ctx, &u);
        }
        return true;
    }
    case SRP_T_MESH_PROV: {
        srp_mesh_prov_ev_t e;
        if (s_cbs.prov && srp_mesh_prov_ev_get(p, n, &e)) {
            s_cbs.prov(s_ctx, &e);
        }
        return true;
    }
    case SRP_T_MESH_CFG: {
        srp_mesh_ev_t e;
        if (s_cbs.cfg && srp_mesh_ev_get(p, n, &e, false)) {
            s_cbs.cfg(s_ctx, &e);
        }
        return true;
    }
    case SRP_T_MESH_MSG: {
        srp_mesh_ev_t e;
        if (s_cbs.msg && srp_mesh_ev_get(p, n, &e, true)) {
            s_cbs.msg(s_ctx, &e);
        }
        return true;
    }
    default:
        return false;       /* BLE_INFO, MESH_START, MESH_STOP, MESH_NODES, MESH_ADMIN send no events */
    }
}
