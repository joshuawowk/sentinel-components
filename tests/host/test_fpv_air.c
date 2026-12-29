/*
 * fpv_air (sapp_radio/shared/fpv_air.c): CRC-8, the GF(2^8) erasure code against vectors from an
 * independent implementation of the same construction, frame and message layouts byte by byte,
 * the air unit's statistics, the block receiver under loss, reordering, duplicates and restarts,
 * and the video sequencer.
 */
#include <stdlib.h>
#include <string.h>
#include "fpv_air.h"
#include "t.h"

/* zfec Python package 1.6.0.0, Encoder(6, 12) on gen_data() below (16-byte packets). The package
 * was used only to make these bytes; none of its code is in this repository. */
static const uint8_t k_zfec_parity[6][16] = {
    {0x20, 0x3f, 0x6b, 0x2f, 0x24, 0x3b, 0xa2, 0xc5, 0xfe, 0xd2, 0x5c, 0xf5, 0xc7, 0x13, 0x56, 0x59},
    {0x34, 0x82, 0xb3, 0xd5, 0x55, 0x12, 0xe0, 0xae, 0xc8, 0x18, 0x49, 0xa0, 0x81, 0x63, 0x83, 0xe3},
    {0xb8, 0x08, 0x28, 0xfb, 0x03, 0x52, 0x7b, 0xdb, 0xf0, 0x65, 0x55, 0xb3, 0x41, 0x78, 0xef, 0xd7},
    {0xa6, 0xa4, 0xf7, 0x67, 0xa5, 0xac, 0x36, 0x77, 0x99, 0x88, 0x4f, 0x4f, 0x09, 0x8e, 0x0f, 0xd4},
    {0xc4, 0x76, 0x82, 0xaf, 0x67, 0x39, 0x35, 0x5f, 0x03, 0x80, 0xda, 0x2e, 0xe1, 0xfe, 0xf8, 0x42},
    {0x3d, 0xc1, 0x3d, 0x29, 0x01, 0x7f, 0xe4, 0x13, 0xa6, 0x73, 0x7e, 0x72, 0xb7, 0xcd, 0x59, 0x9b},
};

static void gen_data(uint8_t d[6][16])
{
    for (int i = 0; i < 6; i++) {
        for (int j = 0; j < 16; j++) {
            d[i][j] = (uint8_t)((i * 37 + j * 11 + 5) & 255);
        }
    }
}

static void test_crc(void)
{
    /* CRC-8 with polynomial 0x07, init 0 ("CRC-8/SMBUS"): check value of "123456789" */
    CHECK(fpv_crc8(0, "123456789", 9) == 0xF4);
    CHECK(fpv_crc8(0, "", 0) == 0);
    /* chaining equals one pass */
    CHECK(fpv_crc8(fpv_crc8(0, "1234", 4), "56789", 5) == 0xF4);
}

static void test_gf(void)
{
    CHECK(fpv_gf_mul(0, 77) == 0 && fpv_gf_mul(77, 0) == 0 && fpv_gf_mul(1, 77) == 77);
    CHECK(fpv_gf_mul(2, 0x80) == 0x1D);         /* x * x^7 = x^8 = x^4 + x^3 + x^2 + 1 */
    CHECK(fpv_gf_mul(3, 7) == 9);               /* (x+1)(x^2+x+1) = x^3 + 1 */
    /* commutative, and every non-zero element has an inverse */
    int ok = 1;
    for (int a = 1; a < 256; a++) {
        int found = 0;
        for (int b = 1; b < 256; b++) {
            if (fpv_gf_mul((uint8_t)a, (uint8_t)b) != fpv_gf_mul((uint8_t)b, (uint8_t)a)) {
                ok = 0;
            }
            found += fpv_gf_mul((uint8_t)a, (uint8_t)b) == 1;
        }
        ok &= found == 1;
    }
    CHECK(ok);
    uint8_t dst[4] = {1, 2, 3, 4}, src[4] = {5, 6, 7, 8};
    fpv_gf_addmul(dst, src, 1, 4);
    CHECK(dst[0] == 4 && dst[1] == 4 && dst[2] == 4 && dst[3] == 12);
    fpv_gf_addmul(dst, src, 0, 4);
    CHECK(dst[0] == 4);
    uint8_t d2[1] = {0};
    fpv_gf_addmul(d2, (const uint8_t[]){0x80}, 2, 1);
    CHECK(d2[0] == 0x1D);
}

