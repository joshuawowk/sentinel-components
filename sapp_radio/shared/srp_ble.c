/* Payload codecs and helpers of the BLE mode (srp_ble.h). Plain C, no ESP-IDF. */
#include <string.h>
#include "srp_ble.h"

#define ADDR_TYPE_MAX   1u          /* 0 public, 1 random */
#define PDU_MAX         4u          /* SCAN_RSP */
#define MTU_MIN         23u
#define MTU_MAX         517u
#define UNICAST_MAX     0x7FFFu

static bool uuid_len_ok(uint8_t kind, uint8_t uuid_len)
{
    if (kind == SRP_BLE_ATTR_DONE) {
        return uuid_len == 0;
    }
    return uuid_len == 2 || uuid_len == 16;
}

static bool bearer_ok(uint8_t bearer)
{
    return bearer == SRP_BLE_BEARER_ADV || bearer == SRP_BLE_BEARER_GATT;
}

/* ---- GATT ---- */

size_t srp_ble_scan_put(uint8_t *out, size_t cap, const srp_ble_scan_t *s)
{
    if (s->on > 1 || (s->flags & ~(SRP_BLE_SCAN_ACTIVE | SRP_BLE_SCAN_ALL)) || cap < SRP_BLE_SCAN_LEN) {
        return 0;
    }
    out[0] = s->on;
    out[1] = s->flags;
    srp_put16(out + 2, s->duration_s);
    out[4] = (uint8_t)s->min_rssi;
    return SRP_BLE_SCAN_LEN;
}

bool srp_ble_scan_get(const uint8_t *in, size_t len, srp_ble_scan_t *s)
{
    if (len < SRP_BLE_SCAN_LEN || in[0] > 1 || (in[1] & ~(SRP_BLE_SCAN_ACTIVE | SRP_BLE_SCAN_ALL))) {
        return false;
    }
    s->on = in[0];
    s->flags = in[1];
    s->duration_s = srp_get16(in + 2);
    s->min_rssi = (int8_t)in[4];
    return true;
}

#define SCAN_REPORT_HDR 11u     /* kind, addr type, addr, RSSI, PDU, length */
#define SCAN_DONE_LEN   10u     /* kind, reason, sent, dropped */

size_t srp_ble_scan_ev_put(uint8_t *out, size_t cap, const srp_ble_scan_ev_t *e)
{
    if (e->kind == SRP_BLE_SCAN_EV_REPORT) {
        if (e->addr_type > ADDR_TYPE_MAX || e->pdu > PDU_MAX || e->len > SRP_BLE_ADV_MAX ||
            cap < SCAN_REPORT_HDR + (size_t)e->len) {
            return 0;
        }
        out[0] = e->kind;
        out[1] = e->addr_type;
        memcpy(out + 2, e->addr, SRP_BLE_ADDR_LEN);
        out[8] = (uint8_t)e->rssi;
        out[9] = e->pdu;
        out[10] = e->len;
        memcpy(out + SCAN_REPORT_HDR, e->data, e->len);
        return SCAN_REPORT_HDR + (size_t)e->len;
    }
    if (e->kind == SRP_BLE_SCAN_EV_DONE) {
        if (e->reason > SRP_BLE_SCAN_END_FAILED || cap < SCAN_DONE_LEN) {
            return 0;
        }
        out[0] = e->kind;
        out[1] = e->reason;
        srp_put32(out + 2, e->sent);
        srp_put32(out + 6, e->dropped);
        return SCAN_DONE_LEN;
    }
    return 0;
}

