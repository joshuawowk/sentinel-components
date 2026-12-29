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
    memcpy(out + 7, n->ext_pan, SRP_ZB_ADDR_LEN);
    return SRP_ZB_NET_LEN;
}

static bool all_ones(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (b[i] != 0xFF) {
            return false;
        }
    }
    return true;
}

bool srp_zb_net_get(const uint8_t *in, size_t len, srp_zb_net_t *n)
{
    if ((len != SRP_ZB_NET_MIN_LEN && len < SRP_ZB_NET_LEN) || in[0] > SRP_ZB_NET_FORM ||
        (in[5] & ~(SRP_ZB_NET_F_FACTORY_NEW | SRP_ZB_NET_F_KEEP))) {
        return false;
    }
    if (len >= SRP_ZB_NET_LEN && all_ones(in + 7, SRP_ZB_ADDR_LEN)) {
        return false;           /* all ones is no extended PAN ID */
    }
    uint32_t mask = srp_get32(in + 1);
    if (mask != 0 && !srp_zb_mask_ok(mask)) {
        return false;
    }
    n->op = in[0];
    n->channel_mask = mask;
    n->flags = in[5];
    n->tx_dbm = (int8_t)in[6];
    if (len >= SRP_ZB_NET_LEN) {
        memcpy(n->ext_pan, in + 7, SRP_ZB_ADDR_LEN);
    } else {
        memset(n->ext_pan, 0, SRP_ZB_ADDR_LEN);
    }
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
    if (r->token && cap < SRP_ZB_SCAN_REQ_TOK_LEN) {
        return 0;
    }
    out[0] = r->kind;
    srp_put32(out + 1, r->channel_mask);
    srp_put16(out + 5, r->dwell_ms);
    if (!r->token) {
        return SRP_ZB_SCAN_REQ_LEN;     /* the layout before the token, byte for byte */
    }
    srp_put16(out + 7, r->token);
    return SRP_ZB_SCAN_REQ_TOK_LEN;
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
    r->token = len >= SRP_ZB_SCAN_REQ_TOK_LEN ? srp_get16(in + 7) : 0;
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
    size_t end = SRP_ZB_SCAN_EV_HDR_LEN + in[2] * rl;
    e->echo = len >= end + SRP_ZB_SCAN_EV_TAIL_LEN;
    e->token = e->echo ? srp_get16(in + end) : 0;
    e->channel_mask = e->echo ? srp_get32(in + end + 2) : 0;
    e->gen = e->echo ? srp_get16(in + end + 6) : 0;
    return true;
}

size_t srp_zb_scan_ev_tail_put(uint8_t *out, size_t cap, size_t len, uint16_t token, uint32_t channel_mask, uint16_t gen)
{
    if (len == 0 || len > cap || cap - len < SRP_ZB_SCAN_EV_TAIL_LEN) {
        return 0;
    }
    srp_put16(out + len, token);
    srp_put32(out + len + 2, channel_mask);
    srp_put16(out + len + 6, gen);
    return len + SRP_ZB_SCAN_EV_TAIL_LEN;
}

