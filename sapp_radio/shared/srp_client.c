/* Sentinel radio protocol, the Tab5's side (srp_client.h). */
#include <string.h>
#include "srp_client.h"

#define RATE_SETTLE_MS  5u      /* after a rate change, before the check */
#define RATE_CHECK_MS   200u
#define RATE_CHECKS     3

void srp_client_init(srp_client_t *c, const srp_io_t *io, uint32_t baud, bool rtscts)
{
    memset(c, 0, sizeof(*c));
    c->io = *io;
    c->baud = baud;
    c->rtscts = rtscts;
    srp_parser_init(&c->parser);
}

void srp_client_on_event(srp_client_t *c, srp_event_cb_t cb, void *ctx)
{
    c->on_event = cb;
    c->event_ctx = ctx;
}

static void on_frame(void *ctx, const srp_frame_t *f)
{
    srp_client_t *c = ctx;
    if (f->flags & SRP_F_EVENT) {
        c->events++;
        if (c->on_event) {
            c->in_event = true;
            c->on_event(c->event_ctx, f);
            c->in_event = false;
        }
        return;
    }
    if (!(f->flags & SRP_F_REPLY) || !c->waiting || c->got || f->type != c->want_type || f->seq != c->want_seq) {
        c->stray++;
        return;
    }
    c->got = true;
    c->got_flags = f->flags;
    if (f->flags & SRP_F_ERROR) {
        c->err_code = f->len > 0 ? f->payload[0] : SRP_ERR_INTERNAL;
        if (c->err_code == SRP_OK) {
            c->err_code = SRP_ERR_INTERNAL;
        }
        size_t n = f->len > 1 ? f->len - 1u : 0;
        if (n > sizeof(c->err_text) - 1) {
            n = sizeof(c->err_text) - 1;
        }
        memcpy(c->err_text, f->payload + 1, n);
        c->err_text[n] = '\0';
        c->rsp_len = 0;
        return;
    }
    size_t n = f->len < c->rsp_cap ? f->len : c->rsp_cap;
    if (n > 0) {
        memcpy(c->rsp, f->payload, n);
    }
    c->rsp_len = n;
}

static int read_some(srp_client_t *c, uint32_t timeout_ms)
{
    int n = c->io.read(c->io.ctx, c->rx, sizeof(c->rx), timeout_ms);
    if (n < 0) {
        return SRP_E_IO;
    }
    if (n > 0) {
        srp_parser_feed(&c->parser, c->rx, (size_t)n, on_frame, c);
    }
    return n;
}

int srp_call(srp_client_t *c, uint8_t type, const void *req, size_t req_len,
             void *rsp, size_t rsp_cap, size_t *rsp_len, uint32_t timeout_ms)
{
    if (rsp_len) {
        *rsp_len = 0;
    }
    if (c->in_event || c->waiting) {
        return SRP_E_BUSY;
    }
    if (req_len > SRP_MAX_PAYLOAD) {
        return SRP_E_TOO_BIG;
    }
    c->seq++;
    size_t n = srp_encode(c->tx, sizeof(c->tx), 0, type, c->seq, req, req_len);
    if (n == 0) {
        return SRP_E_TOO_BIG;
    }
    c->err_text[0] = '\0';
    c->want_type = type;
    c->want_seq = c->seq;
    c->rsp = rsp;
    c->rsp_cap = rsp ? rsp_cap : 0;
    c->rsp_len = 0;
    c->got = false;
    c->waiting = true;
    int rc = SRP_E_TIMEOUT;
    if (c->io.write(c->io.ctx, c->tx, n) <= 0) {
        rc = SRP_E_IO;
        goto out;
    }
    uint32_t start = c->io.now_ms(c->io.ctx);
    for (;;) {
        uint32_t spent = c->io.now_ms(c->io.ctx) - start;
        if (c->got || spent >= timeout_ms) {
            break;
        }
        if (read_some(c, timeout_ms - spent) < 0) {
            rc = SRP_E_IO;
            goto out;
        }
    }
    if (c->got) {
        rc = (c->got_flags & SRP_F_ERROR) ? (int)c->err_code : SRP_OK;
        if (rsp_len) {
            *rsp_len = c->rsp_len;
        }
    }
out:
    c->waiting = false;
    c->rsp = NULL;
    return rc;
}

int srp_pump(srp_client_t *c, uint32_t timeout_ms)
{
    if (c->in_event || c->waiting) {
        return SRP_E_BUSY;
    }
    uint32_t before = c->parser.frames;
    int n = read_some(c, timeout_ms);
    if (n < 0) {
        return n;
    }
    return (int)(c->parser.frames - before);
}

int srp_hello(srp_client_t *c, srp_hello_t *out, uint32_t timeout_ms)
{
    uint8_t req[2] = {SRP_PROTO_MAJOR, SRP_PROTO_MINOR};
    uint8_t rsp[SRP_HELLO_LEN + 64];
    size_t n = 0;
    int rc = srp_call(c, SRP_T_HELLO, req, sizeof(req), rsp, sizeof(rsp), &n, timeout_ms);
    if (rc != SRP_OK) {
        return rc;
    }
    return srp_hello_get(rsp, n, out) ? SRP_OK : SRP_E_REPLY;
}