bool srp_ble_scan_ev_get(const uint8_t *in, size_t len, srp_ble_scan_ev_t *e)
{
    if (len < 1) {
        return false;
    }
    if (in[0] == SRP_BLE_SCAN_EV_REPORT) {
        if (len < SCAN_REPORT_HDR || in[1] > ADDR_TYPE_MAX || in[9] > PDU_MAX || in[10] > SRP_BLE_ADV_MAX ||
            len < SCAN_REPORT_HDR + (size_t)in[10]) {
            return false;
        }
        memset(e, 0, sizeof(*e));
        e->kind = in[0];
        e->addr_type = in[1];
        memcpy(e->addr, in + 2, SRP_BLE_ADDR_LEN);
        e->rssi = (int8_t)in[8];
        e->pdu = in[9];
        e->len = in[10];
        memcpy(e->data, in + SCAN_REPORT_HDR, in[10]);
        return true;
    }
    if (in[0] == SRP_BLE_SCAN_EV_DONE) {
        if (len < SCAN_DONE_LEN || in[1] > SRP_BLE_SCAN_END_FAILED) {
            return false;
        }
        memset(e, 0, sizeof(*e));
        e->kind = in[0];
        e->reason = in[1];
        e->sent = srp_get32(in + 2);
        e->dropped = srp_get32(in + 6);
        return true;
    }
    return false;
}

static bool mtu_req_ok(uint16_t mtu)
{
    return mtu == 0 || (mtu >= MTU_MIN && mtu <= MTU_MAX);
}

size_t srp_ble_connect_put(uint8_t *out, size_t cap, const srp_ble_connect_t *c)
{
    if (c->addr_type > ADDR_TYPE_MAX || !mtu_req_ok(c->mtu) || cap < SRP_BLE_CONNECT_LEN) {
        return 0;
    }
    out[0] = c->addr_type;
    memcpy(out + 1, c->addr, SRP_BLE_ADDR_LEN);
    srp_put16(out + 7, c->timeout_ms);
    srp_put16(out + 9, c->mtu);
    return SRP_BLE_CONNECT_LEN;
}

bool srp_ble_connect_get(const uint8_t *in, size_t len, srp_ble_connect_t *c)
{
    if (len < SRP_BLE_CONNECT_LEN || in[0] > ADDR_TYPE_MAX || !mtu_req_ok(srp_get16(in + 9))) {
        return false;
    }
    c->addr_type = in[0];
    memcpy(c->addr, in + 1, SRP_BLE_ADDR_LEN);
    c->timeout_ms = srp_get16(in + 7);
    c->mtu = srp_get16(in + 9);
    return true;
}

/* A connected link has an MTU in range; the other states carry whatever was last known. */
static bool conn_ok(uint8_t state, uint8_t addr_type, uint16_t mtu)
{
    if (state > SRP_BLE_CONN_FAILED || addr_type > ADDR_TYPE_MAX) {
        return false;
    }
    return state != SRP_BLE_CONN_UP || (mtu >= MTU_MIN && mtu <= MTU_MAX);
}

size_t srp_ble_conn_put(uint8_t *out, size_t cap, const srp_ble_conn_t *c)
{
    if (!conn_ok(c->state, c->addr_type, c->mtu) || cap < SRP_BLE_CONN_LEN) {
        return 0;
    }
    out[0] = c->state;
    out[1] = c->reason;
    srp_put16(out + 2, c->handle);
    srp_put16(out + 4, c->mtu);
    out[6] = c->addr_type;
    memcpy(out + 7, c->addr, SRP_BLE_ADDR_LEN);
    return SRP_BLE_CONN_LEN;
}

bool srp_ble_conn_get(const uint8_t *in, size_t len, srp_ble_conn_t *c)
{
    if (len < SRP_BLE_CONN_LEN || !conn_ok(in[0], in[6], srp_get16(in + 4))) {
        return false;
    }
    c->state = in[0];
    c->reason = in[1];
    c->handle = srp_get16(in + 2);
    c->mtu = srp_get16(in + 4);
    c->addr_type = in[6];
    memcpy(c->addr, in + 7, SRP_BLE_ADDR_LEN);
    return true;
}

