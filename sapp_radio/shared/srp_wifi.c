/* Sentinel radio protocol, Wi-Fi mode: payload codecs and names (srp_wifi.h, srp_msg.h). */
#include <string.h>
#include "srp_wifi.h"

/* Offsets follow the struct fields in order, so each table below is also the wire layout. A put
 * writes the whole fixed length (unused SSID bytes become zero, so nothing from the C5's stack
 * reaches the link); a get takes the first fixed-length bytes and ignores any more, which is how
 * a payload may grow at the end in a later version. */

static uint8_t clamp_ssid(uint8_t n)
{
    return n > SRP_WIFI_SSID_MAX ? (uint8_t)SRP_WIFI_SSID_MAX : n;
}

static void put_ssid(uint8_t *out, const uint8_t *ssid, uint8_t len)
{
    memset(out, 0, SRP_WIFI_SSID_MAX);
    memcpy(out, ssid, len);
}

/* 0x20 SCAN request: u8 bands, u8 flags, u16 dwell, u8 channel */
size_t srp_wifi_scan_req_put(uint8_t *out, size_t cap, const srp_wifi_scan_req_t *r)
{
    if (cap < SRP_WIFI_SCAN_REQ_LEN) {
        return 0;
    }
    out[0] = r->bands;
    out[1] = r->flags;
    srp_put16(out + 2, r->dwell_ms);
    out[4] = r->channel;
    return SRP_WIFI_SCAN_REQ_LEN;
}

bool srp_wifi_scan_req_get(const uint8_t *in, size_t len, srp_wifi_scan_req_t *r)
{
    if (len < SRP_WIFI_SCAN_REQ_LEN) {
        return false;
    }
    r->bands = in[0];
    r->flags = in[1];
    r->dwell_ms = srp_get16(in + 2);
    r->channel = in[4];
    return true;
}

/* 0x20 SCAN event: u16 count, u8 status */
size_t srp_wifi_scan_done_put(uint8_t *out, size_t cap, const srp_wifi_scan_done_t *d)
{
    if (cap < SRP_WIFI_SCAN_DONE_LEN) {
        return 0;
    }
    srp_put16(out, d->count);
    out[2] = d->status;
    return SRP_WIFI_SCAN_DONE_LEN;
}

bool srp_wifi_scan_done_get(const uint8_t *in, size_t len, srp_wifi_scan_done_t *d)
{
    if (len < SRP_WIFI_SCAN_DONE_LEN) {
        return false;
    }
    d->count = srp_get16(in);
    d->status = in[2];
    return true;
}

/* 0x21 SCAN_GET request: u16 offset, u8 max */
size_t srp_wifi_scan_get_req_put(uint8_t *out, size_t cap, const srp_wifi_scan_get_req_t *r)
{
    if (cap < SRP_WIFI_SCAN_GET_REQ_LEN) {
        return 0;
    }
    srp_put16(out, r->offset);
    out[2] = r->max;
    return SRP_WIFI_SCAN_GET_REQ_LEN;
}

bool srp_wifi_scan_get_req_get(const uint8_t *in, size_t len, srp_wifi_scan_get_req_t *r)
{
    if (len < SRP_WIFI_SCAN_GET_REQ_LEN) {
        return false;
    }
    r->offset = srp_get16(in);
    r->max = in[2];
    return true;
}

/* 0x21 SCAN_GET record, 52 bytes */
size_t srp_wifi_ap_put(uint8_t *out, size_t cap, const srp_wifi_ap_t *a)
{
    if (cap < SRP_WIFI_AP_LEN) {
        return 0;
    }
    uint8_t n = clamp_ssid(a->ssid_len);
    memcpy(out + 0, a->bssid, 6);
    out[6] = n;
    put_ssid(out + 7, a->ssid, n);
    out[39] = a->channel;
    out[40] = a->second;
    out[41] = (uint8_t)a->rssi;
    out[42] = a->authmode;
    out[43] = a->pairwise;
    out[44] = a->group;
    out[45] = a->phy;
    out[46] = a->bandwidth;
    out[47] = a->caps;
    out[48] = (uint8_t)a->country[0];
    out[49] = (uint8_t)a->country[1];
    out[50] = a->bss_color;
    out[51] = a->center1;
    return SRP_WIFI_AP_LEN;
}

