/* Sentinel radio protocol: CRCs, frames, the stream parser and payload codecs. */
#include <stdlib.h>
#include <string.h>
#include "srp.h"
#include "srp_msg.h"
#include "t.h"

typedef struct {
    int n;
    srp_frame_t last;
    uint8_t payload[SRP_MAX_PAYLOAD];
    uint8_t types[64];
} got_t;

static void on_frame(void *ctx, const srp_frame_t *f)
{
    got_t *g = ctx;
    if (g->n < 64) {
        g->types[g->n] = f->type;
    }
    g->n++;
    g->last = *f;
    memcpy(g->payload, f->payload, f->len);
    g->last.payload = g->payload;
}

static void test_crc(void)
{
    CHECK(srp_crc32(0, "123456789", 9) == 0xCBF43926u);
    CHECK(srp_crc8("123456789", 9) == 0xF4u);
    /* in pieces */
    CHECK(srp_crc32(srp_crc32(0, "1234", 4), "56789", 5) == 0xCBF43926u);
}

static void test_encode(void)
{
    uint8_t out[SRP_MAX_FRAME + 8];
    uint8_t pl[SRP_MAX_PAYLOAD + 1];
    for (size_t i = 0; i < sizeof(pl); i++) {
        pl[i] = (uint8_t)(i * 31u + 7u);
    }
    size_t n = srp_encode(out, sizeof(out), SRP_F_REPLY, 0x12, 0x34, "abc", 3);
    CHECK(n == SRP_OVERHEAD + 3);
    CHECK(out[0] == 0xA5 && out[1] == 0xC3);
    CHECK(out[2] == 0x11);                      /* version 1, reply */
    CHECK(out[3] == 0x12 && out[4] == 0x34);
    CHECK(out[5] == 3 && out[6] == 0);
    CHECK(out[7] == srp_crc8(out + 2, 5));
    CHECK(memcmp(out + 8, "abc", 3) == 0);
    CHECK(srp_get32(out + 11) == srp_crc32(0, out + 2, 9));

    CHECK(srp_encode(out, sizeof(out), 0, 1, 1, NULL, 0) == SRP_OVERHEAD);
    CHECK(srp_encode(out, sizeof(out), 0, 1, 1, pl, SRP_MAX_PAYLOAD) == SRP_MAX_FRAME);
    CHECK(srp_encode(out, sizeof(out), 0, 1, 1, pl, SRP_MAX_PAYLOAD + 1) == 0);
    CHECK(srp_encode(out, SRP_OVERHEAD + 2, 0, 1, 1, pl, 3) == 0);    /* no room */
    CHECK(srp_encode(out, sizeof(out), 0, 1, 1, NULL, 3) == 0);

    /* payload already in place */
    memcpy(out + SRP_HDR_LEN, "xyz", 3);
    n = srp_encode(out, sizeof(out), 0, 2, 9, out + SRP_HDR_LEN, 3);
    got_t g = {0};
    srp_parser_t p;
    srp_parser_init(&p);
    CHECK(srp_parser_feed(&p, out, n, on_frame, &g) == 1);
    CHECK(g.last.len == 3 && memcmp(g.last.payload, "xyz", 3) == 0 && g.last.seq == 9);
}

