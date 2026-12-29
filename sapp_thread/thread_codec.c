/* Dataset TLVs and table-entry decodings (see thread_codec.h). */
#include "thread_codec.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static int hexval(int c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c = tolower(c);
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

int thc_hex_to_bin(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = 0;
    int hi = -1;
    if (!hex || !out) {
        return -1;
    }
    for (const char *p = hex; *p; p++) {
        if (hi < 0 && (*p == ' ' || *p == ':' || *p == '-' || *p == '\n' || *p == '\r' || *p == '\t')) {
            continue;
        }
        int v = hexval((unsigned char)*p);
        if (v < 0) {
            return -1;
        }
        if (hi < 0) {
            hi = v;
        } else {
            if (n >= cap) {
                return -1;
            }
            out[n++] = (uint8_t)(hi << 4 | v);
            hi = -1;
        }
    }
    return hi < 0 ? (int)n : -1;
}

size_t thc_bin_to_hex(const uint8_t *in, size_t n, char *out, size_t cap)
{
    static const char d[] = "0123456789abcdef";
    if (!out || cap < 2 * n + 1 || (n && !in)) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = d[in[i] >> 4];
        out[2 * i + 1] = d[in[i] & 15];
    }
    out[2 * n] = 0;
    return 2 * n;
}

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

static uint32_t reverse32(uint32_t v)
{
    uint32_t r = 0;
    for (int i = 0; i < 32; i++) {
        r = (r << 1) | ((v >> i) & 1);
    }
    return r;
}

thc_err_t thc_parse(const uint8_t *t, size_t n, thc_dataset_t *ds)
{
    if (!ds || (n && !t)) {
        return THC_ERR_TLV;
    }
    memset(ds, 0, sizeof(*ds));
    if (n > THC_TLVS_MAX) {
        return THC_ERR_LONG;
    }
    for (size_t at = 0; at < n;) {
        if (at + 2 > n || t[at + 1] == 0xFF || at + 2 + t[at + 1] > n) {
            return THC_ERR_TLV;     /* runs past the end; extended lengths do not fit a dataset */
        }
        uint8_t type = t[at], len = t[at + 1];
        const uint8_t *v = t + at + 2;
        at += 2u + len;
        switch (type) {
        case THC_TLV_CHANNEL:
            if (len != 3) {
                return THC_ERR_TLV;
            }
            ds->channel_page = v[0];
            ds->channel = be16(v + 1);
            ds->has_channel = true;
            break;
        case THC_TLV_PANID:
            if (len != 2) {
                return THC_ERR_TLV;
            }
            ds->pan_id = be16(v);
            ds->has_pan_id = true;
            break;
        case THC_TLV_EXTPANID:
        case THC_TLV_MESHLOCALPREFIX:
            if (len != 8) {
                return THC_ERR_TLV;
            }
            memcpy(type == THC_TLV_EXTPANID ? ds->ext_pan_id : ds->mesh_local, v, 8);
            *(type == THC_TLV_EXTPANID ? &ds->has_ext_pan_id : &ds->has_mesh_local) = true;
            break;
        case THC_TLV_NETWORKNAME:
            if (len < 1 || len > 16) {
                return THC_ERR_TLV;
            }
            memcpy(ds->name, v, len);
            ds->name[len] = 0;
            ds->has_name = true;
            break;
        case THC_TLV_PSKC:
        case THC_TLV_NETWORKKEY:
            if (len != 16) {
                return THC_ERR_TLV;
            }
            memcpy(type == THC_TLV_PSKC ? ds->pskc : ds->network_key, v, 16);
            *(type == THC_TLV_PSKC ? &ds->has_pskc : &ds->has_network_key) = true;
            break;
        case THC_TLV_SECURITYPOLICY:
            if (len != 3 && len != 4) {
                return THC_ERR_TLV;
            }
            ds->rotation_hours = be16(v);
            ds->policy_flags[0] = v[2];
            ds->policy_flags[1] = len == 4 ? v[3] : 0;
            ds->policy_len = len;
            ds->has_policy = true;
            break;
        case THC_TLV_ACTIVETIMESTAMP: {
            if (len != 8) {
                return THC_ERR_TLV;
            }
            uint64_t s = 0;
            for (int i = 0; i < 6; i++) {
                s = s << 8 | v[i];
            }
            uint16_t tu = be16(v + 6);
            ds->active_seconds = s;
            ds->active_ticks = tu >> 1;
            ds->active_authoritative = tu & 1;
            ds->has_active_ts = true;
            break;
        }
        case THC_TLV_CHANNELMASK:
            /* Entries: page, mask length, mask (bit 7 of the first byte is channel 0). Page 0 only. */
            for (size_t e = 0; e < len;) {
                if (e + 2 > len || e + 2 + v[e + 1] > len) {
                    return THC_ERR_TLV;
                }
                if (v[e] == 0 && v[e + 1] == 4) {
                    uint32_t m = (uint32_t)v[e + 2] << 24 | (uint32_t)v[e + 3] << 16 | (uint32_t)v[e + 4] << 8 | v[e + 5];
                    ds->channel_mask = reverse32(m);
                    ds->has_channel_mask = true;
                }
                e += 2u + v[e + 1];
            }
            break;
        default:
            ds->unknown++;
            break;
        }
    }
    return THC_OK;
}