bool srp_wifi_ap_get(const uint8_t *in, size_t len, srp_wifi_ap_t *a)
{
    /* an SSID length over 32 cannot be right, and a reader must not trust it */
    if (len < SRP_WIFI_AP_LEN || in[6] > SRP_WIFI_SSID_MAX) {
        return false;
    }
    memset(a, 0, sizeof(*a));
    memcpy(a->bssid, in + 0, 6);
    a->ssid_len = in[6];
    memcpy(a->ssid, in + 7, a->ssid_len);
    a->channel = in[39];
    a->second = in[40];
    a->rssi = (int8_t)in[41];
    a->authmode = in[42];
    a->pairwise = in[43];
    a->group = in[44];
    a->phy = in[45];
    a->bandwidth = in[46];
    a->caps = in[47];
    a->country[0] = (char)in[48];
    a->country[1] = (char)in[49];
    a->bss_color = in[50];
    a->center1 = in[51];
    return true;
}

/* 0x22 CONNECT request, 106 bytes */
size_t srp_wifi_connect_put(uint8_t *out, size_t cap, const srp_wifi_connect_t *c)
{
    if (cap < SRP_WIFI_CONNECT_LEN) {
        return 0;
    }
    uint8_t n = clamp_ssid(c->ssid_len);
    uint8_t pn = c->pass_len > SRP_WIFI_PASS_MAX ? (uint8_t)SRP_WIFI_PASS_MAX : c->pass_len;
    out[0] = c->flags;
    out[1] = c->channel;
    memcpy(out + 2, c->bssid, 6);
    out[8] = n;
    put_ssid(out + 9, c->ssid, n);
    out[41] = pn;
    memset(out + 42, 0, SRP_WIFI_PASS_MAX);
    memcpy(out + 42, c->pass, pn);
    return SRP_WIFI_CONNECT_LEN;
}

bool srp_wifi_connect_get(const uint8_t *in, size_t len, srp_wifi_connect_t *c)
{
    if (len < SRP_WIFI_CONNECT_LEN) {
        return false;
    }
    uint8_t n = in[8];
    uint8_t pn = in[41];
    if (n == 0 || n > SRP_WIFI_SSID_MAX) {
        return false;
    }
    if (pn != 0 && (pn < 8 || pn > SRP_WIFI_PASS_MAX)) {
        return false;
    }
    memset(c, 0, sizeof(*c));
    c->flags = in[0];
    c->channel = in[1];
    memcpy(c->bssid, in + 2, 6);
    c->ssid_len = n;
    memcpy(c->ssid, in + 9, n);
    c->pass_len = pn;
    memcpy(c->pass, in + 42, pn);
    return true;
}

/* 0x24 STATE reply and event, 74 bytes */
size_t srp_wifi_status_put(uint8_t *out, size_t cap, const srp_wifi_status_t *s)
{
    if (cap < SRP_WIFI_STATUS_LEN) {
        return 0;
    }
    uint8_t n = clamp_ssid(s->ssid_len);
    out[0] = s->state;
    out[1] = s->reason;
    out[2] = s->flags;
    out[3] = s->channel;
    out[4] = s->second;
    out[5] = (uint8_t)s->rssi;
    out[6] = s->phy;
    out[7] = s->bandwidth;
    out[8] = s->authmode;
    memcpy(out + 9, s->bssid, 6);
    out[15] = n;
    put_ssid(out + 16, s->ssid, n);
    memcpy(out + 48, s->ip, 4);
    memcpy(out + 52, s->netmask, 4);
    memcpy(out + 56, s->gateway, 4);
    memcpy(out + 60, s->dns, 4);
    srp_put32(out + 64, s->since_ms);
    memcpy(out + 68, s->mac, 6);
    return SRP_WIFI_STATUS_LEN;
}

bool srp_wifi_status_get(const uint8_t *in, size_t len, srp_wifi_status_t *s)
{
    if (len < SRP_WIFI_STATUS_LEN || in[15] > SRP_WIFI_SSID_MAX) {
        return false;
    }
    memset(s, 0, sizeof(*s));
    s->state = in[0];
    s->reason = in[1];
    s->flags = in[2];
    s->channel = in[3];
    s->second = in[4];
    s->rssi = (int8_t)in[5];
    s->phy = in[6];
    s->bandwidth = in[7];
    s->authmode = in[8];
    memcpy(s->bssid, in + 9, 6);
    s->ssid_len = in[15];
    memcpy(s->ssid, in + 16, s->ssid_len);
    memcpy(s->ip, in + 48, 4);
    memcpy(s->netmask, in + 52, 4);
    memcpy(s->gateway, in + 56, 4);
    memcpy(s->dns, in + 60, 4);
    s->since_ms = srp_get32(in + 64);
    memcpy(s->mac, in + 68, 6);
    return true;
}

