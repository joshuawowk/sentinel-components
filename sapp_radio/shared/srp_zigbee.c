/* Payload codecs of the Zigbee mode (srp_zigbee.h). Plain C, no ESP-IDF. */
#include <string.h>
#include "srp_zigbee.h"

bool srp_zb_mask_ok(uint32_t mask)
{
    return mask != 0 && (mask & ~SRP_ZB_CH_ALL) == 0;
}

uint8_t srp_zb_scan_exp(uint16_t dwell_ms)
{
    if (dwell_ms == 0) {
        dwell_ms = SRP_ZB_DWELL_DEFAULT_MS;
    }
    uint8_t n = 0;
    /* (2^n + 1) * 15.36 ms >= dwell, in hundredths of a millisecond */
    while (n < 14 && ((1u << n) + 1u) * 1536u < (uint32_t)dwell_ms * 100u) {
        n++;
    }
    return n;
}

size_t srp_zb_net_put(uint8_t *out, size_t cap, const srp_zb_net_t *n)
{
    if (cap < SRP_ZB_NET_LEN) {
        return 0;
    }
    out[0] = n->op;
    srp_put32(out + 1, n->channel_mask);
    out[5] = n->flags;
    out[6] = (uint8_t)n->tx_dbm;
    return SRP_ZB_NET_LEN;
}

bool srp_zb_net_get(const uint8_t *in, size_t len, srp_zb_net_t *n)
{
    if (len < SRP_ZB_NET_LEN || in[0] > SRP_ZB_NET_FORM || (in[5] & ~(SRP_ZB_NET_F_FACTORY_NEW | SRP_ZB_NET_F_KEEP))) {
        return false;
    }
    uint32_t mask = srp_get32(in + 1);
    if (mask != 0 && !srp_zb_mask_ok(mask)) {
        return false;
    }
    n->op = in[0];
    n->channel_mask = mask;
    n->flags = in[5];
    n->tx_dbm = (int8_t)in[6];
    return true;
}

size_t srp_zb_state_put(uint8_t *out, size_t cap, const srp_zb_state_t *s)
{
    if (cap < SRP_ZB_STATE_LEN) {
        return 0;
    }
    out[0] = s->state;
    out[1] = s->role;
    out[2] = s->channel;
    srp_put16(out + 3, s->pan_id);
    srp_put16(out + 5, s->short_addr);
    memcpy(out + 7, s->ext_pan, SRP_ZB_ADDR_LEN);
    memcpy(out + 15, s->ieee, SRP_ZB_ADDR_LEN);
    out[23] = s->update_id;
    out[24] = s->children;
    out[25] = s->fresh_routers;
    return SRP_ZB_STATE_LEN;
}

bool srp_zb_state_get(const uint8_t *in, size_t len, srp_zb_state_t *s)
{
    if (len < SRP_ZB_STATE_LEN || in[0] > SRP_ZB_ST_ERROR || in[1] > SRP_ZB_ROLE_NONE) {
        return false;
    }
    s->state = in[0];
    s->role = in[1];
    s->channel = in[2];
    s->pan_id = srp_get16(in + 3);
    s->short_addr = srp_get16(in + 5);
    memcpy(s->ext_pan, in + 7, SRP_ZB_ADDR_LEN);
    memcpy(s->ieee, in + 15, SRP_ZB_ADDR_LEN);
    s->update_id = in[23];
    s->children = in[24];
    s->fresh_routers = in[25];
    return true;
}

size_t srp_zb_page_put(uint8_t *out, size_t cap, const srp_zb_page_t *p)
{
    if (cap < SRP_ZB_PAGE_LEN) {
        return 0;
    }
    srp_put16(out, p->first);
    out[2] = p->max;
    return SRP_ZB_PAGE_LEN;
}

bool srp_zb_page_get(const uint8_t *in, size_t len, srp_zb_page_t *p)
{
    if (len < SRP_ZB_PAGE_LEN) {
        return false;
    }
    p->first = srp_get16(in);
    p->max = in[2];
    return true;
}

static size_t nbr_put(uint8_t *o, const srp_zb_nbr_t *r)
{
    srp_put16(o, r->short_addr);
    memcpy(o + 2, r->ieee, SRP_ZB_ADDR_LEN);
    o[10] = r->relationship;
    o[11] = r->flags;
    o[12] = r->lqi;
    o[13] = (uint8_t)r->rssi;
    o[14] = r->outgoing_cost;
    o[15] = r->age;
    srp_put16(o + 16, r->child_timeout_s);
    return SRP_ZB_NBR_LEN;
}

