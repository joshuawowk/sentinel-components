/* Payload codecs of the ESP-NOW mode (srp_espnow.h). Plain C, no ESP-IDF. */
#include <string.h>
#include "srp_espnow.h"

#define CHAN_2G_MAX_US  11u
#define CHAN_2G_MAX_LAB 14u
#define CHAN_5G_MIN_LAB 36u
#define CHAN_5G_MAX_LAB 177u

size_t srp_espnow_config_put(uint8_t *out, size_t cap, const srp_espnow_config_t *c)
{
    if (c->filter_len > SRP_ESPNOW_FILTER_MAX || (c->flags & ~SRP_ESPNOW_CFG_FILTER) ||
        cap < SRP_ESPNOW_CONFIG_HDR_LEN + (size_t)c->filter_len) {
        return 0;
    }
    out[0] = c->channel;
    out[1] = c->flags;
    out[2] = c->filter_len;
    memcpy(out + SRP_ESPNOW_CONFIG_HDR_LEN, c->filter, c->filter_len);
    return SRP_ESPNOW_CONFIG_HDR_LEN + (size_t)c->filter_len;
}

bool srp_espnow_config_get(const uint8_t *in, size_t len, srp_espnow_config_t *c)
{
    if (len < SRP_ESPNOW_CONFIG_HDR_LEN || in[2] > SRP_ESPNOW_FILTER_MAX || (in[1] & ~SRP_ESPNOW_CFG_FILTER) ||
        len < SRP_ESPNOW_CONFIG_HDR_LEN + (size_t)in[2]) {
        return false;
    }
    memset(c, 0, sizeof(*c));
    c->channel = in[0];
    c->flags = in[1];
    c->filter_len = in[2];
    memcpy(c->filter, in + SRP_ESPNOW_CONFIG_HDR_LEN, in[2]);
    return true;
}

size_t srp_espnow_send_put(uint8_t *out, size_t cap, const srp_espnow_send_t *s)
{
    if (s->len == 0 || s->len > SRP_ESPNOW_DATA_MAX || !s->data || cap < SRP_ESPNOW_SEND_HDR_LEN + (size_t)s->len) {
        return 0;
    }
    memcpy(out, s->dest, SRP_ESPNOW_MAC_LEN);
    memcpy(out + SRP_ESPNOW_SEND_HDR_LEN, s->data, s->len);
    return SRP_ESPNOW_SEND_HDR_LEN + (size_t)s->len;
}

bool srp_espnow_send_get(const uint8_t *in, size_t len, srp_espnow_send_t *s)
{
    if (len <= SRP_ESPNOW_SEND_HDR_LEN || len > SRP_ESPNOW_SEND_HDR_LEN + SRP_ESPNOW_DATA_MAX) {
        return false;
    }
    memcpy(s->dest, in, SRP_ESPNOW_MAC_LEN);
    s->len = (uint8_t)(len - SRP_ESPNOW_SEND_HDR_LEN);
    s->data = in + SRP_ESPNOW_SEND_HDR_LEN;
    return true;
}

size_t srp_espnow_send_id_put(uint8_t *out, size_t cap, uint16_t send_id)
{
    if (cap < SRP_ESPNOW_SEND_REPLY_LEN) {
        return 0;
    }
    srp_put16(out, send_id);
    return SRP_ESPNOW_SEND_REPLY_LEN;
}

bool srp_espnow_send_id_get(const uint8_t *in, size_t len, uint16_t *send_id)
{
    if (len < SRP_ESPNOW_SEND_REPLY_LEN) {
        return false;
    }
    *send_id = srp_get16(in);
    return true;
}

size_t srp_espnow_sent_put(uint8_t *out, size_t cap, const srp_espnow_sent_t *s)
{
    if (s->status > SRP_ESPNOW_SENT_FAILED || cap < SRP_ESPNOW_SENT_LEN) {
        return 0;
    }
    srp_put16(out, s->send_id);
    out[2] = s->status;
    return SRP_ESPNOW_SENT_LEN;
}

