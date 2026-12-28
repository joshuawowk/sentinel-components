/* XMODEM-CRC sender (include/gecko_xmodem.h). */
#include <string.h>
#include "gecko_xmodem.h"

#define SOH 0x01
#define EOT 0x04
#define ACK 0x06
#define NAK 0x15
#define CAN 0x18

#define SLICE_MS 100                /* how soon a cancel is noticed */
#define SETTLE_MS 1000              /* for the ACKs of repeated sends */

enum { R_TIMEOUT = -1, R_IO = -2, R_CANCEL = -3, R_LIMIT = -4 };

typedef struct {
    const gecko_io_t *io;
    uint32_t start, total_ms;
    uint8_t cans, word;             /* CANs in a row; letters of "aborted" seen */
} xm_t;

uint16_t gecko_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int b = 0; b < 8; b++) {
            crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
        }
    }
    return crc;
}

static uint32_t now(const xm_t *x)
{
    return x->io->now_ms(x->io->ctx);
}

/* Has the receiver given up? One 0x18 may be line noise. */
static bool aborted(xm_t *x, uint8_t c)
{
    static const char word[] = "aborted";
    x->cans = c == CAN ? (uint8_t)(x->cans + 1) : 0;
    x->word = c == (uint8_t)word[x->word] ? (uint8_t)(x->word + 1) : c == 'a';
    return x->cans >= 2 || x->word == sizeof word - 1;
}

/* The next received byte before `since + ms`, or why there is none. */
static int next_byte(const xm_t *x, uint32_t since, uint32_t ms)
{
    for (;;) {
        if (x->io->cancelled && x->io->cancelled(x->io->ctx)) {
            return R_CANCEL;
        }
        if (now(x) - x->start >= x->total_ms) {
            return R_LIMIT;
        }
        uint32_t used = now(x) - since;
        if (used >= ms) {
            return R_TIMEOUT;
        }
        uint8_t c;
        int n = x->io->read(x->io->ctx, &c, 1, ms - used < SLICE_MS ? ms - used : SLICE_MS);
        if (n < 0) {
            return R_IO;
        }
        if (n) {
            return c;
        }
    }
}

static gecko_xm_err_t give_up(const xm_t *x, gecko_xm_err_t why)
{
    static const uint8_t can[3] = {CAN, CAN, CAN};
    if (why != GECKO_XM_IO) {
        x->io->write(x->io->ctx, can, sizeof can);
    }
    return why;
}

static gecko_xm_err_t of_read(int r)
{
    return r == R_IO ? GECKO_XM_IO : r == R_CANCEL ? GECKO_XM_CANCELLED : GECKO_XM_TIME_LIMIT;
}

/* Sends a frame until it is acknowledged. */
static gecko_xm_err_t send_frame(xm_t *x, const uint8_t *frame, size_t len, uint32_t reply_ms, unsigned retries,
                                 gecko_xm_stats_t *stats)
{
    gecko_xm_err_t last = GECKO_XM_TIMEOUT;
    unsigned unanswered = 0;
    for (unsigned attempt = 0; attempt <= retries; attempt++) {
        /* What is left over from an earlier send does not count for this one. */
        for (int i = 0; i < 64; i++) {
            uint8_t c;
            int n = x->io->read(x->io->ctx, &c, 1, 0);
            if (n < 0) {
                return GECKO_XM_IO;
            }
            if (!n) {
                break;
            }
            if (aborted(x, c)) {
                return GECKO_XM_REMOTE_CANCEL;
            }
        }
        if (attempt) {
            stats->retries++;
        }
        if (len > 1) {
            stats->data_sent = true;    /* before write: even a failed one may have got through */
        }
        if (x->io->write(x->io->ctx, frame, len)) {
            return GECKO_XM_IO;
        }
        unanswered++;
        uint32_t since = now(x);
        for (;;) {
            int r = next_byte(x, since, reply_ms);
            if (r >= 0 && aborted(x, (uint8_t)r)) {
                return GECKO_XM_REMOTE_CANCEL;
            }
            if (r == ACK) {
                /* A late ACK was for an earlier copy: the others' must not count for the next block. */
                for (since = now(x); --unanswered && (r = next_byte(x, since, SETTLE_MS)) >= 0; since = now(x)) {
                    if (aborted(x, (uint8_t)r)) {
                        return GECKO_XM_REMOTE_CANCEL;
                    }
                    if (r != ACK && r != NAK) {
                        unanswered++;
                    }
                }
                return GECKO_XM_OK;
            }
            if (r == NAK) {
                unanswered--;
                last = GECKO_XM_NAK;
                break;
            }
            if (r == R_TIMEOUT) {
                last = GECKO_XM_TIMEOUT;
                break;
            }
            if (r < 0) {
                return of_read(r);
            }
            /* anything else (a queued 'C', noise, text): keep waiting */
        }
    }
    return last;
}