thc_err_t thc_parse_for_join(const uint8_t *tlvs, size_t n, thc_dataset_t *ds)
{
    thc_err_t e = thc_parse(tlvs, n, ds);
    if (e == THC_OK && !(ds->has_channel && ds->has_pan_id && ds->has_ext_pan_id && ds->has_name &&
                         ds->has_network_key && ds->has_mesh_local && ds->has_active_ts)) {
        e = THC_ERR_MISSING;
    }
    return e;
}

static bool tlv(uint8_t *out, size_t cap, size_t *n, uint8_t type, const uint8_t *v, uint8_t len)
{
    if (*n + 2u + len > cap) {
        return false;
    }
    out[(*n)++] = type;
    out[(*n)++] = len;
    memcpy(out + *n, v, len);
    *n += len;
    return true;
}

size_t thc_format(const thc_dataset_t *ds, uint8_t *out, size_t cap)
{
    size_t n = 0;
    uint8_t v[16];
    bool ok = true;
    if (!ds || !out) {
        return 0;
    }
    if (cap > THC_TLVS_MAX) {
        cap = THC_TLVS_MAX;
    }
    if (ds->has_channel) {
        v[0] = ds->channel_page;
        v[1] = (uint8_t)(ds->channel >> 8);
        v[2] = (uint8_t)ds->channel;
        ok = ok && tlv(out, cap, &n, THC_TLV_CHANNEL, v, 3);
    }
    if (ds->has_pan_id) {
        v[0] = (uint8_t)(ds->pan_id >> 8);
        v[1] = (uint8_t)ds->pan_id;
        ok = ok && tlv(out, cap, &n, THC_TLV_PANID, v, 2);
    }
    if (ds->has_ext_pan_id) {
        ok = ok && tlv(out, cap, &n, THC_TLV_EXTPANID, ds->ext_pan_id, 8);
    }
    if (ds->has_name) {
        size_t l = 0;
        while (l < sizeof(ds->name) && ds->name[l]) {
            l++;
        }
        ok = ok && l >= 1 && l <= 16 && tlv(out, cap, &n, THC_TLV_NETWORKNAME, (const uint8_t *)ds->name, (uint8_t)l);
    }
    if (ds->has_pskc) {
        ok = ok && tlv(out, cap, &n, THC_TLV_PSKC, ds->pskc, 16);
    }
    if (ds->has_network_key) {
        ok = ok && tlv(out, cap, &n, THC_TLV_NETWORKKEY, ds->network_key, 16);
    }
    if (ds->has_mesh_local) {
        ok = ok && tlv(out, cap, &n, THC_TLV_MESHLOCALPREFIX, ds->mesh_local, 8);
    }
    if (ds->has_policy) {
        uint8_t len = ds->policy_len == 4 ? 4 : 3;
        v[0] = (uint8_t)(ds->rotation_hours >> 8);
        v[1] = (uint8_t)ds->rotation_hours;
        v[2] = ds->policy_flags[0];
        v[3] = ds->policy_flags[1];
        ok = ok && tlv(out, cap, &n, THC_TLV_SECURITYPOLICY, v, len);
    }
    if (ds->has_active_ts) {
        ok = ok && ds->active_seconds < (1ull << 48) && ds->active_ticks < 0x8000;
        for (int i = 0; i < 6; i++) {
            v[i] = (uint8_t)(ds->active_seconds >> (8 * (5 - i)));
        }
        uint16_t tu = (uint16_t)(ds->active_ticks << 1 | (ds->active_authoritative ? 1 : 0));
        v[6] = (uint8_t)(tu >> 8);
        v[7] = (uint8_t)tu;
        ok = ok && tlv(out, cap, &n, THC_TLV_ACTIVETIMESTAMP, v, 8);
    }
    if (ds->has_channel_mask) {
        uint32_t m = reverse32(ds->channel_mask);
        v[0] = 0;
        v[1] = 4;
        v[2] = (uint8_t)(m >> 24);
        v[3] = (uint8_t)(m >> 16);
        v[4] = (uint8_t)(m >> 8);
        v[5] = (uint8_t)m;
        ok = ok && tlv(out, cap, &n, THC_TLV_CHANNELMASK, v, 6);
    }
    return ok ? n : 0;
}