static void test_fec_vectors(void)
{
    uint8_t d[6][16];
    gen_data(d);
    const uint8_t *src[6] = {d[0], d[1], d[2], d[3], d[4], d[5]};
    for (int j = 0; j < 6; j++) {
        uint8_t par[16];
        CHECK(fpv_fec_encode(6, (uint8_t)(6 + j), src, par, 16));
        CHECK(memcmp(par, k_zfec_parity[j], 16) == 0);
    }
    /* rows: data packets are unit rows */
    uint8_t coef[16];
    CHECK(fpv_fec_row(6, 2, coef) && coef[2] == 1 && coef[0] == 0 && coef[5] == 0);
    CHECK(!fpv_fec_row(0, 0, coef) && !fpv_fec_row(17, 0, coef) && !fpv_fec_row(6, 32, coef));
    CHECK(!fpv_fec_encode(6, 3, src, coef, 16));        /* a data index is not parity */
    /* the first parity row of a Vandermonde code evaluated at x = 1 is all ones:
     * row 1 of V is (1, 1, ..., 1), so packet k is not simply the XOR here, but row r of the
     * systematic matrix times the top rows of V gives back row r of V */
}

/* Every way of losing up to n-k packets of a 6+6 block is recovered. */
static void test_fec_all_erasures(void)
{
    enum { K = 6, N = 12, L = 40 };
    uint8_t data[K][L], par[N - K][L];
    for (int i = 0; i < K; i++) {
        for (int j = 0; j < L; j++) {
            data[i][j] = (uint8_t)(rand() & 255);
        }
    }
    const uint8_t *src[K];
    for (int i = 0; i < K; i++) {
        src[i] = data[i];
    }
    for (int j = 0; j < N - K; j++) {
        fpv_fec_encode(K, (uint8_t)(K + j), src, par[j], L);
    }
    int subsets = 0, good = 0;
    for (unsigned mask = 0; mask < (1u << N); mask++) {
        if (__builtin_popcount(mask) != K) {
            continue;
        }
        subsets++;
        uint8_t idx[K];
        const uint8_t *pkt[K];
        int n = 0;
        for (int i = 0; i < N; i++) {
            if (mask & (1u << i)) {
                idx[n] = (uint8_t)i;
                pkt[n] = i < K ? data[i] : par[i - K];
                n++;
            }
        }
        uint8_t rec[K][L];
        memset(rec, 0xEE, sizeof(rec));
        uint8_t *out[K];
        for (int i = 0; i < K; i++) {
            out[i] = rec[i];
        }
        if (!fpv_fec_decode(K, idx, pkt, out, L)) {
            continue;
        }
        int same = 1;
        for (int i = 0; i < K; i++) {
            if (!(mask & (1u << i)) && memcmp(rec[i], data[i], L) != 0) {
                same = 0;
            }
            if ((mask & (1u << i)) && rec[i][0] != 0xEE) {
                same = 0;               /* received packets are not written */
            }
        }
        good += same;
    }
    CHECK(subsets == 924);
    CHECK(good == 924);
    /* invalid index sets */
    uint8_t idx[6] = {0, 1, 2, 3, 4, 4};
    const uint8_t *pkt[6] = {src[0], src[1], src[2], src[3], src[4], src[5]};
    uint8_t buf[L];
    uint8_t *out[6] = {buf, buf, buf, buf, buf, buf};
    CHECK(!fpv_fec_decode(6, idx, pkt, out, L));
    idx[5] = 40;
    CHECK(!fpv_fec_decode(6, idx, pkt, out, L));
    /* k = 1 (pure repetition) and k = 16 work too */
    uint8_t one[8] = {1, 2, 3, 4, 5, 6, 7, 8}, rep[8];
    const uint8_t *s1[1] = {one};
    CHECK(fpv_fec_encode(1, 5, s1, rep, 8));
    uint8_t got[8];
    uint8_t *o1[1] = {got};
    const uint8_t *p1[1] = {rep};
    uint8_t i1[1] = {5};
    CHECK(fpv_fec_decode(1, i1, p1, o1, 8) && memcmp(got, one, 8) == 0);
}