size_t srp_ble_attr_put(uint8_t *out, size_t cap, const srp_ble_attr_t *a)
{
    if (a->kind > SRP_BLE_ATTR_DSC || !uuid_len_ok(a->kind, a->uuid_len) || cap < SRP_BLE_ATTR_LEN) {
        return 0;
    }
    out[0] = a->kind;
    out[1] = a->status;
    srp_put16(out + 2, a->handle);
    srp_put16(out + 4, a->handle2);
    out[6] = a->props;
    out[7] = a->uuid_len;
    memset(out + 8, 0, 16);
    memcpy(out + 8, a->uuid, a->uuid_len);
    return SRP_BLE_ATTR_LEN;
}

bool srp_ble_attr_get(const uint8_t *in, size_t len, srp_ble_attr_t *a)
{
    if (len < SRP_BLE_ATTR_LEN || in[0] > SRP_BLE_ATTR_DSC || !uuid_len_ok(in[0], in[7])) {
        return false;
    }
    memset(a, 0, sizeof(*a));
    a->kind = in[0];
    a->status = in[1];
    a->handle = srp_get16(in + 2);
    a->handle2 = srp_get16(in + 4);
    a->props = in[6];
    a->uuid_len = in[7];
    memcpy(a->uuid, in + 8, in[7]);
    return true;
}

size_t srp_ble_handle_put(uint8_t *out, size_t cap, uint16_t handle)
{
    if (cap < SRP_BLE_READ_REQ_LEN) {
        return 0;
    }
    srp_put16(out, handle);
    return SRP_BLE_READ_REQ_LEN;
}

bool srp_ble_handle_get(const uint8_t *in, size_t len, uint16_t *handle)
{
    if (len < SRP_BLE_READ_REQ_LEN) {
        return false;
    }
    *handle = srp_get16(in);
    return true;
}

/* handle, u8 field, u16 length, data: BLE_READ events (the field is the status) and BLE_NOTIFY
 * events (the kind). */
static size_t value_put(uint8_t *out, size_t cap, uint16_t handle, uint8_t b, const srp_ble_value_t *v)
{
    if (v->len > SRP_BLE_ATTR_MAX || (v->len && !v->data) || cap < SRP_BLE_READ_EV_HDR + (size_t)v->len) {
        return 0;
    }
    srp_put16(out, handle);
    out[2] = b;
    srp_put16(out + 3, v->len);
    if (v->len) {
        memcpy(out + SRP_BLE_READ_EV_HDR, v->data, v->len);
    }
    return SRP_BLE_READ_EV_HDR + (size_t)v->len;
}

static bool value_get(const uint8_t *in, size_t len, srp_ble_value_t *v)
{
    if (len < SRP_BLE_READ_EV_HDR) {
        return false;
    }
    uint16_t n = srp_get16(in + 3);
    if (n > SRP_BLE_ATTR_MAX || len < SRP_BLE_READ_EV_HDR + (size_t)n) {
        return false;
    }
    memset(v, 0, sizeof(*v));
    v->handle = srp_get16(in);
    v->len = n;
    v->data = in + SRP_BLE_READ_EV_HDR;
    return true;
}

size_t srp_ble_read_ev_put(uint8_t *out, size_t cap, const srp_ble_value_t *v)
{
    return value_put(out, cap, v->handle, v->status, v);
}

bool srp_ble_read_ev_get(const uint8_t *in, size_t len, srp_ble_value_t *v)
{
    if (!value_get(in, len, v)) {
        return false;
    }
    v->status = in[2];
    return true;
}

size_t srp_ble_write_put(uint8_t *out, size_t cap, const srp_ble_value_t *v)
{
    if (v->len == 0 || v->len > SRP_BLE_ATTR_MAX || !v->data || (v->flags & ~SRP_BLE_WRITE_NO_RSP) ||
        cap < SRP_BLE_WRITE_REQ_HDR + (size_t)v->len) {
        return 0;
    }
    srp_put16(out, v->handle);
    out[2] = v->flags;
    memcpy(out + SRP_BLE_WRITE_REQ_HDR, v->data, v->len);
    return SRP_BLE_WRITE_REQ_HDR + (size_t)v->len;
}

