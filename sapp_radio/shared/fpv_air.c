/*
 * fpv_air: see fpv_air.h. Plain C, no ESP-IDF.
 */
#include "fpv_air.h"
#include <string.h>

const uint8_t fpv_air_mac[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
const uint8_t fpv_gs_mac[6] = {0x66, 0x55, 0x44, 0x33, 0x22, 0x11};

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* ---------------------------------------------------------------- CRC-8 */

uint8_t fpv_crc8(uint8_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    while (len--) {
        crc ^= *p++;
        for (int b = 0; b < 8; b++) {
            crc = (uint8_t)((crc & 0x80u) ? ((unsigned)crc << 1) ^ 0x07u : ((unsigned)crc << 1));
        }
    }
    return crc;
}

/* ---------------------------------------------------------------- GF(2^8) */

/*
 * The field is GF(2)[x] / (x^8 + x^4 + x^3 + x^2 + 1), generator alpha = x (2). exp[] runs twice
 * round so that exp[log a + log b] needs no reduction.
 */
static uint8_t s_exp[510];
static uint8_t s_log[256];
static bool s_gf_ready;

static void gf_init(void)
{
    if (s_gf_ready) {
        return;
    }
    unsigned v = 1;
    for (int i = 0; i < 255; i++) {
        s_exp[i] = (uint8_t)v;
        s_log[v] = (uint8_t)i;
        v <<= 1;
        if (v & 0x100u) {
            v ^= 0x11Du;
        }
    }
    for (int i = 255; i < 510; i++) {
        s_exp[i] = s_exp[i - 255];
    }
    s_log[0] = 0;       /* never used: zero is handled apart */
    s_gf_ready = true;
}

uint8_t fpv_gf_mul(uint8_t a, uint8_t b)
{
    gf_init();
    if (!a || !b) {
        return 0;
    }
    return s_exp[s_log[a] + s_log[b]];
}

static uint8_t gf_inv(uint8_t a)
{
    return a ? s_exp[255 - s_log[a]] : 0;
}

static uint8_t gf_pow_alpha(unsigned e)
{
    return s_exp[e % 255u];
}

void fpv_gf_addmul(uint8_t *dst, const uint8_t *src, uint8_t c, size_t len)
{
    gf_init();
    if (!c) {
        return;
    }
    if (c == 1) {
        for (size_t i = 0; i < len; i++) {
            dst[i] ^= src[i];
        }
        return;
    }
    /* One row of the multiplication table, then a lookup per byte. */
    uint8_t row[256];
    unsigned lc = s_log[c];
    row[0] = 0;
    for (int v = 1; v < 256; v++) {
        row[v] = s_exp[s_log[v] + lc];
    }
    for (size_t i = 0; i < len; i++) {
        dst[i] ^= row[src[i]];
    }
}

/*
 * Invert the k x k matrix m (row-major) in place by Gauss-Jordan elimination. False when it is
 * singular. k <= FPV_FEC_K_MAX.
 */
static bool gf_invert(uint8_t *m, unsigned k)
{
    uint8_t aug[FPV_FEC_K_MAX][2 * FPV_FEC_K_MAX];
    for (unsigned r = 0; r < k; r++) {
        for (unsigned c = 0; c < k; c++) {
            aug[r][c] = m[r * k + c];
            aug[r][k + c] = (uint8_t)(r == c);
        }
    }
    for (unsigned col = 0; col < k; col++) {
        unsigned piv = col;
        while (piv < k && !aug[piv][col]) {
            piv++;
        }
        if (piv == k) {
            return false;
        }
        if (piv != col) {
            for (unsigned c = 0; c < 2 * k; c++) {
                uint8_t t = aug[col][c];
                aug[col][c] = aug[piv][c];
                aug[piv][c] = t;
            }
        }
        uint8_t inv = gf_inv(aug[col][col]);
        for (unsigned c = 0; c < 2 * k; c++) {
            aug[col][c] = fpv_gf_mul(aug[col][c], inv);
        }
        for (unsigned r = 0; r < k; r++) {
            uint8_t f = aug[r][col];
            if (r == col || !f) {
                continue;
            }
            for (unsigned c = 0; c < 2 * k; c++) {
                aug[r][c] ^= fpv_gf_mul(f, aug[col][c]);
            }
        }
    }
    for (unsigned r = 0; r < k; r++) {
        for (unsigned c = 0; c < k; c++) {
            m[r * k + c] = aug[r][k + c];
        }
    }
    return true;
}

/*
 * The code's generator: an n x k Vandermonde matrix V whose row r evaluates the powers 0..k-1 at
 * the point x_r, with x_0 = 0 and x_r = alpha^(r-1) for r >= 1 (so row 0 is 1, 0, 0, ...). The
 * systematic matrix is G = V * inverse(top k rows of V): its top k rows are the identity, and
 * row j >= k gives parity packet j. Only the inverse of the top rows depends on k, so it is kept
 * for the last k asked for.
 */
static uint8_t s_top_inv[FPV_FEC_K_MAX * FPV_FEC_K_MAX];
static uint8_t s_top_k;

static uint8_t vdm(unsigned r, unsigned c)
{
    if (r == 0) {
        return (uint8_t)(c == 0);
    }
    return gf_pow_alpha((r - 1) * c);
}

static bool top_inverse(uint8_t k)
{
    if (s_top_k == k) {
        return true;
    }
    for (unsigned r = 0; r < k; r++) {
        for (unsigned c = 0; c < k; c++) {
            s_top_inv[r * k + c] = vdm(r, c);
        }
    }
    if (!gf_invert(s_top_inv, k)) {
        s_top_k = 0;
        return false;
    }
    s_top_k = k;
    return true;
}

bool fpv_fec_row(uint8_t k, uint8_t index, uint8_t *coef)
{
    gf_init();
    if (k == 0 || k > FPV_FEC_K_MAX || index >= FPV_FEC_N_MAX) {
        return false;
    }
    if (index < k) {
        for (unsigned c = 0; c < k; c++) {
            coef[c] = (uint8_t)(c == index);
        }
        return true;
    }
    if (!top_inverse(k)) {
        return false;
    }
    for (unsigned c = 0; c < k; c++) {
        uint8_t acc = 0;
        for (unsigned i = 0; i < k; i++) {
            acc ^= fpv_gf_mul(vdm(index, i), s_top_inv[i * k + c]);
        }
        coef[c] = acc;
    }
    return true;
}

bool fpv_fec_encode(uint8_t k, uint8_t index, const uint8_t *const *data, uint8_t *out, size_t len)
{
    uint8_t coef[FPV_FEC_K_MAX];
    if (index < k || !fpv_fec_row(k, index, coef)) {
        return false;
    }
    memset(out, 0, len);
    for (unsigned i = 0; i < k; i++) {
        fpv_gf_addmul(out, data[i], coef[i], len);
    }
    return true;
}

bool fpv_fec_decode(uint8_t k, const uint8_t *idx, const uint8_t *const *pkt, uint8_t *const *out, size_t len)
{
    gf_init();
    if (k == 0 || k > FPV_FEC_K_MAX) {
        return false;
    }
    uint32_t seen = 0;
    for (unsigned i = 0; i < k; i++) {
        if (idx[i] >= FPV_FEC_N_MAX || (seen & (1u << idx[i]))) {
            return false;
        }
        seen |= 1u << idx[i];
    }
    /* Row i of A is the generator row of the packet in slot i: A * data = received. */
    uint8_t a[FPV_FEC_K_MAX * FPV_FEC_K_MAX];
    for (unsigned i = 0; i < k; i++) {
        if (!fpv_fec_row(k, idx[i], &a[i * k])) {
            return false;
        }
    }
    if (!gf_invert(a, k)) {
        return false;
    }
    for (unsigned m = 0; m < k; m++) {
        if (seen & (1u << m)) {
            continue;
        }
        memset(out[m], 0, len);
        for (unsigned i = 0; i < k; i++) {
            fpv_gf_addmul(out[m], pkt[i], a[m * k + i], len);
        }
    }
    return true;
}

/* ---------------------------------------------------------------- frames */

fpv_frame_result_t fpv_frame_parse(const uint8_t *frame, size_t len, fpv_pkt_hdr_t *h, const uint8_t **data)
{
    if (len < FPV_WLAN_HDR_LEN) {
        return FPV_FRAME_SHORT;
    }
    /* A data frame (type 2, subtype 0: 0x08) sent by an air unit. Flags may differ (retry). */
    if (frame[0] != 0x08 || memcmp(frame + 10, fpv_air_mac, 6) != 0) {
        return FPV_FRAME_NOT_AIR;
    }
    if (len < FPV_WLAN_HDR_LEN + FPV_PKT_HDR_LEN) {
        return FPV_FRAME_SHORT;
    }
    const uint8_t *p = frame + FPV_WLAN_HDR_LEN;
    h->version = p[0];
    h->signature = p[1];
    h->from_id = get16(p + 2);
    h->to_id = get16(p + 4);
    h->size = get16(p + 6);
    uint32_t bi = get32(p + 8);
    h->block = bi & 0xFFFFFFu;
    h->index = (uint8_t)(bi >> 24);
    if (h->signature != FPV_PKT_SIGNATURE) {
        return FPV_FRAME_SIGNATURE;
    }
    if (h->version != FPV_PKT_VERSION) {
        return FPV_FRAME_VERSION;
    }
    if (h->size > FPV_MTU_MAX) {
        return FPV_FRAME_SIZE;
    }
    if (len < FPV_WLAN_HDR_LEN + FPV_PKT_HDR_LEN + (size_t)h->size) {
        return FPV_FRAME_SHORT;
    }
    *data = p + FPV_PKT_HDR_LEN;
    return FPV_FRAME_OK;
}

size_t fpv_frame_build(uint8_t *out, size_t cap, const fpv_pkt_hdr_t *h, const uint8_t *data, uint16_t seq)
{
    size_t n = FPV_WLAN_HDR_LEN + FPV_PKT_HDR_LEN + (size_t)h->size;
    if (h->size > FPV_MTU_MAX || n > cap) {
        return 0;
    }
    out[0] = 0x08;
    out[1] = 0x00;
    out[2] = 0x00;
    out[3] = 0x00;
    memset(out + 4, 0xFF, 6);
    memcpy(out + 10, fpv_air_mac, 6);
    memcpy(out + 16, fpv_air_mac, 6);
    put16(out + 22, (uint16_t)(seq << 4));
    uint8_t *p = out + FPV_WLAN_HDR_LEN;
    p[0] = h->version;
    p[1] = h->signature;
    put16(p + 2, h->from_id);
    put16(p + 4, h->to_id);
    put16(p + 6, h->size);
    put32(p + 8, (h->block & 0xFFFFFFu) | ((uint32_t)h->index << 24));
    if (h->size) {
        memcpy(p + FPV_PKT_HDR_LEN, data, h->size);
    }
    return n;
}

/* ---------------------------------------------------------------- messages */

static size_t fixed_len(uint8_t type)
{
    switch (type) {
    case FPV_A2G_VIDEO:
        return FPV_A2G_VIDEO_HDR_LEN;
    case FPV_A2G_OSD:
        return FPV_A2G_OSD_FIXED_LEN;
    case FPV_A2G_CONFIG:
        return FPV_A2G_CONFIG_LEN;
    default:
        return FPV_A2G_HDR_LEN;
    }
}

/* CRC over the first n bytes with the CRC byte (offset 7) taken as zero. */
static uint8_t hdr_crc(const uint8_t *p, size_t n)
{
    static const uint8_t zero = 0;
    uint8_t c = fpv_crc8(0, p, 7);
    c = fpv_crc8(c, &zero, 1);
    return fpv_crc8(c, p + 8, n - 8);
}

fpv_a2g_result_t fpv_a2g_parse(const uint8_t *p, size_t len, fpv_a2g_t *m)
{
    memset(m, 0, sizeof(*m));
    if (len < FPV_A2G_HDR_LEN) {
        return FPV_A2G_SHORT;
    }
    m->type = p[0];
    m->size = get32(p + 1);
    m->pong = p[5];
    m->version = p[6];
    m->air_id = get16(p + 8);
    m->gs_id = get16(p + 10);
    if (m->size < FPV_A2G_HDR_LEN || m->size > len) {
        return FPV_A2G_SHORT;
    }
    if (m->version != FPV_PKT_VERSION) {
        return FPV_A2G_VERSION;
    }
    if (m->type > FPV_A2G_CONFIG) {
        return FPV_A2G_UNKNOWN;
    }
    size_t fl = fixed_len(m->type);
    if (m->size < fl) {
        return FPV_A2G_SHORT;
    }
    if (hdr_crc(p, fl) != p[7]) {
        return FPV_A2G_CRC;
    }
    if (m->type == FPV_A2G_VIDEO) {
        m->resolution = p[12];
        m->part = p[13] & 0x7Fu;
        m->last = (p[13] & 0x80u) != 0;
        m->frame = get32(p + 14);
    }
    /* The OSD message's fixed part ends with the first OSD byte: its body starts there. */
    size_t body = m->type == FPV_A2G_OSD ? FPV_A2G_OSD_FIXED_LEN - 1 : fl;
    m->body = p + body;
    m->body_len = m->size - body;
    return FPV_A2G_OK;
}

static void hdr_put(uint8_t *out, uint8_t type, uint32_t size, const fpv_a2g_t *m)
{
    out[0] = type;
    put32(out + 1, size);
    out[5] = m ? m->pong : 0;
    out[6] = FPV_PKT_VERSION;
    out[7] = 0;
    put16(out + 8, m ? m->air_id : 0);
    put16(out + 10, m ? m->gs_id : 0);
}

size_t fpv_a2g_video_build(uint8_t *out, size_t cap, const fpv_a2g_t *m, const uint8_t *piece, size_t piece_len)
{
    size_t n = FPV_A2G_VIDEO_HDR_LEN + piece_len;
    if (n > cap || piece_len > FPV_VIDEO_PART_MAX) {
        return 0;
    }
    hdr_put(out, FPV_A2G_VIDEO, (uint32_t)n, m);
    out[12] = m->resolution;
    out[13] = (uint8_t)((m->part & 0x7Fu) | (m->last ? 0x80u : 0));
    put32(out + 14, m->frame);
    if (piece_len) {
        memcpy(out + FPV_A2G_VIDEO_HDR_LEN, piece, piece_len);
    }
    out[7] = hdr_crc(out, FPV_A2G_VIDEO_HDR_LEN);
    return n;
}

/*
 * Config message layout after the 12-byte header: camera settings (71 bytes: resolution, fps
 * limit, quality, then the sensor controls and 40 bytes of lens correction), channel settings
 * (5 bytes: i8 power dBm, u8 rate, u8 channel, u8 k, u8 n), misc settings (12 bytes).
 */
#define CFG_CAMERA_OFF  12u
#define CFG_CHANNEL_OFF (CFG_CAMERA_OFF + 71u)

size_t fpv_a2g_config_build(uint8_t *out, size_t cap, uint16_t air_id, uint8_t resolution, uint8_t fps_limit,
                            uint8_t quality, int8_t wifi_power, uint8_t wifi_rate, uint8_t channel, uint8_t k,
                            uint8_t n)
{
    if (cap < FPV_A2G_CONFIG_LEN) {
        return 0;
    }
    memset(out, 0, FPV_A2G_CONFIG_LEN);
    fpv_a2g_t m = {.air_id = air_id};
    hdr_put(out, FPV_A2G_CONFIG, FPV_A2G_CONFIG_LEN, &m);
    uint8_t *c = out + CFG_CAMERA_OFF;
    c[0] = resolution;
    c[1] = fps_limit;
    c[2] = quality;
    out[CFG_CHANNEL_OFF + 0] = (uint8_t)wifi_power;
    out[CFG_CHANNEL_OFF + 1] = wifi_rate;
    out[CFG_CHANNEL_OFF + 2] = channel;
    out[CFG_CHANNEL_OFF + 3] = k;
    out[CFG_CHANNEL_OFF + 4] = n;
    out[7] = hdr_crc(out, FPV_A2G_CONFIG_LEN);
    return FPV_A2G_CONFIG_LEN;
}

bool fpv_a2g_config_get(const fpv_a2g_t *m, const uint8_t *msg, fpv_air_config_t *out)
{
    if (m->type != FPV_A2G_CONFIG || m->size < FPV_A2G_CONFIG_LEN) {
        return false;
    }
    out->resolution = msg[CFG_CAMERA_OFF + 0];
    out->fps_limit = msg[CFG_CAMERA_OFF + 1];
    out->quality = msg[CFG_CAMERA_OFF + 2];
    out->wifi_power = (int8_t)msg[CFG_CHANNEL_OFF + 0];
    out->wifi_rate = msg[CFG_CHANNEL_OFF + 1];
    out->wifi_channel = msg[CFG_CHANNEL_OFF + 2];
    out->fec_k = msg[CFG_CHANNEL_OFF + 3];
    out->fec_n = msg[CFG_CHANNEL_OFF + 4];
    return true;
}

static const struct {
    uint16_t w, h;
    const char *name;
} k_res[FPV_RES_COUNT] = {
    {320, 240, "320x240"},   {400, 296, "400x296"},   {480, 320, "480x320"},   {640, 480, "640x480"},
    {640, 360, "640x360"},   {800, 600, "800x600"},   {800, 456, "800x456"},   {1024, 768, "1024x768"},
    {1024, 576, "1024x576"}, {1280, 960, "1280x960"}, {1280, 720, "1280x720"}, {1600, 1200, "1600x1200"},
};

bool fpv_res_size(uint8_t res, uint16_t *w, uint16_t *h)
{
    if (res >= FPV_RES_COUNT) {
        return false;
    }
    *w = k_res[res].w;
    *h = k_res[res].h;
    return true;
}

const char *fpv_res_name(uint8_t res)
{
    return res < FPV_RES_COUNT ? k_res[res].name : "?";
}

static const char *const k_rates[30] = {
    "2M",    "2M S",   "5.5M",   "5.5M S", "11M",    "11M S",  "6M",     "9M",     "12M",    "18M",
    "24M",   "36M",    "48M",    "54M",    "MCS0",   "MCS0 S", "MCS1",   "MCS1 S", "MCS2",   "MCS2 S",
    "MCS3",  "MCS3 S", "MCS4",   "MCS4 S", "MCS5",   "MCS5 S", "MCS6",   "MCS6 S", "MCS7",   "MCS7 S",
};

const char *fpv_rate_name(uint8_t rate)
{
    return rate < 30 ? k_rates[rate] : "?";
}

/* ---------------------------------------------------------------- statistics */

bool fpv_airstats_get(const uint8_t *r, size_t len, fpv_airstats_t *o)
{
    if (len < FPV_AIRSTATS_LEN) {
        return false;
    }
    memset(o, 0, sizeof(*o));
    o->sd_detected = r[0] & 0x01u;
    o->sd_slow = (r[0] >> 1) & 1u;
    o->sd_error = (r[0] >> 2) & 1u;
    o->wifi_rate = r[0] >> 3;
    o->wifi_queue_min = r[1] & 0x7Fu;
    o->recording = r[1] >> 7;
    o->wifi_queue_max = r[2];
    uint32_t w = get32(r + 3);
    o->sd_free_gb16 = (uint16_t)(w & 0xFFFu);
    o->sd_total_gb16 = (uint16_t)((w >> 12) & 0xFFFu);
    o->quality = (uint8_t)((w >> 24) & 0x3Fu);
    o->wifi_overflow = (w >> 30) & 1u;
    o->ov5640 = (w >> 31) & 1u;
    o->out_pps = get16(r + 7);
    o->in_pps = get16(r + 9);
    o->in_rejected_pps = get16(r + 11);
    o->rssi_dbm = (int16_t)-(int16_t)r[13];     /* sent as a positive number */
    o->noise_dbm = (int16_t)-(int16_t)r[14];
    o->capture_fps = r[15];
    o->cam_overflows = r[16];
    o->frame_min = get16(r + 17);
    o->frame_max = get16(r + 19);
    /* 21-24: serial telemetry rates, 25: RC period: not used here */
    o->wifi_channel = r[26] & 0x0Fu;
    o->resolution = r[26] >> 4;
    o->temperature_c = r[27] & 0x7Fu;
    o->overheat = r[27] >> 7;
    o->esp32 = (r[28] >> 5) & 1u;
    o->ov3660 = (r[28] >> 6) & 1u;
    o->suspended = r[28] >> 7;
    o->fec_k = r[29] & 0x0Fu;
    o->in_session = (r[29] >> 4) & 1u;
    return true;
}

/* ---------------------------------------------------------------- receiver */

#define BLOCK_BITS      24u
#define BLOCK_MASK      0xFFFFFFu
#define RESTART_GAP     100u        /* a block this far back means the air unit started again */

size_t fpv_rx_mem_size(uint8_t k_max)
{
    return (size_t)k_max * 2u * FPV_MTU_MAX;
}

bool fpv_rx_init(fpv_rx_t *rx, uint8_t k_max, void *mem, fpv_rx_packet_cb_t cb, void *ctx)
{
    if (!rx || !mem || k_max == 0 || k_max > FPV_FEC_K_MAX) {
        return false;
    }
    gf_init();
    memset(rx, 0, sizeof(*rx));
    rx->k_max = k_max;
    rx->k = FPV_FEC_K_DEFAULT <= k_max ? FPV_FEC_K_DEFAULT : k_max;
    uint8_t *p = mem;
    for (unsigned i = 0; i < k_max; i++) {
        rx->data_buf[i] = p + (size_t)i * FPV_MTU_MAX;
        rx->par_buf[i] = p + ((size_t)k_max + i) * FPV_MTU_MAX;
    }
    rx->cb = cb;
    rx->ctx = ctx;
    return true;
}

bool fpv_rx_set_k(fpv_rx_t *rx, uint8_t k)
{
    if (k == 0 || k > rx->k_max) {
        return false;
    }
    if (!rx->have_block || rx->done) {
        rx->k = k;
    } else {
        /* Mid-block: finish this one with the old k. */
        rx->k_pending = k;
    }
    return true;
}

static void deliver(fpv_rx_t *rx, unsigned i, bool restored)
{
    if (rx->cb) {
        rx->cb(rx->ctx, rx->data_buf[i], rx->size[i], restored);
    }
}

/* Hand on stored data packets in order from rx->next. */
static void flush_ready(fpv_rx_t *rx)
{
    while (rx->next < rx->k && (rx->have_data & (1u << rx->next))) {
        deliver(rx, rx->next, false);
        rx->next++;
    }
    if (rx->next == rx->k && !rx->done) {
        rx->done = true;
        if (rx->restored_any) {
            rx->st.blocks_fec++;
        } else {
            rx->st.blocks_ok++;
        }
    }
}

static void finish_block(fpv_rx_t *rx)
{
    if (rx->have_block && !rx->done) {
        /* Give up on the missing packets but hand on what arrived after them: a later message may
         * still be whole (a config or OSD message), and the video sequencer drops broken frames. */
        rx->st.blocks_lost++;
        for (unsigned i = rx->next; i < rx->k; i++) {
            if (rx->have_data & (1u << i)) {
                deliver(rx, i, false);
            } else {
                rx->st.packets_lost++;
            }
        }
        rx->done = true;
    }
}

static void start_block(fpv_rx_t *rx, uint32_t block)
{
    if (rx->k_pending) {
        rx->k = rx->k_pending;
        rx->k_pending = 0;
    }
    rx->have_block = true;
    rx->done = false;
    rx->restored_any = false;
    rx->block = block;
    rx->next = 0;
    rx->have_data = 0;
    rx->n_par = 0;
    rx->par_size = 0;
}

static void try_decode(fpv_rx_t *rx)
{
    unsigned have = 0;
    for (unsigned i = 0; i < rx->k; i++) {
        have += (rx->have_data >> i) & 1u;
    }
    if (have + rx->n_par < rx->k) {
        return;
    }
    /* Every parity packet has the block's common size; data packets of a block with parity too. */
    size_t len = rx->par_size;
    uint8_t idx[FPV_FEC_K_MAX];
    const uint8_t *pkt[FPV_FEC_K_MAX];
    uint8_t *out[FPV_FEC_K_MAX];
    unsigned n = 0, p = 0;
    for (unsigned i = 0; i < rx->k; i++) {
        out[i] = rx->data_buf[i];
        if (rx->have_data & (1u << i)) {
            idx[n] = (uint8_t)i;
            pkt[n] = rx->data_buf[i];
            n++;
        }
    }
    while (n < rx->k) {
        idx[n] = rx->par_idx[p];
        pkt[n] = rx->par_buf[p];
        n++;
        p++;
    }
    if (!fpv_fec_decode(rx->k, idx, pkt, out, len)) {
        return;
    }
    for (unsigned i = 0; i < rx->k; i++) {
        if (!(rx->have_data & (1u << i))) {
            rx->size[i] = (uint16_t)len;
        }
    }
    /* Hand on the rest in order, marking the restored ones. */
    while (rx->next < rx->k) {
        bool restored = !(rx->have_data & (1u << rx->next));
        rx->have_data |= 1u << rx->next;
        deliver(rx, rx->next, restored);
        rx->next++;
    }
    rx->restored_any = true;
    flush_ready(rx);
}

void fpv_rx_feed(fpv_rx_t *rx, const fpv_pkt_hdr_t *h, const uint8_t *data)
{
    rx->st.packets++;
    uint32_t b = h->block & BLOCK_MASK;
    if (!rx->have_block) {
        start_block(rx, b);
    } else if (b != rx->block) {
        uint32_t ahead = (b - rx->block) & BLOCK_MASK;      /* how far forward, mod 2^24 */
        uint32_t back = (rx->block - b) & BLOCK_MASK;
        if (ahead < (1u << (BLOCK_BITS - 1))) {
            finish_block(rx);
            start_block(rx, b);
        } else if (back > RESTART_GAP) {
            finish_block(rx);
            rx->st.restarts++;
            start_block(rx, b);
        } else {
            rx->st.late++;
            return;
        }
    }
    if (rx->done) {
        if (h->index < rx->k) {
            rx->st.late++;              /* parity after a complete block is normal: not counted */
        }
        return;
    }
    unsigned i = h->index;
    if (i < rx->k) {
        if (rx->have_data & (1u << i)) {
            rx->st.duplicates++;
            return;
        }
        if (i < rx->next) {             /* already handed on (restored) */
            rx->st.duplicates++;
            return;
        }
        memcpy(rx->data_buf[i], data, h->size);
        rx->size[i] = h->size;
        rx->have_data |= 1u << i;
        flush_ready(rx);
    } else if (i < FPV_FEC_N_MAX) {
        for (unsigned j = 0; j < rx->n_par; j++) {
            if (rx->par_idx[j] == i) {
                rx->st.duplicates++;
                return;
            }
        }
        if (rx->n_par >= rx->k) {
            return;                     /* already enough to decode anything */
        }
        if (rx->n_par > 0 && h->size != rx->par_size) {
            return;                     /* parity sizes differ: not one block's parity */
        }
        memcpy(rx->par_buf[rx->n_par], data, h->size);
        rx->par_idx[rx->n_par] = (uint8_t)i;
        rx->par_size = h->size;
        rx->n_par++;
    } else {
        return;
    }
    if (!rx->done && rx->n_par > 0) {
        try_decode(rx);
    }
}

void fpv_rx_reset(fpv_rx_t *rx)
{
    finish_block(rx);
    rx->have_block = false;
    rx->done = false;
    if (rx->k_pending) {
        rx->k = rx->k_pending;
        rx->k_pending = 0;
    }
}

/* ---------------------------------------------------------------- video sequencing */

void fpv_seq_init(fpv_seq_t *s)
{
    memset(s, 0, sizeof(*s));
}

fpv_seq_action_t fpv_seq_part(fpv_seq_t *s, uint32_t frame, uint8_t part, bool last, bool may_start,
                              uint32_t *abort_frame, bool *again)
{
    *again = false;
    if (part == 0) {
        if (s->sending) {
            /* The frame being sent never got its last part. */
            s->sending = false;
            s->st.broken++;
            *abort_frame = s->frame;
            *again = true;
            s->tracking = false;
            return FPV_SEQ_ABORT;
        }
        if (s->tracking && s->track_frame != frame) {
            s->st.broken++;     /* the skipped frame before this never finished */
        }
        s->st.seen++;
        s->tracking = !last;
        s->track_frame = frame;
        s->track_next = 1;
        if (!may_start) {
            s->st.skipped++;
            return FPV_SEQ_SKIP;
        }
        s->have_frame = true;
        s->frame = frame;
        if (last) {
            s->st.sent++;
            return FPV_SEQ_SEND;
        }
        s->sending = true;
        s->next_part = 1;
        return FPV_SEQ_SEND;
    }
    if (s->sending && frame == s->frame) {
        if (part != s->next_part) {
            s->sending = false;
            s->tracking = false;
            s->st.broken++;
            *abort_frame = frame;
            return FPV_SEQ_ABORT;
        }
        s->next_part++;
        if (last) {
            s->sending = false;
            s->tracking = false;
            s->st.sent++;
        } else {
            s->track_next = s->next_part;
        }
        return FPV_SEQ_SEND;
    }
    if (s->sending) {
        /* A part of another frame while one is being sent: that one lost its end. */
        s->sending = false;
        s->tracking = false;
        s->st.broken++;
        *abort_frame = s->frame;
        return FPV_SEQ_ABORT;
    }
    /* Not sending: follow the skipped frame's parts only to count broken frames. */
    if (s->tracking && frame == s->track_frame) {
        if (part != s->track_next) {
            s->tracking = false;
            s->st.broken++;
        } else if (last) {
            s->tracking = false;
        } else {
            s->track_next++;
        }
    }
    return FPV_SEQ_SKIP;
}

void fpv_seq_cancel(fpv_seq_t *s)
{
    if (s->sending) {
        s->sending = false;
        s->tracking = false;
        s->st.broken++;
    }
}

void fpv_seq_restart(fpv_seq_t *s)
{
    fpv_seq_stats_t st = s->st;
    fpv_seq_init(s);
    s->st = st;
}

size_t fpv_txq_next_kb(size_t kb)
{
    return kb >= 12 ? kb - 4 : 0;
}