static void test_parser(void)
{
    static uint8_t stream[4 * SRP_MAX_FRAME];
    static uint8_t pl[SRP_MAX_PAYLOAD];
    for (size_t i = 0; i < sizeof(pl); i++) {
        pl[i] = (uint8_t)(i ^ 0x5Au);
    }
    srp_parser_t p;
    got_t g;

    /* boot text, then two frames, fed one byte at a time */
    const char *boot = "ESP-ROM:esp32c5-eco2-20250121\r\nrst:0x1 (POWERON),boot:0x18 (SPI_FAST_FLASH_BOOT)\r\n";
    size_t n = strlen(boot);
    memcpy(stream, boot, n);
    n += srp_encode(stream + n, sizeof(stream) - n, SRP_F_EVENT, SRP_T_HELLO, 0, pl, 52);
    n += srp_encode(stream + n, sizeof(stream) - n, SRP_F_REPLY, SRP_T_PING, 7, pl, SRP_MAX_PAYLOAD);
    srp_parser_init(&p);
    memset(&g, 0, sizeof(g));
    for (size_t i = 0; i < n; i++) {
        srp_parser_feed(&p, stream + i, 1, on_frame, &g);
    }
    CHECK(g.n == 2);
    CHECK(g.types[0] == SRP_T_HELLO && g.types[1] == SRP_T_PING);
    CHECK(g.last.flags == SRP_F_REPLY && g.last.seq == 7 && g.last.len == SRP_MAX_PAYLOAD);
    CHECK(memcmp(g.last.payload, pl, SRP_MAX_PAYLOAD) == 0);
    CHECK(p.skipped == strlen(boot));
    CHECK(p.frames == 2 && p.bad_crc == 0 && p.bad_header == 0);
    CHECK(p.n == 0);

    /* all at once, and split at every point */
    srp_parser_init(&p);
    memset(&g, 0, sizeof(g));
    CHECK(srp_parser_feed(&p, stream, n, on_frame, &g) == 2);
    for (size_t cut = 1; cut < n; cut++) {
        srp_parser_init(&p);
        memset(&g, 0, sizeof(g));
        srp_parser_feed(&p, stream, cut, on_frame, &g);
        srp_parser_feed(&p, stream + cut, n - cut, on_frame, &g);
        CHECK(g.n == 2);
    }

    /* damaged payload: dropped, the next frame still arrives */
    n = srp_encode(stream, sizeof(stream), 0, 1, 1, pl, 100);
    stream[20] ^= 0x01;
    n += srp_encode(stream + n, sizeof(stream) - n, 0, 2, 2, pl, 10);
    srp_parser_init(&p);
    memset(&g, 0, sizeof(g));
    CHECK(srp_parser_feed(&p, stream, n, on_frame, &g) == 1);
    CHECK(g.last.type == 2 && p.bad_crc == 1);

    /* damaged length: the header check drops it at once */
    n = srp_encode(stream, sizeof(stream), 0, 1, 1, pl, 100);
    stream[6] = 0x07;                           /* len 0x0764 */
    n += srp_encode(stream + n, sizeof(stream) - n, 0, 3, 3, pl, 10);
    srp_parser_init(&p);
    memset(&g, 0, sizeof(g));
    CHECK(srp_parser_feed(&p, stream, n, on_frame, &g) == 1);
    CHECK(g.last.type == 3 && p.bad_header >= 1 && p.n == 0);

    /* a length over the maximum with a correct header check is refused too */
    n = srp_encode(stream, sizeof(stream), 0, 1, 1, NULL, 0);
    srp_put16(stream + 5, SRP_MAX_PAYLOAD + 1);
    stream[7] = srp_crc8(stream + 2, 5);
    n += srp_encode(stream + n, sizeof(stream) - n, 0, 4, 4, NULL, 0);
    srp_parser_init(&p);
    memset(&g, 0, sizeof(g));
    CHECK(srp_parser_feed(&p, stream, n, on_frame, &g) == 1 && g.last.type == 4);

    /* another protocol version is refused */
    n = srp_encode(stream, sizeof(stream), 0, 1, 1, NULL, 0);
    stream[2] = 0x20;
    stream[7] = srp_crc8(stream + 2, 5);
    srp_parser_init(&p);
    memset(&g, 0, sizeof(g));
    CHECK(srp_parser_feed(&p, stream, n, on_frame, &g) == 0 && p.bad_header == 1);

    /* false syncs in noise */
    static const uint8_t noise[] = {0xA5, 0xA5, 0xC3, 0x10, 0xA5, 0xC3, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xA5};
    memcpy(stream, noise, sizeof(noise));
    n = sizeof(noise) + srp_encode(stream + sizeof(noise), sizeof(stream), 0, 5, 5, "ok", 2);
    srp_parser_init(&p);
    memset(&g, 0, sizeof(g));
    CHECK(srp_parser_feed(&p, stream, n, on_frame, &g) == 1 && g.last.type == 5);

    /* random noise never crashes it, and a frame after it is found */
    srand(1234);
    for (int round = 0; round < 20; round++) {
        size_t len = 3000 + (size_t)(rand() % 5000);
        for (size_t i = 0; i < len && i < sizeof(stream); i++) {
            int r = rand() % 16;
            stream[i] = r == 0 ? SRP_SYNC0 : r == 1 ? SRP_SYNC1 : (uint8_t)rand();
        }
        srp_parser_init(&p);
        memset(&g, 0, sizeof(g));
        srp_parser_feed(&p, stream, len, on_frame, &g);
        int before = g.n;
        /* a header that was cut short can swallow the start of the next frame; send it twice */
        uint8_t fr[64];
        size_t fl = srp_encode(fr, sizeof(fr), 0, 6, 6, "end", 3);
        for (size_t k = 0; k < 2 * SRP_MAX_FRAME / fl + 2 && g.n == before; k++) {
            srp_parser_feed(&p, fr, fl, on_frame, &g);
        }
        CHECK(g.n > before && g.last.type == 6);
    }
}

