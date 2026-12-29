/* sapp_gecko's XMODEM-CRC sender against a receiver in memory, on a clock that only moves when it waits. */
#include <stdlib.h>
#include <string.h>
#include "gecko_xmodem.h"
#include "../t.h"

enum { F_NONE, F_NAK_ONCE, F_NAK_ALWAYS, F_CAN, F_CAN_AT_EOT, F_LOSE_ACK, F_SILENT, F_NO_C, F_IO, F_NAK_EOT, F_NOISE,
       F_DOUBLE_ACK, F_SOURCE, F_ONE_CAN };

typedef struct {
    int fault;
    uint32_t at;                /* the block (from 1, not wrapped) the fault hits */
    uint32_t clock, blocks, sent_frames, eots, cancel_at, cans;
    uint8_t q[16], got[80000];
    int qn, hit;
    uint32_t got_len, size, progress_last;
    int protocol_errors;
} rx_t;

static uint8_t file[80000];

static void reply(rx_t *r, uint8_t c) { if (r->qn < (int)sizeof r->q) r->q[r->qn++] = c; }

static int rd(void *ctx, uint8_t *buf, size_t max, uint32_t ms)
{
    rx_t *r = ctx;
    (void)max;
    if (r->fault == F_IO && r->hit) {
        return -1;
    }
    if (!r->qn) {
        r->clock += ms;
        return 0;
    }
    buf[0] = r->q[0];
    memmove(r->q, r->q + 1, (size_t)--r->qn);
    return 1;
}

static int wr(void *ctx, const uint8_t *d, size_t n)
{
    rx_t *r = ctx;
    if (d[0] == 0x18) {
        r->cans++;
        return 0;
    }
    if (n == 1 && d[0] == 0x04) {
        r->eots++;
        if (r->fault == F_CAN_AT_EOT) { reply(r, 0x18); reply(r, 0x18); }
        else if (r->fault == F_NAK_EOT && r->eots == 1) reply(r, 0x15);
        else reply(r, 0x06);
        return 0;
    }
    r->sent_frames++;
    if (n != 133 || d[0] != 0x01 || (uint8_t)~d[1] != d[2]
        || gecko_crc16(d + 3, 128) != (uint16_t)(d[131] << 8 | d[132])) {
        r->protocol_errors++;
        return 0;
    }
    uint32_t block = r->blocks + 1;
    if (d[1] == (uint8_t)r->blocks && r->blocks) {      /* a repeat of the last one: acknowledge it again */
        reply(r, 0x06);
        return 0;
    }
    if (d[1] != (uint8_t)block) {
        r->protocol_errors++;
        return 0;
    }
    bool here = block == r->at;
    if (here && r->fault == F_NAK_ONCE && !r->hit) { r->hit = 1; reply(r, 0x15); return 0; }
    if (here && r->fault == F_NAK_ALWAYS) { reply(r, 0x15); return 0; }
    if (here && r->fault == F_CAN) { reply(r, 0x18); reply(r, 0x18); return 0; }
    if (here && r->fault == F_ONE_CAN && !r->hit) { r->hit = 1; reply(r, 0x18); return 0; }
    if (here && r->fault == F_SILENT) { return 0; }
    if (here && r->fault == F_IO) { r->hit = 1; return 0; }
    memcpy(r->got + r->got_len, d + 3, 128);
    r->got_len += 128;
    r->blocks++;
    if (here && r->fault == F_LOSE_ACK) return 0;
    if (r->fault == F_NOISE) { reply(r, 'x'); reply(r, 'C'); reply(r, 0); }
    reply(r, 0x06);
    if (here && r->fault == F_DOUBLE_ACK) reply(r, 0x06);
    return 0;
}

static uint32_t clk(void *ctx) { return ((rx_t *)ctx)->clock; }
static bool stop(void *ctx) { rx_t *r = ctx; return r->cancel_at && r->blocks >= r->cancel_at; }
static void prog(void *ctx, uint32_t sent, uint32_t total)
{
    rx_t *r = ctx;
    if (sent < r->progress_last || sent > total) r->protocol_errors++;
    r->progress_last = sent;
}
static int src(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
    rx_t *r = ctx;
    if (r->fault == F_SOURCE && off >= (r->at - 1) * 128) return -1;
    if (len > 50) len = 50;
    memcpy(buf, file + off, len);
    return (int)len;
}