/* 0x26 FTM request: bssid[6], u8 channel, u8 frames, u8 burst period */
size_t srp_wifi_ftm_req_put(uint8_t *out, size_t cap, const srp_wifi_ftm_req_t *r)
{
    if (cap < SRP_WIFI_FTM_REQ_LEN) {
        return 0;
    }
    memcpy(out, r->bssid, 6);
    out[6] = r->channel;
    out[7] = r->frames;
    out[8] = r->burst_period;
    return SRP_WIFI_FTM_REQ_LEN;
}

bool srp_wifi_ftm_req_get(const uint8_t *in, size_t len, srp_wifi_ftm_req_t *r)
{
    if (len < SRP_WIFI_FTM_REQ_LEN) {
        return false;
    }
    memcpy(r->bssid, in, 6);
    r->channel = in[6];
    r->frames = in[7];
    r->burst_period = in[8];
    return true;
}

/* 0x26 FTM event: bssid[6], u8 status, u8 entries, u32 raw RTT, u32 estimated RTT, u32 distance */
size_t srp_wifi_ftm_put(uint8_t *out, size_t cap, const srp_wifi_ftm_t *f)
{
    if (cap < SRP_WIFI_FTM_LEN) {
        return 0;
    }
    memcpy(out, f->bssid, 6);
    out[6] = f->status;
    out[7] = f->entries;
    srp_put32(out + 8, f->rtt_raw_ns);
    srp_put32(out + 12, f->rtt_est_ns);
    srp_put32(out + 16, f->dist_cm);
    return SRP_WIFI_FTM_LEN;
}

bool srp_wifi_ftm_get(const uint8_t *in, size_t len, srp_wifi_ftm_t *f)
{
    if (len < SRP_WIFI_FTM_LEN) {
        return false;
    }
    memcpy(f->bssid, in, 6);
    f->status = in[6];
    f->entries = in[7];
    f->rtt_raw_ns = srp_get32(in + 8);
    f->rtt_est_ns = srp_get32(in + 12);
    f->dist_cm = srp_get32(in + 16);
    return true;
}

/* 0x27 CSI request: u8 on, u8 LTFs, u16 rate */
size_t srp_wifi_csi_req_put(uint8_t *out, size_t cap, const srp_wifi_csi_req_t *r)
{
    if (cap < SRP_WIFI_CSI_REQ_LEN) {
        return 0;
    }
    out[0] = r->on;
    out[1] = r->ltf;
    srp_put16(out + 2, r->rate_hz);
    return SRP_WIFI_CSI_REQ_LEN;
}

bool srp_wifi_csi_req_get(const uint8_t *in, size_t len, srp_wifi_csi_req_t *r)
{
    if (len < SRP_WIFI_CSI_REQ_LEN) {
        return false;
    }
    r->on = in[0];
    r->ltf = in[1];
    r->rate_hz = srp_get16(in + 2);
    return true;
}

/* 0x27 CSI event: u32 timestamp, i8 RSSI, i8 noise, u8 channel, u8 second, u8 rate, u8 flags,
 * u16 length, then length bytes of CSI */
size_t srp_wifi_csi_put(uint8_t *out, size_t cap, const srp_wifi_csi_t *c)
{
    if (c->len > 0 && !c->data) {
        return 0;
    }
    if (cap < SRP_WIFI_CSI_HDR_LEN || cap - SRP_WIFI_CSI_HDR_LEN < c->len) {
        return 0;
    }
    srp_put32(out, c->timestamp_us);
    out[4] = (uint8_t)c->rssi;
    out[5] = (uint8_t)c->noise_floor;
    out[6] = c->channel;
    out[7] = c->second;
    out[8] = c->rate;
    out[9] = c->flags;
    srp_put16(out + 10, c->len);
    if (c->len) {
        memcpy(out + SRP_WIFI_CSI_HDR_LEN, c->data, c->len);
    }
    return SRP_WIFI_CSI_HDR_LEN + c->len;
}

bool srp_wifi_csi_get(const uint8_t *in, size_t len, srp_wifi_csi_t *c)
{
    if (len < SRP_WIFI_CSI_HDR_LEN) {
        return false;
    }
    uint16_t n = srp_get16(in + 10);
    if (len - SRP_WIFI_CSI_HDR_LEN < n) {
        return false;
    }
    c->timestamp_us = srp_get32(in);
    c->rssi = (int8_t)in[4];
    c->noise_floor = (int8_t)in[5];
    c->channel = in[6];
    c->second = in[7];
    c->rate = in[8];
    c->flags = in[9];
    c->len = n;
    c->data = (const int8_t *)(in + SRP_WIFI_CSI_HDR_LEN);
    return true;
}