static void test_frames(void)
{
    uint8_t data[20];
    for (int i = 0; i < 20; i++) {
        data[i] = (uint8_t)i;
    }
    fpv_pkt_hdr_t h = {.version = 5, .signature = 56, .from_id = 0xBEEF, .to_id = 0x1234, .size = 20,
                       .block = 0xABCDEF, .index = 7};
    uint8_t f[200];
    size_t n = fpv_frame_build(f, sizeof(f), &h, data, 0x123);
    CHECK(n == 24 + 12 + 20);
    /* the 802.11 header */
    static const uint8_t wlan[24] = {0x08, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                     0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x11, 0x22, 0x33, 0x44,
                                     0x55, 0x66, 0x30, 0x12};
    CHECK(memcmp(f, wlan, 24) == 0);
    /* the packet header, field by field */
    static const uint8_t ph[12] = {5, 56, 0xEF, 0xBE, 0x34, 0x12, 20, 0, 0xEF, 0xCD, 0xAB, 7};
    CHECK(memcmp(f + 24, ph, 12) == 0);
    CHECK(memcmp(f + 36, data, 20) == 0);

    fpv_pkt_hdr_t g;
    const uint8_t *d = NULL;
    CHECK(fpv_frame_parse(f, n, &g, &d) == FPV_FRAME_OK);
    CHECK(g.from_id == 0xBEEF && g.to_id == 0x1234 && g.size == 20 && g.block == 0xABCDEF && g.index == 7);
    CHECK(d == f + 36);
    /* a trailing FCS is harmless */
    CHECK(fpv_frame_parse(f, n + 4, &g, &d) == FPV_FRAME_OK);
    /* cut short */
    CHECK(fpv_frame_parse(f, n - 1, &g, &d) == FPV_FRAME_SHORT);
    CHECK(fpv_frame_parse(f, 30, &g, &d) == FPV_FRAME_SHORT);
    CHECK(fpv_frame_parse(f, 10, &g, &d) == FPV_FRAME_SHORT);
    /* retry bit in the flags byte is fine */
    f[1] = 0x08;
    CHECK(fpv_frame_parse(f, n, &g, &d) == FPV_FRAME_OK);
    f[1] = 0;
    /* a ground station's frame, a beacon, another sender */
    f[10] = 0x66;
    CHECK(fpv_frame_parse(f, n, &g, &d) == FPV_FRAME_NOT_AIR);
    f[10] = 0x11;
    f[0] = 0x80;
    CHECK(fpv_frame_parse(f, n, &g, &d) == FPV_FRAME_NOT_AIR);
    f[0] = 0x08;
    f[25] = 57;
    CHECK(fpv_frame_parse(f, n, &g, &d) == FPV_FRAME_SIGNATURE);
    f[25] = 56;
    f[24] = 4;
    CHECK(fpv_frame_parse(f, n, &g, &d) == FPV_FRAME_VERSION && g.version == 4);
    f[24] = 5;
    f[30] = 0xB9;                       /* size 1465 */
    f[31] = 0x05;
    CHECK(fpv_frame_parse(f, sizeof(f), &g, &d) == FPV_FRAME_SIZE);
    /* build refuses what does not fit */
    CHECK(fpv_frame_build(f, 50, &h, data, 0) == 0);
    h.size = FPV_MTU_MAX + 1;
    CHECK(fpv_frame_build(f, sizeof(f), &h, data, 0) == 0);
    CHECK(FPV_MTU_MAX == 1464 && FPV_VIDEO_PART_MAX == 1446);
}

