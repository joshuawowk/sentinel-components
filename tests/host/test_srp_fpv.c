/* Sentinel radio protocol, FPV video mode: payload codecs, the channel rule, the scan list, the
 * Tab5's frame assembler, and the Tab5's typed calls (sapp_radio/radio_fpv.c) against a fake
 * radio_call(). */
#include <string.h>
#include "sapp_radio_fpv.h"
#include "srp_fpv.h"
#include "t.h"

static void test_sizes(void)
{
    CHECK(SRP_T_FPV_CONFIG == 0x80 && SRP_T_FPV_STAT == 0x81 && SRP_T_FPV_FRAME == 0x82 &&
          SRP_T_FPV_AIR == 0x83 && SRP_T_FPV_SCAN == 0x84);
    CHECK(SRP_MODE_FPV == 6 && SRP_CAP_FPV == (1u << 6));
    CHECK(strcmp(srp_mode_str(SRP_MODE_FPV), "fpv") == 0);
    /* the biggest events fit in one frame */
    CHECK(SRP_FPV_PART_HDR_LEN + SRP_FPV_PART_MAX <= SRP_MAX_PAYLOAD);
    CHECK(1 + SRP_FPV_FOUND_MAX * SRP_FPV_FOUND_LEN <= SRP_MAX_PAYLOAD);
    /* a whole air unit video part fits in one FRAME event */
    CHECK(SRP_FPV_PART_MAX == FPV_VIDEO_PART_MAX);
    CHECK(SRP_FPV_STAT_LEN == 60 && SRP_FPV_AIR_LEN == 46 && SRP_FPV_AIR_LEN == 14 + FPV_AIRSTATS_LEN);
}

static void test_channels(void)
{
    for (unsigned ch = 0; ch < 256; ch++) {
        bool want = (ch >= 1 && ch <= 11) || (ch >= 36 && ch <= 64 && ch % 4 == 0) ||
                    (ch >= 100 && ch <= 144 && ch % 4 == 0) || (ch >= 149 && ch <= 165 && ch % 4 == 1);
        CHECK(srp_fpv_channel_ok((uint8_t)ch) == want);
    }
    CHECK(srp_fpv_channel_ok(7) && srp_fpv_channel_ok(44) && srp_fpv_channel_ok(149) && srp_fpv_channel_ok(165));
    CHECK(!srp_fpv_channel_ok(0) && !srp_fpv_channel_ok(12) && !srp_fpv_channel_ok(14) && !srp_fpv_channel_ok(68));
    CHECK(!srp_fpv_channel_ok(145) && !srp_fpv_channel_ok(169) && !srp_fpv_channel_ok(37));

    uint8_t out[64];
    CHECK(srp_fpv_scan_channels(1, out, sizeof(out)) == 11 && out[0] == 1 && out[10] == 11);
    size_t n5 = srp_fpv_scan_channels(2, out, sizeof(out));
    CHECK(n5 == 8 + 12 + 5);                    /* 36-64, 100-144, 149-165 */
    CHECK(out[0] == 36 && out[7] == 64 && out[8] == 100 && out[19] == 144 && out[20] == 149 && out[24] == 165);
    for (size_t i = 0; i < n5; i++) {
        CHECK(srp_fpv_channel_ok(out[i]));
    }
    CHECK(srp_fpv_scan_channels(3, out, sizeof(out)) == 11 + n5 && out[11] == 36);
    CHECK(srp_fpv_scan_channels(3, out, 5) == 5);   /* stops at the room it has */
    CHECK(srp_fpv_scan_channels(0, out, sizeof(out)) == 0);
}