static void test_codecs(void)
{
    srp_hello_t h = {
        .proto_major = 1, .proto_minor = 2, .mac = {1, 2, 3, 4, 5, 6}, .caps = 0x00000F03u,
        .max_payload = 2048, .max_baud = 5000000, .region = SRP_REGION_LAB, .mode = SRP_MODE_802154,
    };
    strcpy(h.fw_version, "0.1.0-dirty");
    uint8_t buf[SRP_HELLO_LEN + 8];
    CHECK(srp_hello_put(buf, sizeof(buf), &h) == SRP_HELLO_LEN);
    CHECK(srp_hello_put(buf, SRP_HELLO_LEN - 1, &h) == 0);
    srp_hello_t r;
    CHECK(srp_hello_get(buf, SRP_HELLO_LEN, &r));
    CHECK(r.proto_major == 1 && r.proto_minor == 2 && memcmp(r.mac, h.mac, 6) == 0);
    CHECK(r.caps == h.caps && r.max_payload == 2048 && r.max_baud == 5000000);
    CHECK(r.region == SRP_REGION_LAB && r.mode == SRP_MODE_802154);
    CHECK(strcmp(r.fw_version, "0.1.0-dirty") == 0);
    CHECK(!srp_hello_get(buf, SRP_HELLO_LEN - 1, &r));
    CHECK(srp_hello_get(buf, SRP_HELLO_LEN + 8, &r));          /* newer, longer: fine */
    memset(buf + 20, 'x', 32);                                  /* no NUL on the wire */
    CHECK(srp_hello_get(buf, SRP_HELLO_LEN, &r) && strlen(r.fw_version) == 31);
    memset(h.fw_version, 'y', sizeof(h.fw_version));            /* none in the struct either */
    CHECK(srp_hello_put(buf, sizeof(buf), &h) == SRP_HELLO_LEN && buf[51] == 0);

    srp_status_t s = {
        .uptime_ms = 0xDEADBEEFu, .free_heap = 300000, .min_free_heap = 250000, .rx_frames = 9,
        .rx_bad = 2, .rx_skipped = 77, .baud = 2000000, .mode = 1, .region = 1, .reset_reason = 3,
        .fpv_queue_kb = 36,
    };
    uint8_t sb[SRP_STATUS_LEN_FULL];
    CHECK(srp_status_put(sb, sizeof(sb), &s) == SRP_STATUS_LEN_FULL);
    CHECK(srp_status_put(sb, SRP_STATUS_LEN_FULL - 1, &s) == 0);
    CHECK(srp_status_put(sb, sizeof(sb), &s) == SRP_STATUS_LEN_FULL);
    srp_status_t q;
    CHECK(srp_status_get(sb, sizeof(sb), &q));
    CHECK(q.uptime_ms == s.uptime_ms && q.free_heap == s.free_heap && q.min_free_heap == s.min_free_heap);
    CHECK(q.rx_frames == 9 && q.rx_bad == 2 && q.rx_skipped == 77 && q.baud == 2000000);
    CHECK(q.mode == 1 && q.region == 1 && q.reset_reason == 3);
    CHECK(q.fpv_queue_kb == 36 && sb[31] == 36 && sb[32] == 0);
    /* the original 31-byte reply (an older C5) still reads, the new field as 0 */
    q.fpv_queue_kb = 99;
    CHECK(srp_status_get(sb, SRP_STATUS_LEN, &q) && q.fpv_queue_kb == 0 && q.reset_reason == 3);
    /* a longer reply from a newer C5 reads too */
    uint8_t longer[SRP_STATUS_LEN_FULL + 8] = {0};
    memcpy(longer, sb, sizeof(sb));
    CHECK(srp_status_get(longer, sizeof(longer), &q) && q.fpv_queue_kb == 36);
    CHECK(!srp_status_get(sb, SRP_STATUS_LEN - 1, &q));

    CHECK(strcmp(srp_err_str(SRP_ERR_DENIED), "not allowed") == 0);
    CHECK(strcmp(srp_err_str(SRP_E_TIMEOUT), "no answer from the C5") == 0);
    CHECK(strcmp(srp_err_str(SRP_ERR_MODE), "radio mode not running") == 0);
    CHECK(strcmp(srp_region_str(SRP_REGION_LAB), "Licensed Laboratory") == 0);
    CHECK(strcmp(srp_mode_str(SRP_MODE_OT_RCP), "thread-rcp") == 0);
}

int main(void)
{
    test_crc();
    test_encode();
    test_parser();
    test_codecs();
    return DONE();
}