static void nbr_get(const uint8_t *o, srp_zb_nbr_t *r)
{
    r->short_addr = srp_get16(o);
    memcpy(r->ieee, o + 2, SRP_ZB_ADDR_LEN);
    r->relationship = o[10];
    r->flags = o[11];
    r->lqi = o[12];
    r->rssi = (int8_t)o[13];
    r->outgoing_cost = o[14];
    r->age = o[15];
    r->child_timeout_s = srp_get16(o + 16);
}

size_t srp_zb_nbr_list_put(uint8_t *out, size_t cap, uint16_t total, const srp_zb_nbr_t *rec, uint8_t n)
{
    if (n > SRP_ZB_LIST_MAX || (n && !rec) || cap < SRP_ZB_LIST_HDR_LEN + (size_t)n * SRP_ZB_NBR_LEN) {
        return 0;
    }
    srp_put16(out, total);
    out[2] = n;
    for (unsigned i = 0; i < n; i++) {
        nbr_put(out + SRP_ZB_LIST_HDR_LEN + i * SRP_ZB_NBR_LEN, &rec[i]);
    }
    return SRP_ZB_LIST_HDR_LEN + (size_t)n * SRP_ZB_NBR_LEN;
}

bool srp_zb_nbr_list_get(const uint8_t *in, size_t len, uint16_t *total, srp_zb_nbr_t *rec, uint8_t max, uint8_t *n)
{
    if (len < SRP_ZB_LIST_HDR_LEN || in[2] > SRP_ZB_LIST_MAX || in[2] > max ||
        len < SRP_ZB_LIST_HDR_LEN + (size_t)in[2] * SRP_ZB_NBR_LEN) {
        return false;
    }
    *total = srp_get16(in);
    *n = in[2];
    for (unsigned i = 0; i < in[2]; i++) {
        nbr_get(in + SRP_ZB_LIST_HDR_LEN + i * SRP_ZB_NBR_LEN, &rec[i]);
    }
    return true;
}

size_t srp_zb_route_list_put(uint8_t *out, size_t cap, uint16_t total, const srp_zb_route_t *rec, uint8_t n)
{
    if (n > SRP_ZB_LIST_MAX || (n && !rec) || cap < SRP_ZB_LIST_HDR_LEN + (size_t)n * SRP_ZB_ROUTE_LEN) {
        return 0;
    }
    srp_put16(out, total);
    out[2] = n;
    for (unsigned i = 0; i < n; i++) {
        uint8_t *o = out + SRP_ZB_LIST_HDR_LEN + i * SRP_ZB_ROUTE_LEN;
        srp_put16(o, rec[i].dest);
        srp_put16(o + 2, rec[i].next_hop);
        o[4] = rec[i].status;
        o[5] = rec[i].flags;
    }
    return SRP_ZB_LIST_HDR_LEN + (size_t)n * SRP_ZB_ROUTE_LEN;
}

bool srp_zb_route_list_get(const uint8_t *in, size_t len, uint16_t *total, srp_zb_route_t *rec, uint8_t max, uint8_t *n)
{
    if (len < SRP_ZB_LIST_HDR_LEN || in[2] > SRP_ZB_LIST_MAX || in[2] > max ||
        len < SRP_ZB_LIST_HDR_LEN + (size_t)in[2] * SRP_ZB_ROUTE_LEN) {
        return false;
    }
    *total = srp_get16(in);
    *n = in[2];
    for (unsigned i = 0; i < in[2]; i++) {
        const uint8_t *o = in + SRP_ZB_LIST_HDR_LEN + i * SRP_ZB_ROUTE_LEN;
        rec[i].dest = srp_get16(o);
        rec[i].next_hop = srp_get16(o + 2);
        rec[i].status = o[4];
        rec[i].flags = o[5];
    }
    return true;
}

size_t srp_zb_link_req_put(uint8_t *out, size_t cap, const srp_zb_link_req_t *r)
{
    if (cap < SRP_ZB_LINK_REQ_LEN) {
        return 0;
    }
    out[0] = r->on;
    srp_put16(out + 1, r->interval_s);
    return SRP_ZB_LINK_REQ_LEN;
}