srp_zb_scan_match_t srp_zb_scan_ev_match(const srp_zb_scan_ev_t *e, uint16_t token, uint32_t channel_mask)
{
    if (!e->echo) {
        return SRP_ZB_SCAN_UNKNOWN;
    }
    return e->token == token && e->channel_mask == channel_mask ? SRP_ZB_SCAN_MINE : SRP_ZB_SCAN_OTHER;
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
    if (r->cls > SRP_ZB_RES_BDB || tl > SRP_ZB_RESULT_TEXT_MAX || cap < SRP_ZB_RESULT_HDR_LEN + tl) {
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
    if (len < SRP_ZB_RESULT_HDR_LEN || in[2] > SRP_ZB_RES_BDB) {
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

/* ---- the write side ---- */

static bool target_ok(uint16_t t)
{
    /* this C5 (0xFFFE), the routers broadcast, or a unicast short address, the coordinator 0 included (0xFFF8 and up
     * are broadcasts or reserved) */
    return t == SRP_ZB_TARGET_SELF || t == SRP_ZB_TARGET_ROUTERS || (t < 0xFFF8u);
}

size_t srp_zb_permit_put(uint8_t *out, size_t cap, const srp_zb_permit_t *p)
{
    if (cap < SRP_ZB_PERMIT_LEN) {
        return 0;
    }
    out[0] = p->seconds;
    srp_put16(out + 1, p->target);
    srp_put16(out + 3, p->token);
    return SRP_ZB_PERMIT_LEN;
}

bool srp_zb_permit_get(const uint8_t *in, size_t len, srp_zb_permit_t *p)
{
    if (len < SRP_ZB_PERMIT_LEN || !target_ok(srp_get16(in + 1)) || srp_get16(in + 3) == 0) {
        return false;
    }
    p->seconds = in[0];
    p->target = srp_get16(in + 1);
    p->token = srp_get16(in + 3);
    return true;
}

size_t srp_zb_permit_ev_put(uint8_t *out, size_t cap, uint8_t seconds)
{
    if (cap < SRP_ZB_PERMIT_EV_LEN) {
        return 0;
    }
    out[0] = seconds;
    return SRP_ZB_PERMIT_EV_LEN;
}

bool srp_zb_permit_ev_get(const uint8_t *in, size_t len, uint8_t *seconds)
{
    if (len < SRP_ZB_PERMIT_EV_LEN) {
        return false;
    }
    *seconds = in[0];
    return true;
}

size_t srp_zb_leave_put(uint8_t *out, size_t cap, const srp_zb_leave_t *l)
{
    if (cap < SRP_ZB_LEAVE_LEN) {
        return 0;
    }
    srp_put16(out, l->target);
    out[2] = l->flags;
    srp_put16(out + 3, l->token);
    return SRP_ZB_LEAVE_LEN;
}

bool srp_zb_leave_get(const uint8_t *in, size_t len, srp_zb_leave_t *l)
{
    /* any target is a well-formed request, a broadcast included: whether it is allowed is the image's call
     * (SRP_ERR_DENIED) */
    if (len < SRP_ZB_LEAVE_LEN || (in[2] & ~(SRP_ZB_LEAVE_F_REJOIN | SRP_ZB_LEAVE_F_REMOVE_CHILDREN)) ||
        srp_get16(in + 3) == 0) {
        return false;
    }
    l->target = srp_get16(in);
    l->flags = in[2];
    l->token = srp_get16(in + 3);
    return true;
}

size_t srp_zb_lqi_req_put(uint8_t *out, size_t cap, const srp_zb_lqi_req_t *r)
{
    if (cap < SRP_ZB_LQI_REQ_LEN) {
        return 0;
    }
    srp_put16(out, r->target);
    out[2] = r->start;
    srp_put16(out + 3, r->token);
    return SRP_ZB_LQI_REQ_LEN;
}

bool srp_zb_lqi_req_get(const uint8_t *in, size_t len, srp_zb_lqi_req_t *r)
{
    if (len < SRP_ZB_LQI_REQ_LEN || srp_get16(in) >= 0xFFF8u || srp_get16(in + 3) == 0) {
        return false;
    }
    r->target = srp_get16(in);
    r->start = in[2];
    r->token = srp_get16(in + 3);
    return true;
}

size_t srp_zb_lqi_ev_put(uint8_t *out, size_t cap, uint16_t token, uint8_t status, uint16_t target, uint8_t total,
                         uint8_t start, const srp_zb_lqi_rec_t *rec, uint8_t count)
{
    if (count > SRP_ZB_LQI_MAX || (count && !rec) || cap < SRP_ZB_LQI_EV_HDR_LEN + (size_t)count * SRP_ZB_LQI_REC_LEN) {
        return 0;
    }
    srp_put16(out, token);
    out[2] = status;
    srp_put16(out + 3, target);
    out[5] = total;
    out[6] = start;
    out[7] = count;
    out[8] = SRP_ZB_LQI_REC_LEN;
    for (unsigned i = 0; i < count; i++) {
        uint8_t *o = out + SRP_ZB_LQI_EV_HDR_LEN + i * SRP_ZB_LQI_REC_LEN;
        srp_put16(o, rec[i].short_addr);
        memcpy(o + 2, rec[i].ieee, SRP_ZB_ADDR_LEN);
        o[10] = rec[i].dev_type;
        o[11] = rec[i].rx_on;
        o[12] = rec[i].relationship;
        o[13] = rec[i].permit;
        o[14] = rec[i].depth;
        o[15] = rec[i].lqi;
    }
    return SRP_ZB_LQI_EV_HDR_LEN + (size_t)count * SRP_ZB_LQI_REC_LEN;
}

bool srp_zb_lqi_ev_get(const uint8_t *in, size_t len, srp_zb_lqi_ev_t *e)
{
    if (len < SRP_ZB_LQI_EV_HDR_LEN || in[7] > SRP_ZB_LQI_MAX || in[8] < SRP_ZB_LQI_REC_LEN ||
        len < SRP_ZB_LQI_EV_HDR_LEN + (size_t)in[7] * in[8]) {
        return false;
    }
    e->token = srp_get16(in);
    e->status = in[2];
    e->target = srp_get16(in + 3);
    e->total = in[5];
    e->start = in[6];
    e->count = in[7];
    e->rec_len = in[8];
    e->rec = in + SRP_ZB_LQI_EV_HDR_LEN;
    return true;
}

bool srp_zb_lqi_rec(const srp_zb_lqi_ev_t *e, unsigned i, srp_zb_lqi_rec_t *r)
{
    if (i >= e->count) {
        return false;
    }
    const uint8_t *o = e->rec + (size_t)i * e->rec_len;
    r->short_addr = srp_get16(o);
    memcpy(r->ieee, o + 2, SRP_ZB_ADDR_LEN);
    r->dev_type = o[10];
    r->rx_on = o[11];
    r->relationship = o[12];
    r->permit = o[13];
    r->depth = o[14];
    r->lqi = o[15];
    return true;
}

size_t srp_zb_dev_list_put(uint8_t *out, size_t cap, uint16_t total, const srp_zb_dev_t *rec, uint8_t n)
{
    if (n > SRP_ZB_LIST_MAX || (n && !rec) || cap < SRP_ZB_DEV_HDR_LEN + (size_t)n * SRP_ZB_DEV_LEN) {
        return 0;
    }
    srp_put16(out, total);
    out[2] = n;
    out[3] = SRP_ZB_DEV_LEN;
    for (unsigned i = 0; i < n; i++) {
        uint8_t *o = out + SRP_ZB_DEV_HDR_LEN + i * SRP_ZB_DEV_LEN;
        srp_put16(o, rec[i].short_addr);
        memcpy(o + 2, rec[i].ieee, SRP_ZB_ADDR_LEN);
        o[10] = rec[i].node_type;
        o[11] = rec[i].flags;
        o[12] = rec[i].lqi;
        srp_put16(o + 13, rec[i].parent);
        srp_put16(o + 15, rec[i].last_seen_s);
    }
    return SRP_ZB_DEV_HDR_LEN + (size_t)n * SRP_ZB_DEV_LEN;
}

bool srp_zb_dev_list_get(const uint8_t *in, size_t len, uint16_t *total, srp_zb_dev_t *rec, uint8_t max, uint8_t *n)
{
    if (len < SRP_ZB_DEV_HDR_LEN || in[2] > SRP_ZB_LIST_MAX || in[2] > max || in[3] < SRP_ZB_DEV_LEN ||
        len < SRP_ZB_DEV_HDR_LEN + (size_t)in[2] * in[3]) {
        return false;
    }
    *total = srp_get16(in);
    *n = in[2];
    for (unsigned i = 0; i < in[2]; i++) {
        const uint8_t *o = in + SRP_ZB_DEV_HDR_LEN + (size_t)i * in[3];
        rec[i].short_addr = srp_get16(o);
        memcpy(rec[i].ieee, o + 2, SRP_ZB_ADDR_LEN);
        rec[i].node_type = o[10];
        rec[i].flags = o[11];
        rec[i].lqi = o[12];
        rec[i].parent = srp_get16(o + 13);
        rec[i].last_seen_s = srp_get16(o + 15);
    }
    return true;
}

size_t srp_zb_discover_put(uint8_t *out, size_t cap, const srp_zb_discover_t *d)
{
    if (cap < SRP_ZB_DISCOVER_LEN) {
        return 0;
    }
    srp_put16(out, d->short_addr);
    out[2] = d->what;
    out[3] = d->endpoint;
    srp_put16(out + 4, d->cluster);
    srp_put16(out + 6, d->token);
    return SRP_ZB_DISCOVER_LEN;
}

bool srp_zb_discover_get(const uint8_t *in, size_t len, srp_zb_discover_t *d)
{
    if (len < SRP_ZB_DISCOVER_LEN || srp_get16(in) >= 0xFFF8u || in[2] < SRP_ZB_DISC_ENDPOINTS ||
        in[2] > SRP_ZB_DISC_ATTRIBUTES || srp_get16(in + 6) == 0) {
        return false;
    }
    if (in[2] != SRP_ZB_DISC_ENDPOINTS && (in[3] < 1 || in[3] > 240)) {
        return false;           /* an endpoint is 1-240 */
    }
    d->short_addr = srp_get16(in);
    d->what = in[2];
    d->endpoint = in[3];
    d->cluster = srp_get16(in + 4);
    d->token = srp_get16(in + 6);
    return true;
}

size_t srp_zb_disc_ev_put(uint8_t *out, size_t cap, const srp_zb_disc_ev_t *e)
{
    size_t n = SRP_ZB_DISC_EV_HDR_LEN;
    if ((e->what != SRP_ZB_DISC_ENDPOINTS && e->what != SRP_ZB_DISC_SIMPLE) || cap < SRP_ZB_DISC_EV_HDR_LEN) {
        return 0;
    }
    srp_put16(out, e->token);
    out[2] = e->what;
    out[3] = e->status;
    srp_put16(out + 4, e->short_addr);
    if (e->status != 0) {
        return n;
    }
    if (e->what == SRP_ZB_DISC_ENDPOINTS) {
        if (e->ep_count > SRP_ZB_EP_MAX || cap < n + 1u + e->ep_count) {
            return 0;
        }
        out[n++] = e->ep_count;
        memcpy(out + n, e->eps, e->ep_count);
        return n + e->ep_count;
    }
    if (e->n_in > SRP_ZB_CLUSTER_MAX || e->n_out > SRP_ZB_CLUSTER_MAX ||
        cap < n + SRP_ZB_DISC_SIMPLE_LEN + 2u * ((size_t)e->n_in + e->n_out)) {
        return 0;
    }
    out[n] = e->endpoint;
    srp_put16(out + n + 1, e->profile);
    srp_put16(out + n + 3, e->device_id);
    out[n + 5] = e->device_version;
    out[n + 6] = e->n_in;
    out[n + 7] = e->n_out;
    out[n + 8] = e->cut;
    n += SRP_ZB_DISC_SIMPLE_LEN;
    for (unsigned i = 0; i < (unsigned)e->n_in + e->n_out; i++) {
        srp_put16(out + n + 2 * i, e->clusters[i]);
    }
    return n + 2u * ((size_t)e->n_in + e->n_out);
}

bool srp_zb_disc_ev_get(const uint8_t *in, size_t len, srp_zb_disc_ev_t *e)
{
    if (len < SRP_ZB_DISC_EV_HDR_LEN || (in[2] != SRP_ZB_DISC_ENDPOINTS && in[2] != SRP_ZB_DISC_SIMPLE)) {
        return false;
    }
    memset(e, 0, sizeof(*e));
    e->token = srp_get16(in);
    e->what = in[2];
    e->status = in[3];
    e->short_addr = srp_get16(in + 4);
    const uint8_t *b = in + SRP_ZB_DISC_EV_HDR_LEN;
    size_t bl = len - SRP_ZB_DISC_EV_HDR_LEN;
    if (e->status != 0) {
        return true;
    }
    if (e->what == SRP_ZB_DISC_ENDPOINTS) {
        if (bl < 1 || b[0] > SRP_ZB_EP_MAX || bl < 1u + b[0]) {
            return false;
        }
        e->ep_count = b[0];
        memcpy(e->eps, b + 1, b[0]);
        return true;
    }
    if (bl < SRP_ZB_DISC_SIMPLE_LEN || b[6] > SRP_ZB_CLUSTER_MAX || b[7] > SRP_ZB_CLUSTER_MAX ||
        bl < SRP_ZB_DISC_SIMPLE_LEN + 2u * ((size_t)b[6] + b[7])) {
        return false;
    }
    e->endpoint = b[0];
    e->profile = srp_get16(b + 1);
    e->device_id = srp_get16(b + 3);
    e->device_version = b[5];
    e->n_in = b[6];
    e->n_out = b[7];
    e->cut = b[8];
    for (unsigned i = 0; i < (unsigned)e->n_in + e->n_out; i++) {
        e->clusters[i] = srp_get16(b + SRP_ZB_DISC_SIMPLE_LEN + 2 * i);
    }
    return true;
}

size_t srp_zb_read_put(uint8_t *out, size_t cap, const srp_zb_read_t *r)
{
    size_t len = SRP_ZB_READ_FIXED_LEN + 2u * r->n;
    if (r->n < 1 || r->n > SRP_ZB_READ_MAX || cap < len) {
        return 0;
    }
    srp_put16(out, r->short_addr);
    out[2] = r->endpoint;
    srp_put16(out + 3, r->cluster);
    out[5] = r->n;
    for (unsigned i = 0; i < r->n; i++) {
        srp_put16(out + 6 + 2 * i, r->attr[i]);
    }
    srp_put16(out + 6 + 2 * r->n, r->manuf);
    srp_put16(out + 8 + 2 * r->n, r->token);
    return len;
}

bool srp_zb_read_get(const uint8_t *in, size_t len, srp_zb_read_t *r)
{
    if (len < SRP_ZB_READ_FIXED_LEN || in[5] < 1 || in[5] > SRP_ZB_READ_MAX || len < SRP_ZB_READ_FIXED_LEN + 2u * in[5] ||
        srp_get16(in) >= 0xFFF8u || in[2] < 1 || in[2] > 240 || srp_get16(in + 8 + 2 * in[5]) == 0) {
        return false;
    }
    r->short_addr = srp_get16(in);
    r->endpoint = in[2];
    r->cluster = srp_get16(in + 3);
    r->n = in[5];
    for (unsigned i = 0; i < r->n; i++) {
        r->attr[i] = srp_get16(in + 6 + 2 * i);
    }
    r->manuf = srp_get16(in + 6 + 2 * r->n);
    r->token = srp_get16(in + 8 + 2 * r->n);
    return true;
}

bool srp_zb_read_ev_begin(uint8_t *out, size_t cap, size_t *len, uint16_t token, uint16_t short_addr, uint8_t endpoint,
                          uint16_t cluster)
{
    if (cap < SRP_ZB_READ_EV_HDR_LEN) {
        return false;
    }
    srp_put16(out, token);
    srp_put16(out + 2, short_addr);
    out[4] = endpoint;
    srp_put16(out + 5, cluster);
    out[7] = 0;
    *len = SRP_ZB_READ_EV_HDR_LEN;
    return true;
}

bool srp_zb_read_ev_add(uint8_t *out, size_t cap, size_t *len, uint16_t id, uint8_t status, uint8_t type, uint8_t flags,
                        const uint8_t *value, size_t value_len)
{
    size_t vl = 0;
    flags &= SRP_ZB_ATTR_F_LEFT_OUT;
    if (status != 0 || (flags & SRP_ZB_ATTR_F_LEFT_OUT)) {
        flags = status != 0 ? 0 : flags;
    } else if (value_len > SRP_ZB_VALUE_MAX) {
        vl = SRP_ZB_VALUE_MAX;              /* never read more than the cut, whatever the length says */
        flags |= SRP_ZB_ATTR_F_CUT;
    } else {
        vl = value_len;
    }
    if (out[7] >= SRP_ZB_READ_MAX || (vl && !value) || *len + SRP_ZB_READ_REC_HDR_LEN + vl > cap) {
        return false;
    }
    uint8_t *o = out + *len;
    srp_put16(o, id);
    o[2] = status;
    o[3] = status == 0 ? type : 0;
    o[4] = flags;
    o[5] = (uint8_t)vl;
    if (vl) {
        memcpy(o + SRP_ZB_READ_REC_HDR_LEN, value, vl);
    }
    *len += SRP_ZB_READ_REC_HDR_LEN + vl;
    out[7]++;
    return true;
}

bool srp_zb_read_ev_get(const uint8_t *in, size_t len, srp_zb_read_ev_t *e)
{
    if (len < SRP_ZB_READ_EV_HDR_LEN || in[7] > SRP_ZB_READ_MAX) {
        return false;
    }
    size_t pos = SRP_ZB_READ_EV_HDR_LEN;
    for (unsigned i = 0; i < in[7]; i++) {          /* every record must fit */
        if (len < pos + SRP_ZB_READ_REC_HDR_LEN || len < pos + SRP_ZB_READ_REC_HDR_LEN + in[pos + 5] ||
            in[pos + 5] > SRP_ZB_VALUE_MAX) {
            return false;
        }
        pos += SRP_ZB_READ_REC_HDR_LEN + in[pos + 5];
    }
    e->token = srp_get16(in);
    e->short_addr = srp_get16(in + 2);
    e->endpoint = in[4];
    e->cluster = srp_get16(in + 5);
    e->count = in[7];
    e->rec = in + SRP_ZB_READ_EV_HDR_LEN;
    e->rec_len = pos - SRP_ZB_READ_EV_HDR_LEN;
    return true;
}

bool srp_zb_read_ev_next(const srp_zb_read_ev_t *e, size_t *pos, srp_zb_attr_t *a)
{
    if (*pos + SRP_ZB_READ_REC_HDR_LEN > e->rec_len) {
        return false;
    }
    const uint8_t *o = e->rec + *pos;
    if (*pos + SRP_ZB_READ_REC_HDR_LEN + o[5] > e->rec_len) {
        return false;
    }
    a->id = srp_get16(o);
    a->status = o[2];
    a->type = o[3];
    a->flags = o[4];
    a->len = o[5];
    a->value = o + SRP_ZB_READ_REC_HDR_LEN;
    *pos += SRP_ZB_READ_REC_HDR_LEN + o[5];
    return true;
}

size_t srp_zb_zcl_value_len(uint8_t type, const uint8_t *v, size_t avail)
{
    size_t n = 0;
    switch (type) {
    case 0x08: case 0x10: case 0x18: case 0x20: case 0x28: case 0x30:
        n = 1; break;
    case 0x09: case 0x19: case 0x21: case 0x29: case 0x31: case 0x38: case 0xE8: case 0xE9:
        n = 2; break;
    case 0x0A: case 0x1A: case 0x22: case 0x2A:
        n = 3; break;
    case 0x0B: case 0x1B: case 0x23: case 0x2B: case 0x39: case 0xE0: case 0xE1: case 0xE2: case 0xEA:
        n = 4; break;
    case 0x1C: case 0x24: case 0x2C:
        n = 5; break;
    case 0x1D: case 0x25: case 0x2D:
        n = 6; break;
    case 0x1E: case 0x26: case 0x2E:
        n = 7; break;
    case 0x1F: case 0x27: case 0x2F: case 0x3A: case 0xF0:
        n = 8; break;
    case 0xF1:
        n = 16; break;
    case 0x41: case 0x42:       /* octet and character string: a length byte first; 0xFF is the invalid value, alone */
        if (avail < 1) {
            return 0;
        }
        return v[0] == 0xFF ? 1u : 1u + v[0];
    case 0x43: case 0x44:       /* long strings: u16 length first; 0xFFFF is the invalid value, alone */
        if (avail < 2) {
            return 0;
        }
        return srp_get16(v) == 0xFFFFu ? 2u : 2u + srp_get16(v);
    default:                    /* data40-64 (0x0C-0x0F), array, structure, set, bag, and types not in the list */
        return 0;
    }
    return n;
}