static void test_config(void)
{
    srp_fpv_config_t c = {.channel = 149, .flags = SRP_FPV_F_VIDEO | SRP_FPV_F_LOCK, .air_id = 0xBEEF, .max_fps = 15};
    uint8_t b[SRP_FPV_CONFIG_LEN + 2];
    memset(b, 0xAA, sizeof(b));
    CHECK(srp_fpv_config_put(b, sizeof(b), &c) == 8);
    CHECK(b[0] == 149 && b[1] == 5 && b[2] == 0xEF && b[3] == 0xBE && b[4] == 15);
    CHECK(b[5] == 0 && b[6] == 0 && b[7] == 0 && b[8] == 0xAA);
    srp_fpv_config_t q;
    memset(&q, 0, sizeof(q));
    CHECK(srp_fpv_config_get(b, 8, &q));
    CHECK(q.channel == 149 && q.flags == 5 && q.air_id == 0xBEEF && q.max_fps == 15);
    CHECK(srp_fpv_config_get(b, 9, &q));        /* longer: a later minor version */
    CHECK(!srp_fpv_config_get(b, 7, &q) && !srp_fpv_config_get(b, 0, &q));
    CHECK(srp_fpv_config_put(b, 7, &c) == 0);
    /* reserved flag bits are refused */
    for (int bit = 3; bit < 8; bit++) {
        b[1] = (uint8_t)(1u << bit);
        CHECK(!srp_fpv_config_get(b, 8, &q));
    }
}

static void test_stat(void)
{
    srp_fpv_stat_t s = {.frames = 0x01020304u, .bad = 2, .other_version = 3, .dropped = 4, .blocks_ok = 5,
                        .blocks_fec = 6, .blocks_lost = 7, .vframes_seen = 8, .vframes_sent = 9,
                        .vframes_skipped = 10, .vframes_broken = 11, .bytes_sent = 0xFFFFFFFFu,
                        .air_id = 0x1234, .gs_id = 0x5678, .rssi = -71, .channel = 44, .version_seen = 5,
                        .fec_k = 6, .scanning = 1, .flags = 3, .queue_kb = 40};
    uint8_t b[SRP_FPV_STAT_LEN + 1];
    CHECK(srp_fpv_stat_put(b, sizeof(b), &s) == 60);
    CHECK(b[0] == 4 && b[3] == 1 && b[4] == 2 && b[40] == 11 && b[44] == 0xFF && b[47] == 0xFF);
    CHECK(b[48] == 0x34 && b[49] == 0x12 && b[50] == 0x78 && b[51] == 0x56 && b[52] == (uint8_t)-71);
    CHECK(b[53] == 44 && b[54] == 5 && b[55] == 6 && b[56] == 1 && b[57] == 3 && b[58] == 40 && b[59] == 0);
    srp_fpv_stat_t q;
    memset(&q, 0, sizeof(q));
    CHECK(srp_fpv_stat_get(b, 60, &q));
    CHECK(memcmp(&q, &s, sizeof(s)) == 0);
    CHECK(!srp_fpv_stat_get(b, 59, &q) && srp_fpv_stat_put(b, 59, &s) == 0);
}

static void test_part(void)
{
    uint8_t data[SRP_FPV_PART_MAX + 1];
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)(i * 7u + 3u);
    }
    uint8_t b[SRP_FPV_PART_HDR_LEN + SRP_FPV_PART_MAX + 4];
    srp_fpv_part_t p = {.frame = 0xA1B2C3D4u, .part = 3, .flags = SRP_FPV_P_LAST | SRP_FPV_P_RESTORED,
                        .resolution = 4, .rssi = -60, .len = 5, .data = data};
    CHECK(srp_fpv_part_put(b, sizeof(b), &p) == 13);
    CHECK(b[0] == 0xD4 && b[3] == 0xA1 && b[4] == 3 && b[5] == 3 && b[6] == 4 && b[7] == (uint8_t)-60);
    CHECK(b[8] == data[0] && b[12] == data[4]);
    srp_fpv_part_t q;
    CHECK(srp_fpv_part_get(b, 13, &q));
    CHECK(q.frame == 0xA1B2C3D4u && q.part == 3 && q.flags == 3 && q.resolution == 4 && q.rssi == -60);
    CHECK(q.len == 5 && q.data == b + 8);
    /* the header alone: an abort, or an empty part */
    p.len = 0;
    p.flags = SRP_FPV_P_ABORT;
    CHECK(srp_fpv_part_put(b, sizeof(b), &p) == 8 && srp_fpv_part_get(b, 8, &q) && q.len == 0 && q.flags == 4);
    /* the longest part */
    p.len = SRP_FPV_PART_MAX;
    CHECK(srp_fpv_part_put(b, sizeof(b), &p) == 8 + SRP_FPV_PART_MAX);
    CHECK(srp_fpv_part_get(b, 8 + SRP_FPV_PART_MAX, &q) && q.len == SRP_FPV_PART_MAX &&
          memcmp(q.data, data, SRP_FPV_PART_MAX) == 0);
    CHECK(!srp_fpv_part_get(b, 8 + SRP_FPV_PART_MAX + 1, &q));
    CHECK(srp_fpv_part_put(b, 8 + SRP_FPV_PART_MAX - 1, &p) == 0);
    p.len = SRP_FPV_PART_MAX + 1;
    CHECK(srp_fpv_part_put(b, sizeof(b), &p) == 0);
    CHECK(!srp_fpv_part_get(b, 7, &q) && !srp_fpv_part_get(b, 0, &q));
}