bool srp_ble_write_get(const uint8_t *in, size_t len, srp_ble_value_t *v)
{
    if (len <= SRP_BLE_WRITE_REQ_HDR || len > SRP_BLE_WRITE_REQ_HDR + SRP_BLE_ATTR_MAX ||
        (in[2] & ~SRP_BLE_WRITE_NO_RSP)) {
        return false;
    }
    memset(v, 0, sizeof(*v));
    v->handle = srp_get16(in);
    v->flags = in[2];
    v->len = (uint16_t)(len - SRP_BLE_WRITE_REQ_HDR);
    v->data = in + SRP_BLE_WRITE_REQ_HDR;
    return true;
}

size_t srp_ble_write_ev_put(uint8_t *out, size_t cap, const srp_ble_value_t *v)
{
    if (cap < SRP_BLE_WRITE_EV_LEN) {
        return 0;
    }
    srp_put16(out, v->handle);
    out[2] = v->status;
    return SRP_BLE_WRITE_EV_LEN;
}

bool srp_ble_write_ev_get(const uint8_t *in, size_t len, srp_ble_value_t *v)
{
    if (len < SRP_BLE_WRITE_EV_LEN) {
        return false;
    }
    memset(v, 0, sizeof(*v));
    v->handle = srp_get16(in);
    v->status = in[2];
    return true;
}

size_t srp_ble_notify_put(uint8_t *out, size_t cap, const srp_ble_value_t *v)
{
    if (v->flags > 1) {
        return 0;
    }
    return value_put(out, cap, v->handle, v->flags, v);
}

bool srp_ble_notify_get(const uint8_t *in, size_t len, srp_ble_value_t *v)
{
    if (len < SRP_BLE_NOTIFY_HDR || in[2] > 1 || !value_get(in, len, v)) {
        return false;
    }
    v->flags = in[2];
    return true;
}

size_t srp_ble_info_put(uint8_t *out, size_t cap, const srp_ble_info_t *i)
{
    if (cap < SRP_BLE_INFO_LEN) {
        return 0;
    }
    memcpy(out, i->addr, SRP_BLE_ADDR_LEN);
    out[6] = i->flags;
    out[7] = (uint8_t)i->tx_dbm;
    srp_put16(out + 8, i->conn_handle);
    srp_put16(out + 10, i->mtu);
    out[12] = i->peer_type;
    memcpy(out + 13, i->peer, SRP_BLE_ADDR_LEN);
    srp_put32(out + 19, i->sent);
    srp_put32(out + 23, i->dropped);
    return SRP_BLE_INFO_LEN;
}

bool srp_ble_info_get(const uint8_t *in, size_t len, srp_ble_info_t *i)
{
    if (len < SRP_BLE_INFO_LEN) {
        return false;
    }
    memcpy(i->addr, in, SRP_BLE_ADDR_LEN);
    i->flags = in[6];
    i->tx_dbm = (int8_t)in[7];
    i->conn_handle = srp_get16(in + 8);
    i->mtu = srp_get16(in + 10);
    i->peer_type = in[12];
    memcpy(i->peer, in + 13, SRP_BLE_ADDR_LEN);
    i->sent = srp_get32(in + 19);
    i->dropped = srp_get32(in + 23);
    return true;
}

/* ---- mesh ---- */

size_t srp_mesh_start_put(uint8_t *out, size_t cap, const srp_mesh_start_t *s)
{
    if (s->own_addr > UNICAST_MAX || (s->flags & ~SRP_BLE_MESH_FRESH) || cap < SRP_MESH_START_LEN) {
        return 0;
    }
    srp_put16(out, s->own_addr);
    out[2] = s->flags;
    return SRP_MESH_START_LEN;
}

bool srp_mesh_start_get(const uint8_t *in, size_t len, srp_mesh_start_t *s)
{
    if (len < SRP_MESH_START_LEN || srp_get16(in) > UNICAST_MAX || (in[2] & ~SRP_BLE_MESH_FRESH)) {
        return false;
    }
    s->own_addr = srp_get16(in);
    s->flags = in[2];
    return true;
}