/* 0x28 PING request: target[4], u16 interval, u16 size, u16 count, u16 timeout */
size_t srp_wifi_ping_req_put(uint8_t *out, size_t cap, const srp_wifi_ping_req_t *r)
{
    if (cap < SRP_WIFI_PING_REQ_LEN) {
        return 0;
    }
    memcpy(out, r->target, 4);
    srp_put16(out + 4, r->interval_ms);
    srp_put16(out + 6, r->size);
    srp_put16(out + 8, r->count);
    srp_put16(out + 10, r->timeout_ms);
    return SRP_WIFI_PING_REQ_LEN;
}

bool srp_wifi_ping_req_get(const uint8_t *in, size_t len, srp_wifi_ping_req_t *r)
{
    if (len < SRP_WIFI_PING_REQ_LEN) {
        return false;
    }
    memcpy(r->target, in, 4);
    r->interval_ms = srp_get16(in + 4);
    r->size = srp_get16(in + 6);
    r->count = srp_get16(in + 8);
    r->timeout_ms = srp_get16(in + 10);
    return true;
}

/* 0x28 PING event: u16 seq, u8 status, u8 TTL, u32 RTT us, i8 RSSI, u8 channel */
size_t srp_wifi_ping_put(uint8_t *out, size_t cap, const srp_wifi_ping_t *p)
{
    if (cap < SRP_WIFI_PING_LEN) {
        return 0;
    }
    srp_put16(out, p->seq);
    out[2] = p->status;
    out[3] = p->ttl;
    srp_put32(out + 4, p->rtt_us);
    out[8] = (uint8_t)p->rssi;
    out[9] = p->channel;
    return SRP_WIFI_PING_LEN;
}

bool srp_wifi_ping_get(const uint8_t *in, size_t len, srp_wifi_ping_t *p)
{
    if (len < SRP_WIFI_PING_LEN) {
        return false;
    }
    p->seq = srp_get16(in);
    p->status = in[2];
    p->ttl = in[3];
    p->rtt_us = srp_get32(in + 4);
    p->rssi = (int8_t)in[8];
    p->channel = in[9];
    return true;
}

/* 0x29 CONFIG request and reply: i8 max tx dBm, u8 flags, char[2] country */
size_t srp_wifi_config_put(uint8_t *out, size_t cap, const srp_wifi_config_t *c)
{
    if (cap < SRP_WIFI_CONFIG_LEN) {
        return 0;
    }
    out[0] = (uint8_t)c->max_tx_dbm;
    out[1] = c->flags;
    out[2] = (uint8_t)c->country[0];
    out[3] = (uint8_t)c->country[1];
    return SRP_WIFI_CONFIG_LEN;
}

bool srp_wifi_config_get(const uint8_t *in, size_t len, srp_wifi_config_t *c)
{
    if (len < SRP_WIFI_CONFIG_LEN) {
        return false;
    }
    c->max_tx_dbm = (int8_t)in[0];
    c->flags = in[1];
    c->country[0] = (char)in[2];
    c->country[1] = (char)in[3];
    return true;
}

const char *srp_wifi_band_str(uint8_t channel)
{
    return channel > 14 ? "5 GHz" : "2.4 GHz";
}

const char *srp_wifi_auth_str(uint8_t authmode)
{
    /* ESP-IDF v6.1's wifi_auth_mode_t, in its order. 11 and 12 are placeholders there (the
     * WPA3 SAE-EXT modes were removed), so they have no name here. */
    static const char *const names[] = {
        "open", "WEP", "WPA-PSK", "WPA2-PSK", "WPA/WPA2-PSK", "WPA2-Enterprise", "WPA3-SAE", "WPA2/WPA3",
        "WAPI", "OWE", "WPA3-Ent-192", "?", "?", "DPP", "WPA3-Enterprise", "WPA2/WPA3-Enterprise",
        "WPA-Enterprise", "unknown",
    };
    return authmode < sizeof(names) / sizeof(names[0]) ? names[authmode] : "?";
}

const char *srp_wifi_phy_str(uint8_t phy)
{
    if (phy & SRP_WIFI_PHY_11AX) {
        return "802.11ax";
    }
    if (phy & SRP_WIFI_PHY_11AC) {
        return "802.11ac";
    }
    if (phy & SRP_WIFI_PHY_11N) {
        return "802.11n";
    }
    if (phy & SRP_WIFI_PHY_11G) {
        return "802.11g";
    }
    if (phy & SRP_WIFI_PHY_11A) {
        return "802.11a";
    }
    if (phy & SRP_WIFI_PHY_11B) {
        return "802.11b";
    }
    if (phy & SRP_WIFI_PHY_LR) {
        return "LR";
    }
    return "?";
}