gecko_xm_err_t gecko_xmodem_send(const gecko_io_t *io, const gecko_file_t *data, const gecko_xm_opts_t *opts,
                                 gecko_xm_stats_t *stats)
{
    static const gecko_xm_opts_t none;
    gecko_xm_stats_t mine;
    if (!opts) {
        opts = &none;
    }
    if (!stats) {
        stats = &mine;
    }
    memset(stats, 0, sizeof *stats);
    const uint32_t start_ms = opts->start_timeout_ms ? opts->start_timeout_ms : 10000;
    const uint32_t reply_ms = opts->reply_timeout_ms ? opts->reply_timeout_ms : 10000;
    const unsigned retries = opts->retries ? opts->retries : 10;
    xm_t x = {io, io->now_ms(io->ctx), opts->total_timeout_ms ? opts->total_timeout_ms : 600000, 0, 0};

    for (;;) {
        int r = next_byte(&x, x.start, start_ms);
        if (r == 'C') {
            break;
        }
        if (r >= 0 && aborted(&x, (uint8_t)r)) {
            return give_up(&x, GECKO_XM_REMOTE_CANCEL);
        }
        if (r < 0) {
            return give_up(&x, r == R_TIMEOUT ? GECKO_XM_NO_START : of_read(r));
        }
    }

    uint8_t frame[3 + GECKO_XM_BLOCK + 2];
    uint8_t number = 1;
    for (uint32_t off = 0; off < data->size; number++) {
        uint32_t want = data->size - off < GECKO_XM_BLOCK ? data->size - off : GECKO_XM_BLOCK;
        memset(frame + 3, 0xFF, GECKO_XM_BLOCK);
        for (uint32_t got = 0; got < want;) {
            int n = data->read_at(data->ctx, off + got, frame + 3 + got, want - got);
            if (n <= 0 || (uint32_t)n > want - got) {
                return give_up(&x, GECKO_XM_SOURCE);
            }
            got += (uint32_t)n;
        }
        frame[0] = SOH;
        frame[1] = number;      /* wraps 255 -> 0 */
        frame[2] = (uint8_t)~number;
        uint16_t crc = gecko_crc16(frame + 3, GECKO_XM_BLOCK);
        frame[3 + GECKO_XM_BLOCK] = (uint8_t)(crc >> 8);
        frame[4 + GECKO_XM_BLOCK] = (uint8_t)crc;
        gecko_xm_err_t e = send_frame(&x, frame, sizeof frame, reply_ms, retries, stats);
        if (e) {
            return give_up(&x, e);
        }
        off += want;
        stats->acked_bytes = off;
        if (opts->progress) {
            opts->progress(opts->progress_ctx, off, data->size);
        }
    }
    const uint8_t eot = EOT;
    gecko_xm_err_t e = send_frame(&x, &eot, 1, reply_ms, retries, stats);
    return e ? give_up(&x, e) : GECKO_XM_OK;
}