int srp_ping(srp_client_t *c, const void *data, size_t len, uint32_t timeout_ms)
{
    size_t n = 0;
    int rc = srp_call(c, SRP_T_PING, data, len, c->scratch, sizeof(c->scratch), &n, timeout_ms);
    if (rc != SRP_OK) {
        return rc;
    }
    return (n == len && (len == 0 || memcmp(c->scratch, data, len) == 0)) ? SRP_OK : SRP_E_REPLY;
}

int srp_status(srp_client_t *c, srp_status_t *out, uint32_t timeout_ms)
{
    uint8_t rsp[SRP_STATUS_LEN + 64];
    size_t n = 0;
    int rc = srp_call(c, SRP_T_STATUS, NULL, 0, rsp, sizeof(rsp), &n, timeout_ms);
    if (rc != SRP_OK) {
        return rc;
    }
    return srp_status_get(rsp, n, out) ? SRP_OK : SRP_E_REPLY;
}

static int call_u8(srp_client_t *c, uint8_t type, const uint8_t *req, size_t req_len)
{
    uint8_t now = 0;
    size_t n = 0;
    int rc = srp_call(c, type, req, req_len, &now, 1, &n, 500);
    if (rc == SRP_OK && n < 1) {
        rc = SRP_E_REPLY;
    }
    return rc;
}

int srp_set_region(srp_client_t *c, uint8_t region, bool sold)
{
    uint8_t req[2] = {region, sold ? SRP_REGION_SOLD : 0};
    return call_u8(c, SRP_T_SET_REGION, req, sizeof(req));
}

int srp_set_mode(srp_client_t *c, uint8_t mode)
{
    return call_u8(c, SRP_T_SET_MODE, &mode, 1);
}

int srp_reboot(srp_client_t *c)
{
    return srp_call(c, SRP_T_REBOOT, NULL, 0, NULL, 0, NULL, 500);
}

static void pause_ms(srp_client_t *c, uint32_t ms)
{
    if (c->io.sleep_ms) {
        c->io.sleep_ms(c->io.ctx, ms);
        return;
    }
    uint32_t start = c->io.now_ms(c->io.ctx);
    for (uint32_t spent = 0; spent < ms; spent = c->io.now_ms(c->io.ctx) - start) {
        if (srp_pump(c, ms - spent) < 0) {
            break;
        }
    }
}

static void use_rate(srp_client_t *c, uint32_t baud, bool rtscts)
{
    c->io.set_baud(c->io.ctx, baud, rtscts);
    c->baud = baud;
    c->rtscts = rtscts;
    c->parser.n = 0;        /* bytes from before the change are noise now */
}

static int check_link(srp_client_t *c)
{
    static const uint8_t probe[4] = {'r', 'a', 't', 'e'};
    int rc = SRP_E_TIMEOUT;
    for (int i = 0; i < RATE_CHECKS && rc != SRP_OK; i++) {
        rc = srp_ping(c, probe, sizeof(probe), RATE_CHECK_MS);
    }
    return rc;
}

/*
 * When the check fails, the C5 is on one of three rates, by its rules (svc.c):
 *   the old one, after reverting a change that no good frame confirmed (SRP_BAUD_CONFIRM_MS);
 *   the new one, when a ping reached it but its reply was lost;
 *   the boot rate, after SRP_IDLE_REVERT_MS without a good frame.
 * Look in that order, waiting for each rule's time.
 */
int srp_set_baud(srp_client_t *c, uint32_t baud, bool rtscts)
{
    uint8_t req[5];
    srp_put32(req, baud);
    req[4] = rtscts ? SRP_BAUD_RTSCTS : 0;
    int rc = srp_call(c, SRP_T_SET_BAUD, req, sizeof(req), NULL, 0, NULL, 500);
    if (rc == SRP_E_TIMEOUT) {
        /* the C5 may have changed rate and lost its reply: it reverts unless a frame confirms */
        pause_ms(c, SRP_BAUD_CONFIRM_MS + 100u);
        return rc;
    }
    if (rc != SRP_OK || !c->io.set_baud) {
        if (rc == SRP_OK) {
            c->baud = baud;
            c->rtscts = rtscts;
        }
        return rc;
    }
    uint32_t old = c->baud;
    bool old_flow = c->rtscts;
    use_rate(c, baud, rtscts);
    pause_ms(c, RATE_SETTLE_MS);
    if (check_link(c) == SRP_OK) {
        return SRP_OK;
    }
    use_rate(c, old, old_flow);
    pause_ms(c, SRP_BAUD_CONFIRM_MS + 100u);
    if (check_link(c) == SRP_OK) {
        return SRP_E_BAUD;
    }
    use_rate(c, baud, rtscts);
    if (check_link(c) == SRP_OK) {
        return SRP_OK;          /* it got there; only replies were lost */
    }
    use_rate(c, SRP_BOOT_BAUD, false);
    pause_ms(c, SRP_IDLE_REVERT_MS + 100u);     /* counted from the C5's last good frame, at most now */
    return check_link(c) == SRP_OK ? SRP_E_BAUD : SRP_E_TIMEOUT;
}