static void test_air(void)
{
    srp_fpv_air_t a = {.air_id = 0x0102, .gs_id = 0, .version = 5,
                       .flags = SRP_FPV_AIR_HAS_CONFIG | SRP_FPV_AIR_HAS_STATS, .resolution = 4,
                       .fps_limit = 30, .quality = 12, .wifi_power = -2, .wifi_rate = 3, .wifi_channel = 7,
                       .fec_k = 6, .fec_n = 12};
    for (int i = 0; i < 32; i++) {
        a.stats[i] = (uint8_t)(0x80 + i);
    }
    uint8_t b[SRP_FPV_AIR_LEN];
    CHECK(srp_fpv_air_put(b, sizeof(b), &a) == 46);
    CHECK(b[0] == 2 && b[1] == 1 && b[2] == 0 && b[4] == 5 && b[5] == 3 && b[6] == 4 && b[7] == 30 && b[8] == 12);
    CHECK(b[9] == 0xFE && b[10] == 3 && b[11] == 7 && b[12] == 6 && b[13] == 12 && b[14] == 0x80 && b[45] == 0x9F);
    srp_fpv_air_t q;
    memset(&q, 0, sizeof(q));
    CHECK(srp_fpv_air_get(b, 46, &q) && memcmp(&q, &a, sizeof(a)) == 0);
    CHECK(!srp_fpv_air_get(b, 45, &q) && srp_fpv_air_put(b, 45, &a) == 0);
}