size_t srp_mesh_started_put(uint8_t *out, size_t cap, const srp_mesh_started_t *s)
{
    if (cap < SRP_MESH_STARTED_LEN) {
        return 0;
    }
    srp_put16(out, s->own_addr);
    srp_put16(out + 2, s->nodes);
    srp_put32(out + 4, s->iv_index);
    return SRP_MESH_STARTED_LEN;
}

bool srp_mesh_started_get(const uint8_t *in, size_t len, srp_mesh_started_t *s)
{
    if (len < SRP_MESH_STARTED_LEN) {
        return false;
    }
    s->own_addr = srp_get16(in);
    s->nodes = srp_get16(in + 2);
    s->iv_index = srp_get32(in + 4);
    return true;
}

size_t srp_mesh_unprov_put(uint8_t *out, size_t cap, const srp_mesh_unprov_t *u)
{
    if (u->addr_type > ADDR_TYPE_MAX || !bearer_ok(u->bearer) || cap < SRP_MESH_UNPROV_LEN) {
        return 0;
    }
    memcpy(out, u->uuid, 16);
    memcpy(out + 16, u->addr, SRP_BLE_ADDR_LEN);
    out[22] = u->addr_type;
    srp_put16(out + 23, u->oob);
    out[25] = u->bearer;
    out[26] = (uint8_t)u->rssi;
    return SRP_MESH_UNPROV_LEN;
}

bool srp_mesh_unprov_get(const uint8_t *in, size_t len, srp_mesh_unprov_t *u)
{
    if (len < SRP_MESH_UNPROV_LEN || in[22] > ADDR_TYPE_MAX || !bearer_ok(in[25])) {
        return false;
    }
    memcpy(u->uuid, in, 16);
    memcpy(u->addr, in + 16, SRP_BLE_ADDR_LEN);
    u->addr_type = in[22];
    u->oob = srp_get16(in + 23);
    u->bearer = in[25];
    u->rssi = (int8_t)in[26];
    return true;
}

size_t srp_mesh_prov_put(uint8_t *out, size_t cap, const srp_mesh_prov_t *p)
{
    if (p->addr_type > ADDR_TYPE_MAX || !bearer_ok(p->bearer) || p->unicast > UNICAST_MAX || cap < SRP_MESH_PROV_LEN) {
        return 0;
    }
    memcpy(out, p->uuid, 16);
    memcpy(out + 16, p->addr, SRP_BLE_ADDR_LEN);
    out[22] = p->addr_type;
    out[23] = p->bearer;
    srp_put16(out + 24, p->unicast);
    srp_put16(out + 26, p->oob);
    return SRP_MESH_PROV_LEN;
}

bool srp_mesh_prov_get(const uint8_t *in, size_t len, srp_mesh_prov_t *p)
{
    if (len < SRP_MESH_PROV_LEN || in[22] > ADDR_TYPE_MAX || !bearer_ok(in[23]) || srp_get16(in + 24) > UNICAST_MAX) {
        return false;
    }
    memcpy(p->uuid, in, 16);
    memcpy(p->addr, in + 16, SRP_BLE_ADDR_LEN);
    p->addr_type = in[22];
    p->bearer = in[23];
    p->unicast = srp_get16(in + 24);
    p->oob = srp_get16(in + 26);
    return true;
}

size_t srp_mesh_prov_ev_put(uint8_t *out, size_t cap, const srp_mesh_prov_ev_t *e)
{
    if (e->status > SRP_BLE_PROV_TIMEOUT || cap < SRP_MESH_PROV_EV_LEN) {
        return 0;
    }
    memcpy(out, e->uuid, 16);
    out[16] = e->status;
    srp_put16(out + 17, e->unicast);
    out[19] = e->elements;
    return SRP_MESH_PROV_EV_LEN;
}

