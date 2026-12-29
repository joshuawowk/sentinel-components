/*
 * FPV video mode codecs and the frame assembler (srp_fpv.h). Plain C.
 */
#include "srp_fpv.h"
#include <string.h>

bool srp_fpv_channel_ok(uint8_t ch)
{
    if (ch >= 1 && ch <= 11) {
        return true;
    }
    if (ch % 4 != 0 && ch % 4 != 1) {
        return false;
    }
    return (ch >= 36 && ch <= 64 && ch % 4 == 0) || (ch >= 100 && ch <= 144 && ch % 4 == 0) ||
           (ch >= 149 && ch <= 165 && ch % 4 == 1);
}

size_t srp_fpv_scan_channels(uint8_t bands, uint8_t *out, size_t cap)
{
    size_t n = 0;
    if (bands & 1u) {
        for (uint8_t ch = 1; ch <= 11 && n < cap; ch++) {
            out[n++] = ch;
        }
    }
    if (bands & 2u) {
        for (unsigned ch = 36; ch <= 165 && n < cap; ch++) {
            if (srp_fpv_channel_ok((uint8_t)ch)) {
                out[n++] = (uint8_t)ch;
            }
        }
    }
    return n;
}

size_t srp_fpv_config_put(uint8_t *out, size_t cap, const srp_fpv_config_t *c)
{
    if (cap < SRP_FPV_CONFIG_LEN) {
        return 0;
    }
    memset(out, 0, SRP_FPV_CONFIG_LEN);
    out[0] = c->channel;
    out[1] = c->flags;
    srp_put16(out + 2, c->air_id);
    out[4] = c->max_fps;
    return SRP_FPV_CONFIG_LEN;
}

bool srp_fpv_config_get(const uint8_t *in, size_t len, srp_fpv_config_t *c)
{
    if (len < SRP_FPV_CONFIG_LEN) {
        return false;
    }
    c->channel = in[0];
    c->flags = in[1];
    c->air_id = srp_get16(in + 2);
    c->max_fps = in[4];
    return (c->flags & (uint8_t)~SRP_FPV_F_ALL) == 0;
}

size_t srp_fpv_stat_put(uint8_t *out, size_t cap, const srp_fpv_stat_t *s)
{
    if (cap < SRP_FPV_STAT_LEN) {
        return 0;
    }
    const uint32_t v[12] = {s->frames,       s->bad,          s->other_version, s->dropped,
                            s->blocks_ok,    s->blocks_fec,   s->blocks_lost,   s->vframes_seen,
                            s->vframes_sent, s->vframes_skipped, s->vframes_broken, s->bytes_sent};
    for (int i = 0; i < 12; i++) {
        srp_put32(out + 4 * i, v[i]);
    }
    srp_put16(out + 48, s->air_id);
    srp_put16(out + 50, s->gs_id);
    out[52] = (uint8_t)s->rssi;
    out[53] = s->channel;
    out[54] = s->version_seen;
    out[55] = s->fec_k;
    out[56] = s->scanning;
    out[57] = s->flags;
    srp_put16(out + 58, s->queue_kb);
    return SRP_FPV_STAT_LEN;
}

bool srp_fpv_stat_get(const uint8_t *in, size_t len, srp_fpv_stat_t *s)
{
    if (len < SRP_FPV_STAT_LEN) {
        return false;
    }
    uint32_t *v[12] = {&s->frames,       &s->bad,          &s->other_version, &s->dropped,
                       &s->blocks_ok,    &s->blocks_fec,   &s->blocks_lost,   &s->vframes_seen,
                       &s->vframes_sent, &s->vframes_skipped, &s->vframes_broken, &s->bytes_sent};
    for (int i = 0; i < 12; i++) {
        *v[i] = srp_get32(in + 4 * i);
    }
    s->air_id = srp_get16(in + 48);
    s->gs_id = srp_get16(in + 50);
    s->rssi = (int8_t)in[52];
    s->channel = in[53];
    s->version_seen = in[54];
    s->fec_k = in[55];
    s->scanning = in[56];
    s->flags = in[57];
    s->queue_kb = srp_get16(in + 58);
    return true;
}

size_t srp_fpv_part_put(uint8_t *out, size_t cap, const srp_fpv_part_t *p)
{
    size_t n = SRP_FPV_PART_HDR_LEN + p->len;
    if (p->len > SRP_FPV_PART_MAX || n > cap) {
        return 0;
    }
    srp_put32(out, p->frame);
    out[4] = p->part;
    out[5] = p->flags;
    out[6] = p->resolution;
    out[7] = (uint8_t)p->rssi;
    if (p->len) {
        memcpy(out + SRP_FPV_PART_HDR_LEN, p->data, p->len);
    }
    return n;
}

bool srp_fpv_part_get(const uint8_t *in, size_t len, srp_fpv_part_t *p)
{
    if (len < SRP_FPV_PART_HDR_LEN || len - SRP_FPV_PART_HDR_LEN > SRP_FPV_PART_MAX) {
        return false;
    }
    p->frame = srp_get32(in);
    p->part = in[4];
    p->flags = in[5];
    p->resolution = in[6];
    p->rssi = (int8_t)in[7];
    p->len = (uint16_t)(len - SRP_FPV_PART_HDR_LEN);
    p->data = in + SRP_FPV_PART_HDR_LEN;
    return true;
}