bool srp_zb_link_req_get(const uint8_t *in, size_t len, srp_zb_link_req_t *r)
{
    if (len < SRP_ZB_LINK_REQ_LEN || in[0] > 1) {
        return false;
    }
    uint16_t iv = srp_get16(in + 1);
    if (in[0] && (iv < SRP_ZB_LINK_INTERVAL_MIN || iv > SRP_ZB_LINK_INTERVAL_MAX)) {
        return false;
    }
    r->on = in[0];
    r->interval_s = iv;
    return true;
}

size_t srp_zb_link_ev_put(uint8_t *out, size_t cap, const srp_zb_link_ev_t *e)
{
    if (cap < SRP_ZB_LINK_EV_LEN) {
        return 0;
    }
    srp_put16(out, e->short_addr);
    out[2] = e->lqi;
    out[3] = (uint8_t)e->rssi;
    out[4] = e->fresh;
    srp_put32(out + 5, e->uptime_ms);
    return SRP_ZB_LINK_EV_LEN;
}

bool srp_zb_link_ev_get(const uint8_t *in, size_t len, srp_zb_link_ev_t *e)
{
    if (len < SRP_ZB_LINK_EV_LEN || in[4] > 1) {
        return false;
    }
    e->short_addr = srp_get16(in);
    e->lqi = in[2];
    e->rssi = (int8_t)in[3];
    e->fresh = in[4];
    e->uptime_ms = srp_get32(in + 5);
    return true;
}

size_t srp_zb_scan_req_put(uint8_t *out, size_t cap, const srp_zb_scan_req_t *r)
{
    if (cap < SRP_ZB_SCAN_REQ_LEN) {
        return 0;
    }
    out[0] = r->kind;
    srp_put32(out + 1, r->channel_mask);
    srp_put16(out + 5, r->dwell_ms);
    return SRP_ZB_SCAN_REQ_LEN;
}

bool srp_zb_scan_req_get(const uint8_t *in, size_t len, srp_zb_scan_req_t *r)
{
    if (len < SRP_ZB_SCAN_REQ_LEN || (in[0] != SRP_ZB_SCAN_ENERGY && in[0] != SRP_ZB_SCAN_BEACON)) {
        return false;
    }
    uint32_t mask = srp_get32(in + 1);
    uint16_t dwell = srp_get16(in + 5);
    if (!srp_zb_mask_ok(mask) || dwell > SRP_ZB_DWELL_MAX_MS) {
        return false;
    }
    r->kind = in[0];
    r->channel_mask = mask;
    r->dwell_ms = dwell;
    return true;
}

static size_t rec_len(uint8_t kind)
{
    return kind == SRP_ZB_SCAN_ENERGY ? SRP_ZB_ENERGY_LEN : kind == SRP_ZB_SCAN_BEACON ? SRP_ZB_BEACON_LEN : 0;
}

size_t srp_zb_scan_ev_put(uint8_t *out, size_t cap, uint8_t kind, uint8_t status, uint8_t count, const uint8_t *rec)
{
    size_t rl = rec_len(kind);
    size_t max = kind == SRP_ZB_SCAN_ENERGY ? 16u : SRP_ZB_BEACON_MAX;
    if (rl == 0 || status > SRP_ZB_SCAN_TRUNCATED || count > max || (count && !rec) ||
        cap < SRP_ZB_SCAN_EV_HDR_LEN + count * rl) {
        return 0;
    }
    out[0] = kind;
    out[1] = status;
    out[2] = count;
    if (count) {
        memcpy(out + SRP_ZB_SCAN_EV_HDR_LEN, rec, count * rl);
    }
    return SRP_ZB_SCAN_EV_HDR_LEN + count * rl;
}

bool srp_zb_scan_ev_get(const uint8_t *in, size_t len, srp_zb_scan_ev_t *e)
{
    size_t rl;
    if (len < SRP_ZB_SCAN_EV_HDR_LEN || (rl = rec_len(in[0])) == 0 || in[1] > SRP_ZB_SCAN_TRUNCATED ||
        len < SRP_ZB_SCAN_EV_HDR_LEN + in[2] * rl) {
        return false;
    }
    e->kind = in[0];
    e->status = in[1];
    e->count = in[2];
    e->rec = in + SRP_ZB_SCAN_EV_HDR_LEN;
    return true;
}