static void test_scan(void)
{
    uint8_t b[SRP_FPV_SCAN_LEN];
    srp_fpv_scan_t s = {.bands = 3, .dwell_ms = 300}, q;
    CHECK(srp_fpv_scan_put(b, sizeof(b), &s) == 4 && b[0] == 3 && b[1] == 0 && b[2] == 0x2C && b[3] == 1);
    CHECK(srp_fpv_scan_get(b, 4, &q) && q.bands == 3 && q.dwell_ms == 300);
    s.dwell_ms = 0;                             /* 0: the default dwell */
    CHECK(srp_fpv_scan_put(b, sizeof(b), &s) == 4 && srp_fpv_scan_get(b, 4, &q) && q.dwell_ms == 250);
    s.dwell_ms = 50;
    CHECK(srp_fpv_scan_put(b, sizeof(b), &s) && srp_fpv_scan_get(b, 4, &q));
    s.dwell_ms = 2000;
    CHECK(srp_fpv_scan_put(b, sizeof(b), &s) && srp_fpv_scan_get(b, 4, &q));
    s.dwell_ms = 49;
    CHECK(srp_fpv_scan_put(b, sizeof(b), &s) && !srp_fpv_scan_get(b, 4, &q));
    s.dwell_ms = 2001;
    CHECK(srp_fpv_scan_put(b, sizeof(b), &s) && !srp_fpv_scan_get(b, 4, &q));
    s.dwell_ms = 100;
    for (unsigned bands = 0; bands < 8; bands++) {
        s.bands = (uint8_t)bands;
        srp_fpv_scan_put(b, sizeof(b), &s);
        CHECK(srp_fpv_scan_get(b, 4, &q) == (bands >= 1 && bands <= 3));
    }
    CHECK(!srp_fpv_scan_get(b, 3, &q) && srp_fpv_scan_put(b, 3, &s) == 0);

    srp_fpv_found_t f[SRP_FPV_FOUND_MAX + 1];
    for (int i = 0; i <= (int)SRP_FPV_FOUND_MAX; i++) {
        f[i] = (srp_fpv_found_t){.channel = (uint8_t)(1 + i), .air_id = (uint16_t)(0x1000 + i),
                                 .gs_id = (uint16_t)i, .packets = (uint16_t)(500 - i), .rssi = (int8_t)(-40 - i),
                                 .resolution = (uint8_t)(i == 2 ? 0xFF : 4)};
    }
    uint8_t e[1 + (SRP_FPV_FOUND_MAX + 1) * SRP_FPV_FOUND_LEN];
    CHECK(srp_fpv_found_put(e, sizeof(e), f, 3) == 31);
    CHECK(e[0] == 3 && e[1] == 1 && e[2] == 0x00 && e[3] == 0x10 && e[6] == 0xF4 && e[7] == 0x01 &&
          e[8] == (uint8_t)-40 && e[9] == 4 && e[10] == 0);
    srp_fpv_found_t g[SRP_FPV_FOUND_MAX];
    memset(g, 0, sizeof(g));
    CHECK(srp_fpv_found_get(e, 31, g, SRP_FPV_FOUND_MAX) == 3);
    CHECK(g[0].channel == 1 && g[0].air_id == 0x1000 && g[0].packets == 500 && g[0].rssi == -40);
    CHECK(g[2].channel == 3 && g[2].gs_id == 2 && g[2].resolution == 0xFF && g[2].rssi == -42);
    CHECK(srp_fpv_found_get(e, 31, g, 2) == 2);     /* room for fewer: the first ones */
    CHECK(srp_fpv_found_get(e, 30, g, SRP_FPV_FOUND_MAX) == -1);
    CHECK(srp_fpv_found_get(e, 0, g, SRP_FPV_FOUND_MAX) == -1);
    /* none found */
    CHECK(srp_fpv_found_put(e, sizeof(e), f, 0) == 1 && e[0] == 0 && srp_fpv_found_get(e, 1, g, 4) == 0);
    /* 16 is the most */
    CHECK(srp_fpv_found_put(e, sizeof(e), f, SRP_FPV_FOUND_MAX) == 161);
    CHECK(srp_fpv_found_get(e, 161, g, SRP_FPV_FOUND_MAX) == 16 && g[15].channel == 16);
    CHECK(srp_fpv_found_put(e, sizeof(e), f, SRP_FPV_FOUND_MAX + 1) == 0);
    e[0] = SRP_FPV_FOUND_MAX + 1;
    CHECK(srp_fpv_found_get(e, sizeof(e), g, SRP_FPV_FOUND_MAX) == -1);
    CHECK(srp_fpv_found_put(e, 30, f, 3) == 0);
}

static srp_fpv_part_t part(uint32_t frame, uint8_t idx, uint8_t flags, const uint8_t *d, uint16_t len)
{
    return (srp_fpv_part_t){.frame = frame, .part = idx, .flags = flags, .resolution = 2, .len = len, .data = d};
}