size_t srp_fpv_air_put(uint8_t *out, size_t cap, const srp_fpv_air_t *a)
{
    if (cap < SRP_FPV_AIR_LEN) {
        return 0;
    }
    srp_put16(out, a->air_id);
    srp_put16(out + 2, a->gs_id);
    out[4] = a->version;
    out[5] = a->flags;
    out[6] = a->resolution;
    out[7] = a->fps_limit;
    out[8] = a->quality;
    out[9] = (uint8_t)a->wifi_power;
    out[10] = a->wifi_rate;
    out[11] = a->wifi_channel;
    out[12] = a->fec_k;
    out[13] = a->fec_n;
    memcpy(out + 14, a->stats, sizeof(a->stats));
    return SRP_FPV_AIR_LEN;
}

bool srp_fpv_air_get(const uint8_t *in, size_t len, srp_fpv_air_t *a)
{
    if (len < SRP_FPV_AIR_LEN) {
        return false;
    }
    a->air_id = srp_get16(in);
    a->gs_id = srp_get16(in + 2);
    a->version = in[4];
    a->flags = in[5];
    a->resolution = in[6];
    a->fps_limit = in[7];
    a->quality = in[8];
    a->wifi_power = (int8_t)in[9];
    a->wifi_rate = in[10];
    a->wifi_channel = in[11];
    a->fec_k = in[12];
    a->fec_n = in[13];
    memcpy(a->stats, in + 14, sizeof(a->stats));
    return true;
}

size_t srp_fpv_scan_put(uint8_t *out, size_t cap, const srp_fpv_scan_t *s)
{
    if (cap < SRP_FPV_SCAN_LEN) {
        return 0;
    }
    out[0] = s->bands;
    out[1] = 0;
    srp_put16(out + 2, s->dwell_ms);
    return SRP_FPV_SCAN_LEN;
}

bool srp_fpv_scan_get(const uint8_t *in, size_t len, srp_fpv_scan_t *s)
{
    if (len < SRP_FPV_SCAN_LEN) {
        return false;
    }
    s->bands = in[0];
    s->dwell_ms = srp_get16(in + 2);
    if (s->dwell_ms == 0) {
        s->dwell_ms = SRP_FPV_SCAN_DWELL_DEFAULT;
    }
    return s->bands >= 1 && s->bands <= 3 && s->dwell_ms >= 50 && s->dwell_ms <= 2000;
}

size_t srp_fpv_found_put(uint8_t *out, size_t cap, const srp_fpv_found_t *f, size_t n)
{
    if (n > SRP_FPV_FOUND_MAX || cap < 1 + n * SRP_FPV_FOUND_LEN) {
        return 0;
    }
    out[0] = (uint8_t)n;
    for (size_t i = 0; i < n; i++) {
        uint8_t *o = out + 1 + i * SRP_FPV_FOUND_LEN;
        o[0] = f[i].channel;
        srp_put16(o + 1, f[i].air_id);
        srp_put16(o + 3, f[i].gs_id);
        srp_put16(o + 5, f[i].packets);
        o[7] = (uint8_t)f[i].rssi;
        o[8] = f[i].resolution;
        o[9] = 0;
    }
    return 1 + n * SRP_FPV_FOUND_LEN;
}

int srp_fpv_found_get(const uint8_t *in, size_t len, srp_fpv_found_t *f, size_t max)
{
    if (len < 1) {
        return -1;
    }
    size_t n = in[0];
    if (n > SRP_FPV_FOUND_MAX || len < 1 + n * SRP_FPV_FOUND_LEN) {
        return -1;
    }
    size_t got = n < max ? n : max;
    for (size_t i = 0; i < got; i++) {
        const uint8_t *p = in + 1 + i * SRP_FPV_FOUND_LEN;
        f[i].channel = p[0];
        f[i].air_id = srp_get16(p + 1);
        f[i].gs_id = srp_get16(p + 3);
        f[i].packets = srp_get16(p + 5);
        f[i].rssi = (int8_t)p[7];
        f[i].resolution = p[8];
    }
    return (int)got;
}

void srp_fpv_asm_init(srp_fpv_asm_t *a, uint8_t *buf, size_t cap)
{
    memset(a, 0, sizeof(*a));
    a->buf = buf;
    a->cap = cap;
}

static srp_fpv_asm_result_t asm_drop(srp_fpv_asm_t *a)
{
    if (a->active) {
        a->dropped++;
    }
    a->active = false;
    a->len = 0;
    return SRP_FPV_ASM_DROP;
}

srp_fpv_asm_result_t srp_fpv_asm_feed(srp_fpv_asm_t *a, const srp_fpv_part_t *p)
{
    if (p->flags & SRP_FPV_P_ABORT) {
        if (a->active && p->frame == a->frame) {
            return asm_drop(a);
        }
        return SRP_FPV_ASM_DROP;
    }
    if (p->part == 0) {
        if (a->active) {
            a->dropped++;           /* the one before never ended */
        }
        a->active = true;
        a->frame = p->frame;
        a->next_part = 0;
        a->len = 0;
        a->resolution = p->resolution;
        a->restored = false;
    } else if (!a->active || p->frame != a->frame || p->part != a->next_part) {
        return asm_drop(a);
    }
    if (a->len + p->len > a->cap) {
        a->too_big++;
        return asm_drop(a);
    }
    if (p->len) {
        memcpy(a->buf + a->len, p->data, p->len);
    }
    a->len += p->len;
    a->next_part++;
    a->restored |= (p->flags & SRP_FPV_P_RESTORED) != 0;
    if (p->flags & SRP_FPV_P_LAST) {
        a->active = false;
        a->done++;
        return SRP_FPV_ASM_DONE;
    }
    return SRP_FPV_ASM_MORE;
}
