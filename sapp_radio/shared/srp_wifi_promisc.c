/* Payload codecs of the Wi-Fi promiscuous mode (srp_wifi_promisc.h). Plain C, no ESP-IDF. */
#include <string.h>
#include "srp_wifi_promisc.h"

size_t srp_wifi_promisc_config_put(uint8_t *out, size_t cap, const srp_wifi_promisc_config_t *c)
{
    if (cap < SRP_WIFI_PROMISC_CONFIG_LEN) {
        return 0;
    }
    out[0] = c->channel;
    out[1] = c->secondary;
    out[2] = c->band;
    srp_put16(out + 3, c->filter_mask);
    srp_put16(out + 5, c->snaplen);
    out[7] = c->flags;
    srp_put16(out + 8, c->hop_dwell_ms);
    return SRP_WIFI_PROMISC_CONFIG_LEN;
}

bool srp_wifi_promisc_config_get(const uint8_t *in, size_t len, srp_wifi_promisc_config_t *c)
{
    if (len < SRP_WIFI_PROMISC_CONFIG_LEN) {
        return false;
    }
    c->channel = in[0];
    c->secondary = in[1];
    c->band = in[2];
    c->filter_mask = srp_get16(in + 3);
    c->snaplen = srp_get16(in + 5);
    c->flags = in[7];
    c->hop_dwell_ms = srp_get16(in + 8);
    return true;
}

size_t srp_wifi_promisc_rx_put(uint8_t *out, size_t cap, const srp_wifi_promisc_rx_t *r)
{
    if (r->cap_len == 0 || r->cap_len > SRP_WIFI_PROMISC_SNAP_MAX || r->cap_len > r->orig_len ||
        !r->bytes || cap < (size_t)SRP_WIFI_PROMISC_RX_HDR_LEN + r->cap_len) {
        return 0;
    }
    srp_put32(out, r->timestamp_us);
    out[4] = (uint8_t)r->rssi;
    out[5] = (uint8_t)r->noise_floor;
    out[6] = r->channel;
    out[7] = r->secondary;
    out[8] = r->rate;
    out[9] = r->sig_mode;
    out[10] = r->mcs;
    out[11] = r->bandwidth;
    out[12] = r->pkt_type;
    out[13] = r->flags;
    srp_put16(out + 14, r->orig_len);
    srp_put16(out + 16, r->cap_len);
    memcpy(out + SRP_WIFI_PROMISC_RX_HDR_LEN, r->bytes, r->cap_len);
    return (size_t)SRP_WIFI_PROMISC_RX_HDR_LEN + r->cap_len;
}

bool srp_wifi_promisc_rx_get(const uint8_t *in, size_t len, srp_wifi_promisc_rx_t *r)
{
    if (len < SRP_WIFI_PROMISC_RX_HDR_LEN) {
        return false;
    }
    uint16_t orig_len = srp_get16(in + 14);
    uint16_t cap_len = srp_get16(in + 16);
    if (cap_len == 0 || cap_len > SRP_WIFI_PROMISC_SNAP_MAX || cap_len > orig_len ||
        len < (size_t)SRP_WIFI_PROMISC_RX_HDR_LEN + cap_len) {
        return false;
    }
    r->timestamp_us = srp_get32(in);
    r->rssi = (int8_t)in[4];
    r->noise_floor = (int8_t)in[5];
    r->channel = in[6];
    r->secondary = in[7];
    r->rate = in[8];
    r->sig_mode = in[9];
    r->mcs = in[10];
    r->bandwidth = in[11];
    r->pkt_type = in[12];
    r->flags = in[13];
    r->orig_len = orig_len;
    r->cap_len = cap_len;
    r->bytes = in + SRP_WIFI_PROMISC_RX_HDR_LEN;
    return true;
}

size_t srp_wifi_promisc_stats_put(uint8_t *out, size_t cap, const srp_wifi_promisc_stats_t *s)
{
    if (cap < SRP_WIFI_PROMISC_STATS_LEN) {
        return 0;
    }
    srp_put32(out, s->rx_frames);
    srp_put32(out + 4, s->rx_dropped);
    srp_put32(out + 8, s->filtered);
    out[12] = s->channel;
    out[13] = s->receiving;
    return SRP_WIFI_PROMISC_STATS_LEN;
}

bool srp_wifi_promisc_stats_get(const uint8_t *in, size_t len, srp_wifi_promisc_stats_t *s)
{
    if (len < SRP_WIFI_PROMISC_STATS_LEN) {
        return false;
    }
    s->rx_frames = srp_get32(in);
    s->rx_dropped = srp_get32(in + 4);
    s->filtered = srp_get32(in + 8);
    s->channel = in[12];
    s->receiving = in[13];
    return true;
}

bool srp_wifi_promisc_channel_ok(uint8_t channel)
{
    /* 2.4 GHz: US allows 1-11. */
    if (channel >= 1 && channel <= 11) {
        return true;
    }
    /* 5 GHz US channels (20 MHz), UNII-1/2A/2C/3 and the UNII-4 pair the driver accepts. */
    static const uint8_t us5[] = {
        36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128,
        132, 136, 140, 144, 149, 153, 157, 161, 165, 173, 177,
    };
    for (size_t i = 0; i < sizeof(us5); i++) {
        if (channel == us5[i]) {
            return true;
        }
    }
    return false;
}