static void test_asm(void)
{
    uint8_t buf[16];
    const uint8_t d[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    srp_fpv_asm_t a;
    srp_fpv_asm_init(&a, buf, sizeof(buf));
    srp_fpv_part_t p;

    /* three parts, in order */
    p = part(10, 0, 0, d, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE && a.active && a.len == 4 && a.resolution == 2);
    p = part(10, 1, SRP_FPV_P_RESTORED, d + 4, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE && a.len == 8);
    p = part(10, 2, SRP_FPV_P_LAST, d, 2);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DONE && a.len == 10 && a.done == 1 && !a.active);
    CHECK(a.restored && buf[0] == 1 && buf[7] == 8 && buf[8] == 1 && buf[9] == 2);

    /* a frame of one part */
    p = part(11, 0, SRP_FPV_P_LAST, d, 8);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DONE && a.len == 8 && a.done == 2 && !a.restored);

    /* a part skipped: the frame goes, then the stray parts after it are dropped too */
    p = part(12, 0, 0, d, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE);
    p = part(12, 2, 0, d, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DROP && a.dropped == 1 && !a.active && a.len == 0);
    p = part(12, 3, SRP_FPV_P_LAST, d, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DROP && a.dropped == 1 && a.done == 2);

    /* a part of another frame in the middle */
    p = part(13, 0, 0, d, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE);
    p = part(14, 1, 0, d, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DROP && a.dropped == 2);

    /* a new part 0 before the last frame ended: the old one is dropped, the new one starts */
    p = part(15, 0, 0, d, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE);
    p = part(16, 0, 0, d + 4, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE && a.dropped == 3 && a.frame == 16 && a.len == 4);
    p = part(16, 1, SRP_FPV_P_LAST, d, 1);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DONE && a.len == 5 && buf[0] == 5 && buf[4] == 1);

    /* ABORT for the frame in progress drops it; for another frame, nothing changes */
    p = part(17, 0, 0, d, 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE);
    p = part(99, 0, SRP_FPV_P_ABORT, NULL, 0);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DROP && a.active && a.dropped == 3);
    p = part(17, 0, SRP_FPV_P_ABORT, NULL, 0);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DROP && !a.active && a.dropped == 4);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DROP && a.dropped == 4);  /* idle: not counted again */

    /* bigger than the buffer */
    p = part(18, 0, 0, d, 8);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE);
    p = part(18, 1, 0, d, 8);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE && a.len == 16);     /* exactly full */
    p = part(18, 2, SRP_FPV_P_LAST, d, 1);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DROP && a.too_big == 1 && a.dropped == 5 && !a.active);

    /* an empty last part ends the frame */
    p = part(19, 0, 0, d, 3);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_MORE);
    p = part(19, 1, SRP_FPV_P_LAST, NULL, 0);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DONE && a.len == 3 && a.done == 4);
    /* a part 1 with nothing started */
    p = part(20, 1, SRP_FPV_P_LAST, d, 3);
    CHECK(srp_fpv_asm_feed(&a, &p) == SRP_FPV_ASM_DROP && a.dropped == 5);
}

/* --- the Tab5's typed calls, against a fake radio_call() --- */
static struct {
    uint8_t type;
    uint8_t req[SRP_MAX_PAYLOAD];
    size_t req_len;
    int calls;
    int rc;
    uint8_t rsp[128];
    size_t rsp_len;
} fake;

/* radio_refused_here(): the real one is in radio.c; this counts the calls. */
static int g_refused;
int radio_refused_here(void)
{
    g_refused++;
    return SRP_ERR_BAD_PAYLOAD;
}

int radio_call(uint8_t type, const void *req, size_t req_len, void *rsp, size_t rsp_cap, size_t *rsp_len,
               uint32_t timeout_ms)
{
    (void)timeout_ms;
    fake.calls++;
    fake.type = type;
    fake.req_len = req_len;
    if (req_len) {
        memcpy(fake.req, req, req_len);
    }
    if (fake.rc != SRP_OK) {
        return fake.rc;
    }
    size_t n = fake.rsp_len < rsp_cap ? fake.rsp_len : rsp_cap;
    if (rsp && n) {
        memcpy(rsp, fake.rsp, n);
    }
    *rsp_len = n;
    return SRP_OK;
}

static struct {
    int parts, airs, scans;
    void *ctx;
    srp_fpv_part_t last_part;
    uint8_t part_copy[SRP_FPV_PART_MAX];
    srp_fpv_air_t last_air;
    srp_fpv_found_t found[SRP_FPV_FOUND_MAX];
    size_t n_found;
} got;

static void on_part(void *ctx, const srp_fpv_part_t *p)
{
    got.parts++;
    got.ctx = ctx;
    got.last_part = *p;
    memcpy(got.part_copy, p->data, p->len);
}

static void on_air(void *ctx, const srp_fpv_air_t *a)
{
    got.airs++;
    got.ctx = ctx;
    got.last_air = *a;
}

static void on_scan(void *ctx, const srp_fpv_found_t *f, size_t n)
{
    got.scans++;
    got.ctx = ctx;
    got.n_found = n;
    memcpy(got.found, f, n * sizeof(*f));
}