static rx_t r;
static gecko_xm_stats_t st;

static gecko_xm_err_t run(int fault, uint32_t at, uint32_t size, uint32_t cancel_at, uint32_t total_ms)
{
    memset(&r, 0, sizeof r);
    r.fault = fault;
    r.at = at;
    r.size = size;
    r.cancel_at = cancel_at;
    r.clock = 0xFFFFF000u;          /* the clock wraps during the test */
    if (fault != F_NO_C) {
        r.q[0] = 'b'; r.q[1] = 'C'; r.qn = 2;
    }
    gecko_io_t io = {.read = rd, .write = wr, .now_ms = clk, .cancelled = stop, .ctx = &r};
    gecko_file_t f = {src, &r, size};
    gecko_xm_opts_t o = {.retries = 4, .total_timeout_ms = total_ms, .progress = prog, .progress_ctx = &r};
    return gecko_xmodem_send(&io, &f, &o, &st);
}

static bool same(uint32_t size)
{
    if (r.got_len != (size + 127) / 128 * 128 || memcmp(r.got, file, size)) return false;
    for (uint32_t i = size; i < r.got_len; i++) if (r.got[i] != 0xFF) return false;
    return !r.protocol_errors;
}

int main(void)
{
    for (size_t i = 0; i < sizeof file; i++) file[i] = (uint8_t)(i * 13 + i / 251);
    CHECK(gecko_crc16((const uint8_t *)"123456789", 9) == 0x31C3);

    static const uint32_t sizes[] = {1, 127, 128, 129, 254 * 128, 255 * 128, 256 * 128, 600 * 128 + 5};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        CHECK(run(F_NONE, 0, sizes[i], 0, 0) == GECKO_XM_OK && same(sizes[i]));     /* wraps after 255 */
        CHECK(st.acked_bytes == sizes[i] && r.progress_last == sizes[i] && !st.retries && r.eots == 1 && !r.cans);
    }
    CHECK(run(F_NAK_ONCE, 3, 1000, 0, 0) == GECKO_XM_OK && same(1000) && st.retries == 1);
    CHECK(run(F_LOSE_ACK, 3, 1000, 0, 0) == GECKO_XM_OK && same(1000) && st.retries == 1);
    CHECK(run(F_LOSE_ACK, 256, 300 * 128, 0, 0) == GECKO_XM_OK && same(300 * 128));
    CHECK(run(F_DOUBLE_ACK, 3, 1000, 0, 0) == GECKO_XM_OK && same(1000));
    CHECK(run(F_NOISE, 0, 1000, 0, 0) == GECKO_XM_OK && same(1000));
    CHECK(run(F_NAK_EOT, 0, 1000, 0, 0) == GECKO_XM_OK && r.eots == 2);
    CHECK(run(F_NAK_ALWAYS, 3, 1000, 0, 0) == GECKO_XM_NAK && st.retries == 4 && st.acked_bytes == 256 && r.cans);
    CHECK(run(F_SILENT, 2, 1000, 0, 0) == GECKO_XM_TIMEOUT && st.retries == 4 && r.cans);
    CHECK(run(F_CAN, 5, 1000, 0, 0) == GECKO_XM_REMOTE_CANCEL && st.acked_bytes == 512 && r.cans);
    CHECK(run(F_ONE_CAN, 5, 1000, 0, 0) == GECKO_XM_OK && same(1000) && st.retries == 1);
    CHECK(run(F_CAN_AT_EOT, 0, 1000, 0, 0) == GECKO_XM_REMOTE_CANCEL && st.acked_bytes == 1000);
    CHECK(run(F_NO_C, 0, 1000, 0, 0) == GECKO_XM_NO_START && !r.sent_frames && r.cans);
    CHECK(run(F_IO, 4, 1000, 0, 0) == GECKO_XM_IO && st.acked_bytes == 384);
    CHECK(run(F_SOURCE, 3, 1000, 0, 0) == GECKO_XM_SOURCE && st.acked_bytes == 256 && r.cans);
    CHECK(run(F_NONE, 0, 1000, 2, 0) == GECKO_XM_CANCELLED && st.acked_bytes <= 256 && r.cans);
    CHECK(run(F_SILENT, 2, 1000, 0, 5000) == GECKO_XM_TIME_LIMIT && r.cans);
    return DONE();
}