size_t srp_zb_energy_put(uint8_t *out, size_t cap, uint8_t channel, int8_t dbm)
{
    if (cap < SRP_ZB_ENERGY_LEN) {
        return 0;
    }
    out[0] = channel;
    out[1] = (uint8_t)dbm;
    return SRP_ZB_ENERGY_LEN;
}

size_t srp_zb_beacon_put(uint8_t *out, size_t cap, const srp_zb_beacon_t *b)
{
    if (cap < SRP_ZB_BEACON_LEN) {
        return 0;
    }
    out[0] = b->channel;
    srp_put16(out + 1, b->pan_id);
    memcpy(out + 3, b->ext_pan, SRP_ZB_ADDR_LEN);
    srp_put16(out + 11, b->short_addr);
    out[13] = b->lqi;
    out[14] = (uint8_t)b->rssi;
    out[15] = b->flags;
    return SRP_ZB_BEACON_LEN;
}

bool srp_zb_scan_energy(const srp_zb_scan_ev_t *e, unsigned i, uint8_t *channel, int8_t *dbm)
{
    if (e->kind != SRP_ZB_SCAN_ENERGY || i >= e->count) {
        return false;
    }
    *channel = e->rec[i * SRP_ZB_ENERGY_LEN];
    *dbm = (int8_t)e->rec[i * SRP_ZB_ENERGY_LEN + 1];
    return true;
}

bool srp_zb_scan_beacon(const srp_zb_scan_ev_t *e, unsigned i, srp_zb_beacon_t *b)
{
    if (e->kind != SRP_ZB_SCAN_BEACON || i >= e->count) {
        return false;
    }
    const uint8_t *o = e->rec + i * SRP_ZB_BEACON_LEN;
    b->channel = o[0];
    b->pan_id = srp_get16(o + 1);
    memcpy(b->ext_pan, o + 3, SRP_ZB_ADDR_LEN);
    b->short_addr = srp_get16(o + 11);
    b->lqi = o[13];
    b->rssi = (int8_t)o[14];
    b->flags = o[15];
    return true;
}

size_t srp_zb_stats_put(uint8_t *out, size_t cap, const srp_zb_stats_t *s)
{
    if (cap < SRP_ZB_STATS_LEN) {
        return 0;
    }
    srp_put32(out, s->tx);
    srp_put32(out + 4, s->rx);
    srp_put32(out + 8, s->retries);
    srp_put32(out + 12, s->no_ack);
    srp_put32(out + 16, s->route_discoveries);
    srp_put32(out + 20, s->heap_free);
    srp_put32(out + 24, s->heap_min);
    return SRP_ZB_STATS_LEN;
}

bool srp_zb_stats_get(const uint8_t *in, size_t len, srp_zb_stats_t *s)
{
    if (len < SRP_ZB_STATS_LEN) {
        return false;
    }
    s->tx = srp_get32(in);
    s->rx = srp_get32(in + 4);
    s->retries = srp_get32(in + 8);
    s->no_ack = srp_get32(in + 12);
    s->route_discoveries = srp_get32(in + 16);
    s->heap_free = srp_get32(in + 20);
    s->heap_min = srp_get32(in + 24);
    return true;
}

size_t srp_zb_result_put(uint8_t *out, size_t cap, const srp_zb_result_t *r)
{
    size_t tl = r->text ? r->text_len : 0;
    if (r->cls > SRP_ZB_RES_STACK || tl > SRP_ZB_RESULT_TEXT_MAX || cap < SRP_ZB_RESULT_HDR_LEN + tl) {
        return 0;
    }
    srp_put16(out, r->token);
    out[2] = r->cls;
    out[3] = r->status;
    if (tl) {
        memcpy(out + SRP_ZB_RESULT_HDR_LEN, r->text, tl);
    }
    return SRP_ZB_RESULT_HDR_LEN + tl;
}

bool srp_zb_result_get(const uint8_t *in, size_t len, srp_zb_result_t *r)
{
    if (len < SRP_ZB_RESULT_HDR_LEN || in[2] > SRP_ZB_RES_STACK) {
        return false;
    }
    size_t tl = len - SRP_ZB_RESULT_HDR_LEN;
    r->token = srp_get16(in);
    r->cls = in[2];
    r->status = in[3];
    r->text = (const char *)in + SRP_ZB_RESULT_HDR_LEN;
    r->text_len = (uint8_t)(tl > SRP_ZB_RESULT_TEXT_MAX ? SRP_ZB_RESULT_TEXT_MAX : tl);
    return true;
}