bool srp_mesh_prov_ev_get(const uint8_t *in, size_t len, srp_mesh_prov_ev_t *e)
{
    if (len < SRP_MESH_PROV_EV_LEN || in[16] > SRP_BLE_PROV_TIMEOUT) {
        return false;
    }
    memcpy(e->uuid, in, 16);
    e->status = in[16];
    e->unicast = srp_get16(in + 17);
    e->elements = in[19];
    return true;
}

size_t srp_mesh_node_put(uint8_t *out, size_t cap, const srp_mesh_node_t *n)
{
    if (cap < SRP_MESH_NODE_LEN) {
        return 0;
    }
    srp_put16(out, n->unicast);
    out[2] = n->elements;
    out[3] = n->flags;
    memcpy(out + 4, n->uuid, 16);
    srp_put16(out + 20, n->net_idx);
    memcpy(out + 22, n->dev_key_hint, 2);
    return SRP_MESH_NODE_LEN;
}

bool srp_mesh_node_get(const uint8_t *in, size_t len, srp_mesh_node_t *n)
{
    if (len < SRP_MESH_NODE_LEN) {
        return false;
    }
    n->unicast = srp_get16(in);
    n->elements = in[2];
    n->flags = in[3];
    memcpy(n->uuid, in + 4, 16);
    n->net_idx = srp_get16(in + 20);
    memcpy(n->dev_key_hint, in + 22, 2);
    return true;
}

int srp_mesh_cfg_params_len(uint8_t op)
{
    switch (op) {
    case SRP_MESH_CFG_COMP_GET:
    case SRP_MESH_CFG_NODE_RESET:
        return 0;
    case SRP_MESH_CFG_APPKEY_ADD:
        return 4;
    case SRP_MESH_CFG_MODEL_APP_BIND:
    case SRP_MESH_CFG_MODEL_SUB_ADD:
    case SRP_MESH_CFG_MODEL_SUB_DEL:
        return 8;
    case SRP_MESH_CFG_MODEL_PUB_SET:
        return 13;
    case SRP_MESH_CFG_TTL_SET:
        return 1;
    case SRP_MESH_CFG_MODEL_PUB_GET:
    case SRP_MESH_CFG_MODEL_SUB_GET:
        return 6;
    default:
        return -1;
    }
}

int srp_mesh_msg_params_len(uint8_t op)
{
    switch (op) {
    case SRP_MESH_MSG_ONOFF_GET:
        return 0;
    case SRP_MESH_MSG_ONOFF_SET:
    case SRP_MESH_MSG_ONOFF_SET_UNACK:
    case SRP_MESH_MSG_HEALTH_ATTENTION_SET:
        return 1;
    case SRP_MESH_MSG_HEALTH_FAULT_GET:
    case SRP_MESH_MSG_HEALTH_FAULT_CLEAR:
        return 2;
    case SRP_MESH_MSG_HEALTH_FAULT_TEST:
        return 3;
    default:                    /* (HEALTH_CURRENT is an event, never a request) */
        return -1;
    }
}

/* Configuration messages go to a node's unicast address; Health and OnOff messages to a unicast
 * or group address (never the unassigned address 0). */
static bool req_head_ok(uint8_t op, uint16_t dst, bool with_app, int *plen)
{
    *plen = with_app ? srp_mesh_msg_params_len(op) : srp_mesh_cfg_params_len(op);
    if (*plen < 0 || dst == 0) {
        return false;
    }
    return with_app || dst <= UNICAST_MAX;
}

size_t srp_mesh_req_put(uint8_t *out, size_t cap, const srp_mesh_req_t *r, bool with_app)
{
    int plen;
    size_t hdr = with_app ? SRP_MESH_MSG_REQ_HDR : SRP_MESH_CFG_REQ_HDR;
    if (!req_head_ok(r->op, r->dst, with_app, &plen) || r->plen != (uint8_t)plen || cap < hdr + (size_t)plen) {
        return 0;
    }
    out[0] = r->op;
    srp_put16(out + 1, r->dst);
    if (with_app) {
        srp_put16(out + 3, r->app_idx);
    }
    memcpy(out + hdr, r->params, (size_t)plen);
    return hdr + (size_t)plen;
}