bool srp_espnow_sent_get(const uint8_t *in, size_t len, srp_espnow_sent_t *s)
{
    if (len < SRP_ESPNOW_SENT_LEN || in[2] > SRP_ESPNOW_SENT_FAILED) {
        return false;
    }
    s->send_id = srp_get16(in);
    s->status = in[2];
    return true;
}

size_t srp_espnow_rx_put(uint8_t *out, size_t cap, const srp_espnow_rx_t *r)
{
    if (r->len == 0 || r->len > SRP_ESPNOW_DATA_MAX || !r->data || cap < SRP_ESPNOW_RX_HDR_LEN + (size_t)r->len) {
        return 0;
    }
    memcpy(out, r->src, SRP_ESPNOW_MAC_LEN);
    out[6] = (uint8_t)r->rssi;
    out[7] = r->channel;
    srp_put32(out + 8, r->t_ms);
    memcpy(out + SRP_ESPNOW_RX_HDR_LEN, r->data, r->len);
    return SRP_ESPNOW_RX_HDR_LEN + (size_t)r->len;
}

bool srp_espnow_rx_get(const uint8_t *in, size_t len, srp_espnow_rx_t *r)
{
    if (len <= SRP_ESPNOW_RX_HDR_LEN || len > SRP_ESPNOW_RX_HDR_LEN + SRP_ESPNOW_DATA_MAX) {
        return false;
    }
    memcpy(r->src, in, SRP_ESPNOW_MAC_LEN);
    r->rssi = (int8_t)in[6];
    r->channel = in[7];
    r->t_ms = srp_get32(in + 8);
    r->len = (uint8_t)(len - SRP_ESPNOW_RX_HDR_LEN);
    r->data = in + SRP_ESPNOW_RX_HDR_LEN;
    return true;
}

size_t srp_espnow_stat_put(uint8_t *out, size_t cap, const srp_espnow_stat_t *s)
{
    if (cap < SRP_ESPNOW_STAT_LEN) {
        return 0;
    }
    srp_put32(out, s->rx);
    srp_put32(out + 4, s->rx_dropped);
    srp_put32(out + 8, s->rx_filtered);
    srp_put32(out + 12, s->tx);
    srp_put32(out + 16, s->tx_fail);
    out[20] = s->channel;
    memcpy(out + 21, s->own_mac, SRP_ESPNOW_MAC_LEN);
    return SRP_ESPNOW_STAT_LEN;
}

bool srp_espnow_stat_get(const uint8_t *in, size_t len, srp_espnow_stat_t *s)
{
    if (len < SRP_ESPNOW_STAT_LEN) {
        return false;
    }
    s->rx = srp_get32(in);
    s->rx_dropped = srp_get32(in + 4);
    s->rx_filtered = srp_get32(in + 8);
    s->tx = srp_get32(in + 12);
    s->tx_fail = srp_get32(in + 16);
    s->channel = in[20];
    memcpy(s->own_mac, in + 21, SRP_ESPNOW_MAC_LEN);
    return true;
}

bool srp_espnow_channel_ok(uint8_t region, uint8_t channel)
{
    if (region == SRP_REGION_LAB) {
        return (channel >= 1 && channel <= CHAN_2G_MAX_LAB) ||
               (channel >= CHAN_5G_MIN_LAB && channel <= CHAN_5G_MAX_LAB);
    }
    if (channel >= 1 && channel <= CHAN_2G_MAX_US) {
        return true;
    }
    /* 5 GHz without DFS: UNII-1 (36-48) and UNII-3 up to 165 */
    static const uint8_t ok5[] = {36, 40, 44, 48, 149, 153, 157, 161, 165};
    for (size_t i = 0; i < sizeof(ok5); i++) {
        if (channel == ok5[i]) {
            return true;
        }
    }
    return false;
}

bool srp_espnow_filter_match(const srp_espnow_config_t *c, const uint8_t *data, size_t len)
{
    if (!(c->flags & SRP_ESPNOW_CFG_FILTER) || c->filter_len == 0) {
        return true;
    }
    return len >= c->filter_len && memcmp(data, c->filter, c->filter_len) == 0;
}