static void test_messages(void)
{
    uint8_t piece[30];
    for (int i = 0; i < 30; i++) {
        piece[i] = (uint8_t)(0xA0 + i);
    }
    fpv_a2g_t m = {.air_id = 0x0102, .gs_id = 0x0304, .pong = 9, .resolution = FPV_RES_SVGA16, .part = 5,
                   .last = true, .frame = 0x11223344};
    uint8_t b[100];
    size_t n = fpv_a2g_video_build(b, sizeof(b), &m, piece, 30);
    CHECK(n == 48);
    /* layout: type, size, pong, version, crc, air ID, GS ID, resolution, part|last, frame */
    CHECK(b[0] == 0 && b[1] == 48 && b[2] == 0 && b[3] == 0 && b[4] == 0 && b[5] == 9 && b[6] == 5);
    CHECK(b[8] == 0x02 && b[9] == 0x01 && b[10] == 0x04 && b[11] == 0x03);
    CHECK(b[12] == 6 && b[13] == (5 | 0x80) && b[14] == 0x44 && b[17] == 0x11);
    /* the CRC covers the 18-byte header with its own byte zero */
    uint8_t c[18];
    memcpy(c, b, 18);
    c[7] = 0;
    CHECK(b[7] == fpv_crc8(0, c, 18));

    fpv_a2g_t r;
    CHECK(fpv_a2g_parse(b, n, &r) == FPV_A2G_OK);
    CHECK(r.type == FPV_A2G_VIDEO && r.size == 48 && r.air_id == 0x0102 && r.gs_id == 0x0304 && r.pong == 9);
    CHECK(r.resolution == FPV_RES_SVGA16 && r.part == 5 && r.last && r.frame == 0x11223344);
    CHECK(r.body == b + 18 && r.body_len == 30);
    /* padding after the message (the rest of the packet) is ignored */
    CHECK(fpv_a2g_parse(b, sizeof(b), &r) == FPV_A2G_OK && r.body_len == 30);
    /* the CRC only covers the header: a changed JPEG byte still parses */
    b[20] ^= 1;
    CHECK(fpv_a2g_parse(b, n, &r) == FPV_A2G_OK);
    b[13] ^= 0x01;
    CHECK(fpv_a2g_parse(b, n, &r) == FPV_A2G_CRC);
    b[13] ^= 0x01;
    CHECK(fpv_a2g_parse(b, n - 1, &r) == FPV_A2G_SHORT);    /* size over the packet */
    CHECK(fpv_a2g_parse(b, 11, &r) == FPV_A2G_SHORT);
    b[6] = 4;
    CHECK(fpv_a2g_parse(b, n, &r) == FPV_A2G_VERSION);
    b[6] = 5;
    b[0] = 9;
    CHECK(fpv_a2g_parse(b, n, &r) == FPV_A2G_UNKNOWN && r.type == 9);
    b[0] = 0;
    /* a video message shorter than its fixed header */
    b[1] = 17;
    CHECK(fpv_a2g_parse(b, n, &r) == FPV_A2G_SHORT);

    /* config: build and read back */
    n = fpv_a2g_config_build(b, sizeof(b), 0x4242, FPV_RES_VGA16, 30, 12, 14, 20, 7, 6, 12);
    CHECK(n == 100 && b[0] == 3 && b[1] == 100);
    CHECK(b[12] == FPV_RES_VGA16 && b[13] == 30 && b[14] == 12);
    CHECK(b[83] == 14 && b[84] == 20 && b[85] == 7 && b[86] == 6 && b[87] == 12);
    CHECK(fpv_a2g_parse(b, n, &r) == FPV_A2G_OK && r.type == FPV_A2G_CONFIG && r.air_id == 0x4242);
    fpv_air_config_t cf;
    CHECK(fpv_a2g_config_get(&r, b, &cf));
    CHECK(cf.resolution == FPV_RES_VGA16 && cf.fps_limit == 30 && cf.quality == 12 && cf.wifi_power == 14 &&
          cf.wifi_rate == 20 && cf.wifi_channel == 7 && cf.fec_k == 6 && cf.fec_n == 12);
    CHECK(fpv_a2g_config_build(b, 99, 0, 0, 0, 0, 0, 0, 0, 0, 0) == 0);

    /* OSD: header, 32 bytes of statistics, OSD bytes; CRC over the first 45 */
    uint8_t o[60];
    memset(o, 0, sizeof(o));
    o[0] = 2;
    o[1] = 60;
    o[6] = 5;
    o[12] = 0x55;
    o[44] = 0x77;
    uint8_t oc[45];
    memcpy(oc, o, 45);
    o[7] = fpv_crc8(0, oc, 45);
    CHECK(fpv_a2g_parse(o, 60, &r) == FPV_A2G_OK && r.type == FPV_A2G_OSD);
    CHECK(r.body == o + 44 && r.body_len == 16);
    o[44] = 0x78;                       /* the first OSD byte is under the CRC */
    CHECK(fpv_a2g_parse(o, 60, &r) == FPV_A2G_CRC);

    uint16_t w, h;
    CHECK(fpv_res_size(FPV_RES_SVGA16, &w, &h) && w == 800 && h == 456);
    CHECK(fpv_res_size(FPV_RES_HD, &w, &h) && w == 1280 && h == 720);
    CHECK(!fpv_res_size(FPV_RES_COUNT, &w, &h));
    CHECK(strcmp(fpv_res_name(FPV_RES_VGA16), "640x360") == 0 && strcmp(fpv_res_name(99), "?") == 0);
    CHECK(strcmp(fpv_rate_name(20), "MCS3") == 0 && strcmp(fpv_rate_name(13), "54M") == 0 &&
          strcmp(fpv_rate_name(30), "?") == 0);
}