bool srp_mesh_req_get(const uint8_t *in, size_t len, srp_mesh_req_t *r, bool with_app)
{
    int plen;
    size_t hdr = with_app ? SRP_MESH_MSG_REQ_HDR : SRP_MESH_CFG_REQ_HDR;
    if (len < hdr || !req_head_ok(in[0], srp_get16(in + 1), with_app, &plen) || len < hdr + (size_t)plen) {
        return false;
    }
    memset(r, 0, sizeof(*r));
    r->op = in[0];
    r->dst = srp_get16(in + 1);
    if (with_app) {
        r->app_idx = srp_get16(in + 3);
    }
    r->plen = (uint8_t)plen;
    memcpy(r->params, in + hdr, (size_t)plen);
    return true;
}

size_t srp_mesh_ev_put(uint8_t *out, size_t cap, const srp_mesh_ev_t *e, bool with_flags)
{
    size_t hdr = with_flags ? SRP_MESH_MSG_EV_HDR : SRP_MESH_CFG_EV_HDR;
    if ((e->len && !e->data) || cap < hdr + (size_t)e->len) {
        return 0;
    }
    out[0] = e->op;
    srp_put16(out + 1, e->src);
    out[3] = e->status;
    size_t at = 4;
    if (with_flags) {
        out[at++] = e->flags;
    }
    srp_put16(out + at, e->len);
    if (e->len) {
        memcpy(out + hdr, e->data, e->len);
    }
    return hdr + (size_t)e->len;
}

bool srp_mesh_ev_get(const uint8_t *in, size_t len, srp_mesh_ev_t *e, bool with_flags)
{
    size_t hdr = with_flags ? SRP_MESH_MSG_EV_HDR : SRP_MESH_CFG_EV_HDR;
    if (len < hdr) {
        return false;
    }
    uint16_t n = srp_get16(in + hdr - 2);
    if (len < hdr + (size_t)n) {
        return false;
    }
    memset(e, 0, sizeof(*e));
    e->op = in[0];
    e->src = srp_get16(in + 1);
    e->status = in[3];
    if (with_flags) {
        e->flags = in[4];
    }
    e->len = n;
    e->data = in + hdr;
    return true;
}

size_t srp_mesh_keys_put(uint8_t *out, size_t cap, const srp_mesh_keys_t *k)
{
    if (cap < SRP_MESH_KEYS_LEN) {
        return 0;
    }
    memcpy(out, k->net_key, 16);
    memcpy(out + 16, k->app_key, 16);
    srp_put32(out + 32, k->iv_index);
    srp_put16(out + 36, k->own_addr);
    return SRP_MESH_KEYS_LEN;
}

bool srp_mesh_keys_get(const uint8_t *in, size_t len, srp_mesh_keys_t *k)
{
    if (len < SRP_MESH_KEYS_LEN) {
        return false;
    }
    memcpy(k->net_key, in, 16);
    memcpy(k->app_key, in + 16, 16);
    k->iv_index = srp_get32(in + 32);
    k->own_addr = srp_get16(in + 36);
    return true;
}

/* ---- advertising data ---- */

/* Walk the AD structures: calls fn for each until it returns true (then this returns true).
 * Stops at a zero length byte (the rest is padding) and at a structure that runs past the end
 * (malformed: *bad is set). */
typedef bool (*ad_fn_t)(uint8_t type, const uint8_t *val, size_t val_len, void *arg);

static bool ad_walk(const uint8_t *data, size_t len, ad_fn_t fn, void *arg, bool *bad)
{
    size_t i = 0;
    *bad = false;
    if (!data) {
        return false;
    }
    while (i < len) {
        size_t l = data[i];
        if (l == 0) {
            return false;
        }
        if (i + 1 + l > len) {
            *bad = true;
            return false;
        }
        if (fn(data[i + 1], data + i + 2, l - 1, arg)) {
            return true;
        }
        i += 1 + l;
    }
    return false;
}