size_t thc_describe(const thc_dataset_t *ds, char *out, size_t cap)
{
    char xp[17] = "-", ml[17] = "-";
    if (!out || !cap) {
        return 0;
    }
    if (!ds) {
        out[0] = 0;
        return 0;
    }
    if (ds->has_ext_pan_id) {
        thc_bin_to_hex(ds->ext_pan_id, 8, xp, sizeof(xp));
    }
    if (ds->has_mesh_local) {
        thc_bin_to_hex(ds->mesh_local, 8, ml, sizeof(ml));
    }
    char name[17 * 4 + 1];  /* the name, with bytes that are not printable ASCII as \xNN */
    size_t k = 0;
    for (size_t i = 0; ds->has_name && ds->name[i] && i < 16; i++) {
        unsigned char c = (unsigned char)ds->name[i];
        k += (size_t)snprintf(name + k, sizeof(name) - k, (c >= 0x20 && c < 0x7F) ? "%c" : "\\x%02x", c);
    }
    name[k] = 0;
    int r = snprintf(out, cap,
                     "name \"%s\", channel %u, PAN 0x%04x, ext PAN %s, mesh-local %s, active %llu, network key %s, "
                     "PSKc %s",
                     ds->has_name ? name : "-", ds->has_channel ? ds->channel : 0, ds->has_pan_id ? ds->pan_id : 0xFFFF,
                     xp, ml, (unsigned long long)ds->active_seconds, ds->has_network_key ? "set" : "missing",
                     ds->has_pskc ? "set" : "missing");
    return r < 0 ? 0 : ((size_t)r < cap ? (size_t)r : cap - 1);
}

const char *thc_err_str(thc_err_t e)
{
    switch (e) {
    case THC_OK:
        return "ok";
    case THC_ERR_HEX:
        return "not hex";
    case THC_ERR_LONG:
        return "longer than 254 bytes";
    case THC_ERR_TLV:
        return "a TLV is cut short or has the wrong length";
    case THC_ERR_MISSING:
        return "a field a join needs is missing";
    }
    return "?";
}

uint8_t thc_link_quality(int margin_db)
{
    return margin_db > 20 ? 3 : margin_db > 10 ? 2 : margin_db > 2 ? 1 : 0;
}

int thc_link_margin(int8_t rssi, int8_t noise_floor)
{
    if (rssi == 127 || rssi <= noise_floor) {
        return 0;
    }
    return rssi - noise_floor;
}