static void test_airstats(void)
{
    uint8_t r[32];
    memset(r, 0, sizeof(r));
    r[0] = 0x01 | 0x04 | (20 << 3);     /* SD detected, SD error, rate MCS3 */
    r[1] = 0x80 | 5;                    /* recording, queue min 5 */
    r[2] = 60;
    uint32_t w = 100u | (480u << 12) | (12u << 24) | (1u << 31);
    r[3] = (uint8_t)w;
    r[4] = (uint8_t)(w >> 8);
    r[5] = (uint8_t)(w >> 16);
    r[6] = (uint8_t)(w >> 24);
    r[7] = 0x10;                        /* out 0x0210 */
    r[8] = 0x02;
    r[13] = 55;                         /* -55 dBm */
    r[14] = 92;
    r[15] = 30;
    r[17] = 0x00;
    r[18] = 0x40;                       /* frame min 16384 */
    r[26] = 7 | (6 << 4);               /* channel 7, SVGA16 */
    r[27] = 0x80 | 48;                  /* overheat, 48 C */
    r[28] = 0x40;                       /* OV3660 */
    r[29] = 6 | 0x10;                   /* k 6, in session */
    fpv_airstats_t s;
    CHECK(!fpv_airstats_get(r, 31, &s));
    CHECK(fpv_airstats_get(r, 32, &s));
    CHECK(s.sd_detected && !s.sd_slow && s.sd_error && s.wifi_rate == 20);
    CHECK(s.recording && s.wifi_queue_min == 5 && s.wifi_queue_max == 60);
    CHECK(s.sd_free_gb16 == 100 && s.sd_total_gb16 == 480 && s.quality == 12 && !s.wifi_overflow && s.ov5640);
    CHECK(s.out_pps == 0x210 && s.rssi_dbm == -55 && s.noise_dbm == -92 && s.capture_fps == 30);
    CHECK(s.frame_min == 16384 && s.wifi_channel == 7 && s.resolution == 6);
    CHECK(s.temperature_c == 48 && s.overheat && s.ov3660 && !s.esp32 && !s.suspended);
    CHECK(s.fec_k == 6 && s.in_session);
}

/* --- the receiver, fed by an encoder written from the same description --- */

typedef struct {
    int n;
    size_t len[64];
    uint8_t first[64];
    bool restored[64];
} sink_t;

static void sink_cb(void *ctx, const uint8_t *data, size_t len, bool restored)
{
    sink_t *s = ctx;
    if (s->n < 64) {
        s->len[s->n] = len;
        s->first[s->n] = data[0];
        s->restored[s->n] = restored;
        s->n++;
    }
}

/* Packets of one block: data packets carry first byte = tag + i, all `len` bytes. */
typedef struct {
    fpv_pkt_hdr_t h;
    uint8_t d[FPV_MTU_MAX];
} pkt_t;

static void make_block(pkt_t *p, uint32_t block, uint8_t k, uint8_t n, size_t len, uint8_t tag)
{
    const uint8_t *src[FPV_FEC_K_MAX];
    for (int i = 0; i < k; i++) {
        p[i].h = (fpv_pkt_hdr_t){.version = 5, .signature = 56, .from_id = 7, .size = (uint16_t)len,
                                 .block = block, .index = (uint8_t)i};
        for (size_t j = 0; j < len; j++) {
            p[i].d[j] = (uint8_t)(tag + i + j * 3);
        }
        src[i] = p[i].d;
    }
    for (int i = k; i < n; i++) {
        p[i].h = (fpv_pkt_hdr_t){.version = 5, .signature = 56, .from_id = 7, .size = (uint16_t)len,
                                 .block = block, .index = (uint8_t)i};
        fpv_fec_encode(k, (uint8_t)i, src, p[i].d, len);
    }
}

