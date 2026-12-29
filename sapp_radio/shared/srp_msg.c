/* Sentinel radio protocol: payload codecs and names (srp_msg.h). */
#include <string.h>
#include "srp_msg.h"

size_t srp_hello_put(uint8_t *out, size_t cap, const srp_hello_t *h)
{
    if (cap < SRP_HELLO_LEN) {
        return 0;
    }
    out[0] = h->proto_major;
    out[1] = h->proto_minor;
    memcpy(out + 2, h->mac, 6);
    srp_put32(out + 8, h->caps);
    srp_put16(out + 12, h->max_payload);
    srp_put32(out + 14, h->max_baud);
    out[18] = h->region;
    out[19] = h->mode;
    memset(out + 20, 0, 32);
    for (size_t i = 0; i < sizeof(h->fw_version) - 1 && h->fw_version[i]; i++) {
        out[20 + i] = (uint8_t)h->fw_version[i];
    }
    return SRP_HELLO_LEN;
}

bool srp_hello_get(const uint8_t *in, size_t len, srp_hello_t *h)
{
    if (len < SRP_HELLO_LEN) {
        return false;
    }
    memset(h, 0, sizeof(*h));
    h->proto_major = in[0];
    h->proto_minor = in[1];
    memcpy(h->mac, in + 2, 6);
    h->caps = srp_get32(in + 8);
    h->max_payload = srp_get16(in + 12);
    h->max_baud = srp_get32(in + 14);
    h->region = in[18];
    h->mode = in[19];
    memcpy(h->fw_version, in + 20, sizeof(h->fw_version) - 1);
    h->fw_version[sizeof(h->fw_version) - 1] = '\0';
    return true;
}

size_t srp_status_put(uint8_t *out, size_t cap, const srp_status_t *s)
{
    if (cap < SRP_STATUS_LEN_FULL) {
        return 0;
    }
    srp_put32(out + 0, s->uptime_ms);
    srp_put32(out + 4, s->free_heap);
    srp_put32(out + 8, s->min_free_heap);
    srp_put32(out + 12, s->rx_frames);
    srp_put32(out + 16, s->rx_bad);
    srp_put32(out + 20, s->rx_skipped);
    srp_put32(out + 24, s->baud);
    out[28] = s->mode;
    out[29] = s->region;
    out[30] = s->reset_reason;
    srp_put16(out + 31, s->fpv_queue_kb);
    return SRP_STATUS_LEN_FULL;
}

bool srp_status_get(const uint8_t *in, size_t len, srp_status_t *s)
{
    if (len < SRP_STATUS_LEN) {
        return false;
    }
    s->uptime_ms = srp_get32(in + 0);
    s->free_heap = srp_get32(in + 4);
    s->min_free_heap = srp_get32(in + 8);
    s->rx_frames = srp_get32(in + 12);
    s->rx_bad = srp_get32(in + 16);
    s->rx_skipped = srp_get32(in + 20);
    s->baud = srp_get32(in + 24);
    s->mode = in[28];
    s->region = in[29];
    s->reset_reason = in[30];
    s->fpv_queue_kb = len >= SRP_STATUS_LEN_FULL ? srp_get16(in + 31) : 0;
    return true;
}

const char *srp_err_str(int code)
{
    switch (code) {
    case SRP_OK:              return "ok";
    case SRP_ERR_UNKNOWN:     return "unknown message";
    case SRP_ERR_BAD_PAYLOAD: return "bad request";
    case SRP_ERR_BUSY:        return "busy";
    case SRP_ERR_DENIED:      return "not allowed";
    case SRP_ERR_UNSUPPORTED: return "not in this C5 firmware";
    case SRP_ERR_NO_MODULE:   return "module not fitted";
    case SRP_ERR_INTERNAL:    return "C5 internal error";
    case SRP_ERR_MODE:        return "radio mode not running";
    case SRP_ERR_NO_NETWORK:  return "not on a network";
    case SRP_E_TIMEOUT:       return "no answer from the C5";
    case SRP_E_IO:            return "link error";
    case SRP_E_TOO_BIG:       return "request too long";
    case SRP_E_REPLY:         return "reply too short";
    case SRP_E_BAUD:          return "link rate change failed";
    case SRP_E_BUSY:          return "link busy";
    default:                  return "error";
    }
}

const char *srp_mode_str(uint8_t mode)
{
    switch (mode) {
    case SRP_MODE_IDLE:   return "idle";
    case SRP_MODE_802154: return "802.15.4";
    case SRP_MODE_OT_RCP: return "thread-rcp";
    case SRP_MODE_WIFI:   return "wifi";
    case SRP_MODE_BLE:    return "ble";
    case SRP_MODE_ESPNOW: return "esp-now";
    case SRP_MODE_FPV:    return "fpv";
    case SRP_MODE_ZIGBEE: return "zigbee";
    case SRP_MODE_WIFI_PROMISC: return "wifi-promisc";
    default:              return "?";
    }
}

const char *srp_region_str(uint8_t region)
{
    switch (region) {
    case SRP_REGION_NONE:  return "none";
    case SRP_REGION_US_CA: return "US/Canada";
    case SRP_REGION_LAB:   return "Licensed Laboratory";
    default:               return "?";
    }
}
