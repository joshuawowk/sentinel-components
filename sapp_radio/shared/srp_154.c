/* Payload codecs of the raw IEEE 802.15.4 mode (srp_154.h). Plain C, no ESP-IDF. */
#include <string.h>
#include "srp_154.h"

#define ED_PAIRS_MAX 16u

size_t srp_154_config_put(uint8_t *out, size_t cap, const srp_154_config_t *c)
{
    if (cap < SRP_154_CONFIG_LEN) {
        return 0;
    }
    out[0] = c->channel;
    out[1] = (uint8_t)c->tx_dbm;
    out[2] = c->flags;
    out[3] = c->reserved;
    srp_put16(out + 4, c->pan_id);
    srp_put16(out + 6, c->short_addr);
    return SRP_154_CONFIG_LEN;
}

bool srp_154_config_get(const uint8_t *in, size_t len, srp_154_config_t *c)
{
    if (len < SRP_154_CONFIG_LEN) {
        return false;
    }
    c->channel = in[0];
    c->tx_dbm = (int8_t)in[1];
    c->flags = in[2];
    c->reserved = in[3];
    c->pan_id = srp_get16(in + 4);
    c->short_addr = srp_get16(in + 6);
    return true;
}

size_t srp_154_frame_put(uint8_t *out, size_t cap, const srp_154_frame_t *f)
{
    if (f->len == 0 || f->len > SRP_154_PSDU_MAX || !f->psdu || cap < SRP_154_FRAME_HDR_LEN + f->len) {
        return 0;
    }
    srp_put32(out, f->timestamp_us);
    out[4] = (uint8_t)f->rssi;
    out[5] = f->lqi;
    out[6] = f->channel;
    out[7] = f->flags;
    out[8] = f->len;
    memcpy(out + SRP_154_FRAME_HDR_LEN, f->psdu, f->len);
    return SRP_154_FRAME_HDR_LEN + f->len;
}

bool srp_154_frame_get(const uint8_t *in, size_t len, srp_154_frame_t *f)
{
    if (len < SRP_154_FRAME_HDR_LEN) {
        return false;
    }
    uint8_t n = in[8];
    if (n == 0 || n > SRP_154_PSDU_MAX || len < SRP_154_FRAME_HDR_LEN + n) {
        return false;
    }
    f->timestamp_us = srp_get32(in);
    f->rssi = (int8_t)in[4];
    f->lqi = in[5];
    f->channel = in[6];
    f->flags = in[7];
    f->len = n;
    f->psdu = in + SRP_154_FRAME_HDR_LEN;
    return true;
}

size_t srp_154_ed_req_put(uint8_t *out, size_t cap, const srp_154_ed_req_t *r)
{
    if (cap < SRP_154_ED_REQ_LEN) {
        return 0;
    }
    srp_put32(out, r->channel_mask);
    srp_put16(out + 4, r->dwell_ms);
    return SRP_154_ED_REQ_LEN;
}

bool srp_154_ed_req_get(const uint8_t *in, size_t len, srp_154_ed_req_t *r)
{
    if (len < SRP_154_ED_REQ_LEN) {
        return false;
    }
    r->channel_mask = srp_get32(in);
    r->dwell_ms = srp_get16(in + 4);
    return true;
}

size_t srp_154_ed_put(uint8_t *out, size_t cap, const srp_154_ed_t *e)
{
    if (e->count > ED_PAIRS_MAX || cap < 1u + 2u * e->count) {
        return 0;
    }
    out[0] = e->count;
    for (unsigned i = 0; i < e->count; i++) {
        out[1 + 2 * i] = e->channel[i];
        out[2 + 2 * i] = (uint8_t)e->dbm[i];
    }
    return 1u + 2u * e->count;
}

bool srp_154_ed_get(const uint8_t *in, size_t len, srp_154_ed_t *e)
{
    if (len < 1 || in[0] > ED_PAIRS_MAX || len < 1u + 2u * in[0]) {
        return false;
    }
    memset(e, 0, sizeof(*e));
    e->count = in[0];
    for (unsigned i = 0; i < e->count; i++) {
        uint8_t ch = in[1 + 2 * i];
        if (ch < SRP_154_CH_MIN || ch > SRP_154_CH_MAX) {
            return false;
        }
        e->channel[i] = ch;
        e->dbm[i] = (int8_t)in[2 + 2 * i];
    }
    return true;
}

size_t srp_154_stats_put(uint8_t *out, size_t cap, const srp_154_stats_t *s)
{
    if (cap < SRP_154_STATS_LEN) {
        return 0;
    }
    srp_put32(out, s->rx_frames);
    srp_put32(out + 4, s->rx_dropped);
    srp_put32(out + 8, s->rx_bad_fcs);
    srp_put32(out + 12, s->tx_frames);
    srp_put32(out + 16, s->tx_failed);
    out[20] = s->channel;
    out[21] = s->receiving;
    return SRP_154_STATS_LEN;
}

bool srp_154_stats_get(const uint8_t *in, size_t len, srp_154_stats_t *s)
{
    if (len < SRP_154_STATS_LEN) {
        return false;
    }
    s->rx_frames = srp_get32(in);
    s->rx_dropped = srp_get32(in + 4);
    s->rx_bad_fcs = srp_get32(in + 8);
    s->tx_frames = srp_get32(in + 12);
    s->tx_failed = srp_get32(in + 16);
    s->channel = in[20];
    s->receiving = in[21];
    return true;
}

bool srp_154_mask_ok(uint32_t mask)
{
    const uint32_t all = ((1u << (SRP_154_CH_MAX - SRP_154_CH_MIN + 1u)) - 1u) << SRP_154_CH_MIN;
    return mask != 0 && (mask & ~all) == 0;
}

uint16_t srp_154_fcs(const uint8_t *data, size_t len)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) {
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
        }
    }
    return crc;
}