typedef struct {
    uint8_t type;
    const uint8_t *val;
    size_t len;
} ad_find_t;

static bool find_fn(uint8_t type, const uint8_t *val, size_t val_len, void *arg)
{
    ad_find_t *f = arg;
    if (type != f->type) {
        return false;
    }
    f->val = val;
    f->len = val_len;
    return true;
}

const uint8_t *srp_ble_ad_find(const uint8_t *data, size_t len, uint8_t type, size_t *out_len)
{
    ad_find_t f = {.type = type};
    bool bad;
    if (!ad_walk(data, len, find_fn, &f, &bad)) {
        return NULL;
    }
    if (out_len) {
        *out_len = f.len;
    }
    return f.val;
}

void srp_ble_ad_name(const uint8_t *data, size_t len, char *out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    size_t n = 0;
    const uint8_t *name = srp_ble_ad_find(data, len, 0x09, &n);
    if (!name) {
        name = srp_ble_ad_find(data, len, 0x08, &n);
    }
    if (!name) {
        n = 0;
    }
    if (n > cap - 1) {
        n = cap - 1;
    }
    if (n) {
        memcpy(out, name, n);
    }
    out[n] = '\0';
}

typedef struct {
    const uint8_t *uuid;
    size_t uuid_len;
} ad_uuid_t;

static bool uuid_fn(uint8_t type, const uint8_t *val, size_t val_len, void *arg)
{
    const ad_uuid_t *u = arg;
    bool list16 = type == 0x02 || type == 0x03;
    bool list128 = type == 0x06 || type == 0x07;
    if ((u->uuid_len == 2 && !list16) || (u->uuid_len == 16 && !list128) || val_len % u->uuid_len) {
        return false;
    }
    for (size_t i = 0; i < val_len; i += u->uuid_len) {
        if (memcmp(val + i, u->uuid, u->uuid_len) == 0) {
            return true;
        }
    }
    return false;
}

bool srp_ble_ad_has_uuid(const uint8_t *data, size_t len, const uint8_t *uuid, size_t uuid_len)
{
    if (!uuid || (uuid_len != 2 && uuid_len != 16)) {
        return false;
    }
    ad_uuid_t u = {.uuid = uuid, .uuid_len = uuid_len};
    bool bad;
    return ad_walk(data, len, uuid_fn, &u, &bad);
}

/* ---- addresses ---- */

void srp_ble_addr_str(const uint8_t addr[SRP_BLE_ADDR_LEN], char out[18])
{
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < (int)SRP_BLE_ADDR_LEN; i++) {
        uint8_t b = addr[SRP_BLE_ADDR_LEN - 1 - (size_t)i];
        out[i * 3] = hex[b >> 4];
        out[i * 3 + 1] = hex[b & 0x0F];
        out[i * 3 + 2] = i == (int)SRP_BLE_ADDR_LEN - 1 ? '\0' : ':';
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool srp_ble_addr_parse(const char *s, uint8_t addr[SRP_BLE_ADDR_LEN])
{
    if (!s) {
        return false;
    }
    size_t len = strlen(s);
    bool colons = len == 17;
    if (!colons && len != 12) {
        return false;
    }
    uint8_t tmp[SRP_BLE_ADDR_LEN];
    size_t p = 0;
    for (size_t i = 0; i < SRP_BLE_ADDR_LEN; i++) {
        if (colons && i > 0) {
            if (s[p] != ':') {
                return false;
            }
            p++;
        }
        int hi = hexval(s[p]);
        int lo = hexval(s[p + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        tmp[SRP_BLE_ADDR_LEN - 1 - i] = (uint8_t)(hi << 4 | lo);
        p += 2;
    }
    memcpy(addr, tmp, SRP_BLE_ADDR_LEN);
    return true;
}