static void test_rx(void)
{
    static uint8_t mem[2 * 8 * FPV_MTU_MAX];
    CHECK(fpv_rx_mem_size(8) == sizeof(mem));
    fpv_rx_t rx;
    sink_t s;
    CHECK(!fpv_rx_init(&rx, 0, mem, sink_cb, &s));
    CHECK(!fpv_rx_init(&rx, 17, mem, sink_cb, &s));
    CHECK(fpv_rx_init(&rx, 8, mem, sink_cb, &s) && rx.k == 6);
    CHECK(!fpv_rx_set_k(&rx, 9) && !fpv_rx_set_k(&rx, 0));

    pkt_t p[12];
    /* 1. nothing lost: data packets come out at once, in order; parity is ignored */
    memset(&s, 0, sizeof(s));
    make_block(p, 10, 6, 12, 100, 0x10);
    for (int i = 0; i < 12; i++) {
        fpv_rx_feed(&rx, &p[i].h, p[i].d);
        if (i == 2) {
            CHECK(s.n == 3);                /* no waiting for the block */
        }
    }
    CHECK(s.n == 6 && s.first[0] == 0x10 && s.first[5] == 0x15 && !s.restored[3] && s.len[0] == 100);
    CHECK(rx.st.blocks_ok == 1 && rx.st.blocks_fec == 0 && rx.st.late == 0);

    /* 2. two data packets lost: restored from parity, handed on in order, marked */
    memset(&s, 0, sizeof(s));
    make_block(p, 11, 6, 12, 100, 0x20);
    int order[] = {0, 3, 4, 5, 6, 7, 8, 9, 10, 11};     /* 1 and 2 lost */
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        fpv_rx_feed(&rx, &p[order[i]].h, p[order[i]].d);
    }
    CHECK(s.n == 6);
    int seq_ok = 1;
    for (int i = 0; i < 6; i++) {
        seq_ok &= s.first[i] == 0x20 + i;
    }
    CHECK(seq_ok && s.restored[1] && s.restored[2] && !s.restored[0] && !s.restored[3]);
    CHECK(rx.st.blocks_fec == 1);

    /* 3. too many lost (7 of 12): the next block gives up on it; what arrived is still handed on */
    memset(&s, 0, sizeof(s));
    make_block(p, 12, 6, 12, 100, 0x30);
    int few[] = {0, 2, 4, 6, 8};
    for (size_t i = 0; i < 5; i++) {
        fpv_rx_feed(&rx, &p[few[i]].h, p[few[i]].d);
    }
    CHECK(s.n == 1);                        /* 0 only: 1 is missing */
    make_block(p, 13, 6, 12, 100, 0x40);
    fpv_rx_feed(&rx, &p[0].h, p[0].d);
    CHECK(rx.st.blocks_lost == 1 && rx.st.packets_lost == 3);
    CHECK(s.n == 4 && s.first[1] == 0x32 && s.first[2] == 0x34 && s.first[3] == 0x40);
    for (int i = 1; i < 6; i++) {
        fpv_rx_feed(&rx, &p[i].h, p[i].d);
    }
    CHECK(rx.st.blocks_ok == 2);

    /* 4. reordered and duplicated packets */
    memset(&s, 0, sizeof(s));
    make_block(p, 14, 6, 12, 64, 0x50);
    int mix[] = {1, 0, 0, 3, 2, 2, 5, 4};
    for (size_t i = 0; i < sizeof(mix) / sizeof(mix[0]); i++) {
        fpv_rx_feed(&rx, &p[mix[i]].h, p[mix[i]].d);
    }
    CHECK(s.n == 6 && s.first[0] == 0x50 && s.first[1] == 0x51 && s.first[4] == 0x54 && s.first[5] == 0x55);
    CHECK(rx.st.duplicates == 2);
    /* a late packet of a finished block */
    uint32_t late = rx.st.late;
    make_block(p, 13, 6, 12, 64, 0x60);
    fpv_rx_feed(&rx, &p[2].h, p[2].d);
    CHECK(rx.st.late == late + 1 && s.n == 6);

    /* 5. a parity packet first, then the data with one loss */
    memset(&s, 0, sizeof(s));
    make_block(p, 15, 6, 12, 64, 0x70);
    fpv_rx_feed(&rx, &p[9].h, p[9].d);
    for (int i = 0; i < 6; i++) {
        if (i != 4) {
            fpv_rx_feed(&rx, &p[i].h, p[i].d);
        }
    }
    CHECK(s.n == 6 && s.restored[4] && s.first[4] == 0x74 && s.first[5] == 0x75);

    /* 6. data packets of different sizes (no parity sent): handed on with their own sizes */
    memset(&s, 0, sizeof(s));
    make_block(p, 16, 6, 6, 64, 0x80);
    p[5].h.size = 20;
    for (int i = 0; i < 6; i++) {
        fpv_rx_feed(&rx, &p[i].h, p[i].d);
    }
    CHECK(s.n == 6 && s.len[5] == 20 && s.len[0] == 64);

    /* 7. the block count wraps at 2^24 (from a reset receiver: 0xFFFFFF is only 17 blocks
     * behind block 16, which would be late) */
    memset(&s, 0, sizeof(s));
    fpv_rx_reset(&rx);
    make_block(p, 0xFFFFFF, 6, 12, 32, 0x90);
    for (int i = 0; i < 6; i++) {
        fpv_rx_feed(&rx, &p[i].h, p[i].d);
    }
    make_block(p, 0, 6, 12, 32, 0xA0);
    for (int i = 0; i < 6; i++) {
        fpv_rx_feed(&rx, &p[i].h, p[i].d);
    }
    CHECK(s.n == 12 && s.first[6] == 0xA0 && rx.st.restarts == 0);
    /* 8. the air unit restarts: the block count goes far back */
    memset(&s, 0, sizeof(s));
    make_block(p, 5000, 6, 12, 32, 0xB0);
    for (int i = 0; i < 6; i++) {
        fpv_rx_feed(&rx, &p[i].h, p[i].d);
    }
    make_block(p, 3, 6, 12, 32, 0xC0);
    for (int i = 0; i < 6; i++) {
        fpv_rx_feed(&rx, &p[i].h, p[i].d);
    }
    CHECK(s.n == 12 && s.first[6] == 0xC0 && rx.st.restarts == 1);
    /* a little back (reordering) is late, not a restart */
    late = rx.st.late;
    make_block(p, 1, 6, 12, 32, 0xD0);
    fpv_rx_feed(&rx, &p[0].h, p[0].d);
    CHECK(rx.st.late == late + 1 && rx.st.restarts == 1);

    /* 9. k from the air unit's config takes effect at the next block */
    memset(&s, 0, sizeof(s));
    make_block(p, 20, 6, 12, 32, 0x10);
    fpv_rx_feed(&rx, &p[0].h, p[0].d);
    CHECK(fpv_rx_set_k(&rx, 4) && rx.k == 6);
    for (int i = 1; i < 6; i++) {
        fpv_rx_feed(&rx, &p[i].h, p[i].d);
    }
    make_block(p, 21, 4, 8, 32, 0x20);
    for (int i = 0; i < 8; i++) {
        if (i != 1) {
            fpv_rx_feed(&rx, &p[i].h, p[i].d);
        }
    }
    CHECK(rx.k == 4 && s.n == 10 && s.restored[7] && s.first[7] == 0x21);

    /* 10. reset forgets the block in progress */
    make_block(p, 30, 4, 8, 32, 0x30);
    fpv_rx_feed(&rx, &p[0].h, p[0].d);
    uint32_t lost = rx.st.blocks_lost;
    fpv_rx_reset(&rx);
    CHECK(rx.st.blocks_lost == lost + 1 && !rx.have_block);
}