static void test_calls(void)
{
    memset(&fake, 0, sizeof(fake));

    /* config: the request, and what the C5 says it applied */
    srp_fpv_config_t ap = {.channel = 44, .flags = SRP_FPV_F_VIDEO | SRP_FPV_F_LOCK, .air_id = 0x4242};
    fake.rsp_len = srp_fpv_config_put(fake.rsp, sizeof(fake.rsp), &ap);
    srp_fpv_config_t out;
    memset(&out, 0, sizeof(out));
    CHECK(radio_fpv_config(44, SRP_FPV_F_VIDEO | SRP_FPV_F_LOCK, 0, 20, &out) == SRP_OK);
    CHECK(fake.type == 0x80 && fake.req_len == 8 && fake.req[0] == 44 && fake.req[1] == 5 && fake.req[2] == 0 &&
          fake.req[4] == 20);
    CHECK(out.channel == 44 && out.air_id == 0x4242);
    CHECK(radio_fpv_config(7, 0, 0, 0, NULL) == SRP_OK);
    int calls = fake.calls;
    CHECK(radio_fpv_config(12, 0, 0, 0, NULL) == SRP_ERR_BAD_PAYLOAD);     /* not a channel it takes */
    CHECK(radio_fpv_config(0, 0, 0, 0, NULL) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_fpv_config(7, 0x08, 0, 0, NULL) == SRP_ERR_BAD_PAYLOAD);   /* a reserved flag */
    CHECK(fake.calls == calls);                 /* nothing went out */
    fake.rsp_len = 7;                           /* a reply too short to decode */
    CHECK(radio_fpv_config(7, 0, 0, 0, &out) == SRP_E_REPLY);
    fake.rc = SRP_ERR_MODE;
    CHECK(radio_fpv_config(7, 0, 0, 0, &out) == SRP_ERR_MODE);
    fake.rc = SRP_ERR_BUSY;
    CHECK(radio_fpv_config(7, 0, 0, 0, &out) == SRP_ERR_BUSY);
    fake.rc = SRP_OK;

    /* stat */
    srp_fpv_stat_t st = {.frames = 1000, .blocks_fec = 3, .vframes_sent = 77, .channel = 7, .fec_k = 6,
                         .queue_kb = 40, .rssi = -55};
    fake.rsp_len = srp_fpv_stat_put(fake.rsp, sizeof(fake.rsp), &st);
    srp_fpv_stat_t so;
    CHECK(radio_fpv_stat(&so) == SRP_OK && fake.type == 0x81 && fake.req_len == 0);
    CHECK(so.frames == 1000 && so.blocks_fec == 3 && so.vframes_sent == 77 && so.channel == 7 && so.rssi == -55);
    CHECK(radio_fpv_stat(NULL) == SRP_ERR_BAD_PAYLOAD);
    fake.rsp_len = 59;
    CHECK(radio_fpv_stat(&so) == SRP_E_REPLY);
    fake.rc = SRP_ERR_UNKNOWN;                  /* firmware built without the mode */
    CHECK(radio_fpv_stat(&so) == SRP_ERR_UNKNOWN);
    fake.rc = SRP_OK;

    /* scan */
    fake.rsp[0] = 36;
    fake.rsp_len = 1;
    uint8_t chans = 0;
    CHECK(radio_fpv_scan(3, 0, &chans) == SRP_OK && chans == 36);
    CHECK(fake.type == 0x84 && fake.req_len == 4 && fake.req[0] == 3 && fake.req[2] == 0 && fake.req[3] == 0);
    CHECK(radio_fpv_scan(1, 100, NULL) == SRP_OK && fake.req[2] == 100);
    calls = fake.calls;
    CHECK(radio_fpv_scan(0, 0, &chans) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_fpv_scan(4, 0, &chans) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_fpv_scan(1, 20, &chans) == SRP_ERR_BAD_PAYLOAD);
    CHECK(radio_fpv_scan(1, 5000, &chans) == SRP_ERR_BAD_PAYLOAD);
    CHECK(fake.calls == calls);
    fake.rsp_len = 0;
    CHECK(radio_fpv_scan(1, 0, &chans) == SRP_E_REPLY);
    fake.rc = SRP_ERR_BUSY;
    CHECK(radio_fpv_scan(1, 0, &chans) == SRP_ERR_BUSY);
    fake.rc = SRP_OK;

    /* events */
    int ctx;
    memset(&got, 0, sizeof(got));
    uint8_t jpeg[6] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10};
    uint8_t pl[SRP_FPV_PART_HDR_LEN + sizeof(jpeg)];
    srp_fpv_part_t pp = {.frame = 5, .part = 0, .flags = SRP_FPV_P_LAST, .resolution = 4, .rssi = -48,
                         .len = sizeof(jpeg), .data = jpeg};
    size_t pl_len = srp_fpv_part_put(pl, sizeof(pl), &pp);
    srp_frame_t ev = {.flags = SRP_F_EVENT, .type = SRP_T_FPV_FRAME, .len = (uint16_t)pl_len, .payload = pl};
    CHECK(radio_fpv_handle_event(&ev) && got.parts == 0);  /* ours, no callback: swallowed */
    radio_fpv_on_part(on_part, &ctx);
    radio_fpv_on_air(on_air, &ctx);
    radio_fpv_on_scan(on_scan, &ctx);
    CHECK(radio_fpv_handle_event(&ev) && got.parts == 1 && got.ctx == &ctx);
    CHECK(got.last_part.frame == 5 && got.last_part.flags == 1 && got.last_part.rssi == -48 &&
          got.last_part.len == 6 && got.part_copy[1] == 0xD8);
    ev.len = 7;                                 /* shorter than the header: dropped, still ours */
    CHECK(radio_fpv_handle_event(&ev) && got.parts == 1);

    uint8_t al[SRP_FPV_AIR_LEN];
    srp_fpv_air_t aa = {.air_id = 0x0A0B, .version = 5, .flags = SRP_FPV_AIR_HAS_CONFIG, .fec_k = 6, .fec_n = 12};
    srp_fpv_air_put(al, sizeof(al), &aa);
    srp_frame_t ev2 = {.flags = SRP_F_EVENT, .type = SRP_T_FPV_AIR, .len = SRP_FPV_AIR_LEN, .payload = al};
    CHECK(radio_fpv_handle_event(&ev2) && got.airs == 1 && got.last_air.air_id == 0x0A0B && got.last_air.fec_n == 12);
    ev2.len = SRP_FPV_AIR_LEN - 1;
    CHECK(radio_fpv_handle_event(&ev2) && got.airs == 1);

    uint8_t fl[1 + 2 * SRP_FPV_FOUND_LEN];
    srp_fpv_found_t ff[2] = {{.channel = 7, .air_id = 1, .packets = 900, .rssi = -40, .resolution = 4},
                             {.channel = 44, .air_id = 2, .packets = 30, .rssi = -80, .resolution = 0xFF}};
    srp_fpv_found_put(fl, sizeof(fl), ff, 2);
    srp_frame_t ev3 = {.flags = SRP_F_EVENT, .type = SRP_T_FPV_SCAN, .len = sizeof(fl), .payload = fl};
    CHECK(radio_fpv_handle_event(&ev3) && got.scans == 1 && got.n_found == 2);
    CHECK(got.found[0].channel == 7 && got.found[0].packets == 900 && got.found[1].channel == 44 &&
          got.found[1].resolution == 0xFF);
    uint8_t none = 0;
    srp_frame_t ev4 = {.flags = SRP_F_EVENT, .type = SRP_T_FPV_SCAN, .len = 1, .payload = &none};
    CHECK(radio_fpv_handle_event(&ev4) && got.scans == 2 && got.n_found == 0);  /* nothing found */
    ev3.len = sizeof(fl) - 1;                   /* damaged: no callback */
    CHECK(radio_fpv_handle_event(&ev3) && got.scans == 2);

    /* not ours: another type, the stat type as an event, or a reply */
    srp_frame_t other = {.flags = SRP_F_EVENT, .type = 0x42, .len = 3, .payload = pl};
    CHECK(!radio_fpv_handle_event(&other));
    srp_frame_t stat_ev = {.flags = SRP_F_EVENT, .type = SRP_T_FPV_STAT, .len = 0, .payload = pl};
    CHECK(!radio_fpv_handle_event(&stat_ev));
    srp_frame_t rep = {.flags = SRP_F_REPLY, .type = SRP_T_FPV_FRAME, .len = (uint16_t)pl_len, .payload = pl};
    CHECK(!radio_fpv_handle_event(&rep) && got.parts == 1);
    radio_fpv_on_part(NULL, NULL);
    ev.len = (uint16_t)pl_len;
    CHECK(radio_fpv_handle_event(&ev) && got.parts == 1);
}

int main(void)
{
    test_sizes();
    test_channels();
    test_config();
    test_stat();
    test_part();
    test_air();
    test_scan();
    test_asm();
    test_calls();
    return DONE();
}