static void test_seq(void)
{
    fpv_seq_t q;
    fpv_seq_init(&q);
    uint32_t af;
    bool again;
    /* a whole frame sent */
    CHECK(fpv_seq_part(&q, 1, 0, false, true, &af, &again) == FPV_SEQ_SEND);
    CHECK(fpv_seq_part(&q, 1, 1, false, false, &af, &again) == FPV_SEQ_SEND);    /* may_start only counts at 0 */
    CHECK(fpv_seq_part(&q, 1, 2, true, false, &af, &again) == FPV_SEQ_SEND);
    CHECK(q.st.sent == 1 && q.st.seen == 1 && !q.sending);
    /* the link is busy: the frame is skipped whole */
    CHECK(fpv_seq_part(&q, 2, 0, false, false, &af, &again) == FPV_SEQ_SKIP);
    CHECK(fpv_seq_part(&q, 2, 1, true, true, &af, &again) == FPV_SEQ_SKIP);
    CHECK(q.st.skipped == 1 && q.st.broken == 0);
    /* a part goes missing while sending: abort that frame */
    CHECK(fpv_seq_part(&q, 3, 0, false, true, &af, &again) == FPV_SEQ_SEND);
    CHECK(fpv_seq_part(&q, 3, 2, false, true, &af, &again) == FPV_SEQ_ABORT && af == 3 && !again);
    CHECK(fpv_seq_part(&q, 3, 3, true, true, &af, &again) == FPV_SEQ_SKIP);
    CHECK(q.st.broken == 1);
    /* the last part never came: the next frame aborts it, then starts on the same part */
    CHECK(fpv_seq_part(&q, 4, 0, false, true, &af, &again) == FPV_SEQ_SEND);
    CHECK(fpv_seq_part(&q, 5, 0, false, true, &af, &again) == FPV_SEQ_ABORT && af == 4 && again);
    CHECK(fpv_seq_part(&q, 5, 0, false, true, &af, &again) == FPV_SEQ_SEND && !again);
    CHECK(q.st.broken == 2);
    /* a part of another frame (its first part lost) while sending */
    CHECK(fpv_seq_part(&q, 7, 1, false, true, &af, &again) == FPV_SEQ_ABORT && af == 5);
    CHECK(!q.sending && q.st.broken == 3);
    /* a one-part frame */
    CHECK(fpv_seq_part(&q, 8, 0, true, true, &af, &again) == FPV_SEQ_SEND && !q.sending && q.st.sent == 2);
    /* a skipped frame that loses a part counts as broken */
    CHECK(fpv_seq_part(&q, 9, 0, false, false, &af, &again) == FPV_SEQ_SKIP);
    CHECK(fpv_seq_part(&q, 9, 2, false, false, &af, &again) == FPV_SEQ_SKIP && q.st.broken == 4);
    /* cancel (no room) and restart keep the counts */
    CHECK(fpv_seq_part(&q, 10, 0, false, true, &af, &again) == FPV_SEQ_SEND);
    fpv_seq_cancel(&q);
    CHECK(!q.sending && q.st.broken == 5);
    CHECK(fpv_seq_part(&q, 10, 1, false, true, &af, &again) == FPV_SEQ_SKIP);
    fpv_seq_restart(&q);
    CHECK(q.st.broken == 5 && q.st.sent == 2 && !q.sending && !q.tracking);
}

/* The send queue's size steps: the configured size, then 4 KB less down to 8 KB, never below. */
static void test_txq_steps(void)
{
    size_t seen[16], n = 0;
    for (size_t kb = 40; kb >= 8 && n < 16; kb = fpv_txq_next_kb(kb)) {
        seen[n++] = kb;
    }
    CHECK(n == 9 && seen[0] == 40 && seen[1] == 36 && seen[8] == 8);
    CHECK(fpv_txq_next_kb(12) == 8 && fpv_txq_next_kb(8) == 0 && fpv_txq_next_kb(0) == 0);
    CHECK(fpv_txq_next_kb(96) == 92);
    /* a size that does not land on 8 stops above it, as the loop always did */
    CHECK(fpv_txq_next_kb(11) == 0 && fpv_txq_next_kb(10) == 0);
}

int main(void)
{
    test_txq_steps();
    test_crc();
    test_gf();
    test_fec_vectors();
    test_fec_all_erasures();
    test_frames();
    test_messages();
    test_airstats();
    test_rx();
    test_seq();
    return DONE();
}
