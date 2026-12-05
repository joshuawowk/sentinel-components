/* C5 radio service core (svc.h). */
#include <string.h>
#include "svc.h"

#define MIN_BAUD 9600u

static void lock(svc_t *s)
{
    if (s->pf.lock) {
        s->pf.lock(s->pf.ctx);
    }
}

static void unlock(svc_t *s)
{
    if (s->pf.unlock) {
        s->pf.unlock(s->pf.ctx);
    }
}

/* Encode the payload already in s->tx + SRP_HDR_LEN and send it. Called with the lock held. */
static int send(svc_t *s, uint8_t flags, uint8_t type, uint8_t seq, size_t len)
{
    size_t n = srp_encode(s->tx, sizeof(s->tx), flags, type, seq, s->tx + SRP_HDR_LEN, len);
    if (n == 0) {
        return -1;
    }
    return s->pf.write(s->pf.ctx, s->tx, n) > 0 ? 0 : -1;
}

void svc_err_text(svc_t *s, const char *text)
{
    size_t n = 0;
    while (text && text[n] && n < sizeof(s->err_text) - 1) {
        s->err_text[n] = text[n];
        n++;
    }
    s->err_text[n] = '\0';
}

static int h_hello(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    srp_hello_t h = {
        .proto_major = SRP_PROTO_MAJOR,
        .proto_minor = SRP_PROTO_MINOR,
        .caps = s->pf.caps,
        .max_payload = SRP_MAX_PAYLOAD,
        .max_baud = s->pf.max_baud,
        .region = s->region,
        .mode = s->mode,
    };
    memcpy(h.mac, s->pf.mac, sizeof(h.mac));
    memcpy(h.fw_version, s->pf.fw_version, sizeof(h.fw_version) - 1);
    *rsp_len = srp_hello_put(rsp, cap, &h);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_ping(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)s;
    if (req->len > cap) {
        return SRP_ERR_INTERNAL;
    }
    memcpy(rsp, req->payload, req->len);
    *rsp_len = req->len;
    return SRP_OK;
}

static int h_status(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    srp_status_t st = {0};
    if (s->pf.status) {
        s->pf.status(s->pf.ctx, &st);
    }
    st.rx_frames = s->parser.frames;
    st.rx_bad = s->parser.bad_header + s->parser.bad_crc;
    st.rx_skipped = s->parser.skipped;
    st.baud = s->baud;
    st.mode = s->mode;
    st.region = s->region;
    *rsp_len = srp_status_put(rsp, cap, &st);
    return *rsp_len ? SRP_OK : SRP_ERR_INTERNAL;
}

static int h_set_baud(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)rsp;
    (void)cap;
    if (req->len < 5) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    uint32_t baud = srp_get32(req->payload);
    bool rtscts = (req->payload[4] & SRP_BAUD_RTSCTS) != 0;
    if (baud < MIN_BAUD || baud > s->pf.max_baud) {
        svc_err_text(s, "rate out of range");
        return SRP_ERR_BAD_PAYLOAD;
    }
    *rsp_len = 0;
    if (s->pf.set_baud) {
        s->after_baud = true;
        s->next_baud = baud;
        s->next_rtscts = rtscts;
    } else {
        s->baud = baud;     /* USB: nothing to change */
        s->rtscts = rtscts;
    }
    return SRP_OK;
}

static int h_reboot(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    (void)rsp;
    (void)cap;
    *rsp_len = 0;
    s->after_reboot = true;
    return SRP_OK;
}

static int h_set_region(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (req->len < 2 || cap < 1) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    uint8_t region = req->payload[0];
    bool sold = (req->payload[1] & SRP_REGION_SOLD) != 0;
    if (region != SRP_REGION_US_CA && region != SRP_REGION_LAB) {
        svc_err_text(s, "unknown region");
        return SRP_ERR_BAD_PAYLOAD;
    }
    /* Once a request says "sold", Licensed Laboratory stays locked until the C5 restarts: a
     * later request cannot drop the flag to unlock it. RAM only, so a bench unit that saw the
     * flag gets lab mode back with a restart. The lock is advisory: the C5 has no sold state of
     * its own and trusts the Tab5 side (README, rule 6). */
    static bool sold_seen;
    if (sold) {
        sold_seen = true;
    }
    if (region == SRP_REGION_LAB && (sold || sold_seen)) {
        svc_err_text(s, "Licensed Laboratory is locked on sold units");
        return SRP_ERR_DENIED;
    }
    s->region = region;
    rsp[0] = s->region;
    *rsp_len = 1;
    return SRP_OK;
}

static int h_set_mode(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    if (req->len < 1 || cap < 1) {
        return SRP_ERR_BAD_PAYLOAD;
    }
    uint8_t mode = req->payload[0];
    if (mode != s->mode) {
        if (mode != SRP_MODE_IDLE && !s->pf.set_mode) {
            return SRP_ERR_UNSUPPORTED;
        }
        if (s->pf.set_mode) {
            int rc = s->pf.set_mode(s->pf.ctx, mode);
            if (rc != SRP_OK) {
                s->mode = SRP_MODE_IDLE;
                return rc;
            }
        }
        s->mode = mode;
    }
    rsp[0] = s->mode;
    *rsp_len = 1;
    return SRP_OK;
}

void svc_init(svc_t *s, const svc_platform_t *pf)
{
    memset(s, 0, sizeof(*s));
    s->pf = *pf;
    s->region = SRP_REGION_US_CA;
    s->mode = SRP_MODE_IDLE;
    s->baud = SRP_BOOT_BAUD;
    s->last_good = pf->now_ms(pf->ctx);
    srp_parser_init(&s->parser);
    svc_register(s, SRP_T_HELLO, h_hello);
    svc_register(s, SRP_T_PING, h_ping);
    svc_register(s, SRP_T_STATUS, h_status);
    svc_register(s, SRP_T_SET_BAUD, h_set_baud);
    svc_register(s, SRP_T_REBOOT, h_reboot);
    svc_register(s, SRP_T_SET_REGION, h_set_region);
    svc_register(s, SRP_T_SET_MODE, h_set_mode);
}

void svc_register(svc_t *s, uint8_t type, svc_handler_t h)
{
    /* The table has a slot for every type (0x00-0xFF), so -Wtype-limits calls this check always
     * true; it stays in case the table ever shrinks. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"
    if (type < sizeof(s->handlers) / sizeof(s->handlers[0])) {
        s->handlers[type] = h;
    }
#pragma GCC diagnostic pop
}

static void on_request(void *ctx, const srp_frame_t *f)
{
    svc_t *s = ctx;
    s->confirming = false;      /* any good frame proves the current rate */
    s->last_good = s->pf.now_ms(s->pf.ctx);
    if (f->flags & (SRP_F_REPLY | SRP_F_EVENT)) {
        return;                 /* only the C5 sends these */
    }
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"     /* always true with 0x100 slots; kept, as above */
    svc_handler_t h = f->type < sizeof(s->handlers) / sizeof(s->handlers[0]) ? s->handlers[f->type] : NULL;
#pragma GCC diagnostic pop
    size_t len = 0;
    s->err_text[0] = '\0';
    int rc = h ? h(s, f, s->rsp, sizeof(s->rsp), &len) : SRP_ERR_UNKNOWN;
    if (rc != SRP_OK) {
        s->rsp[0] = (uint8_t)rc;
        size_t n = strlen(s->err_text);
        memcpy(s->rsp + 1, s->err_text, n);
        len = 1 + n;
        s->after_baud = false;
        s->after_reboot = false;
    }
    lock(s);
    memcpy(s->tx + SRP_HDR_LEN, s->rsp, len);
    send(s, (uint8_t)(rc == SRP_OK ? SRP_F_REPLY : SRP_F_REPLY | SRP_F_ERROR), f->type, f->seq, len);
    unlock(s);
    if (s->after_baud) {
        s->after_baud = false;
        s->old_baud = s->baud;
        s->old_rtscts = s->rtscts;
        s->pf.set_baud(s->pf.ctx, s->next_baud, s->next_rtscts);
        s->baud = s->next_baud;
        s->rtscts = s->next_rtscts;
        s->confirming = true;
        s->confirm_since = s->pf.now_ms(s->pf.ctx);
    }
    if (s->after_reboot) {
        s->after_reboot = false;
        s->pf.reboot(s->pf.ctx);
    }
}

void svc_input(svc_t *s, const uint8_t *data, size_t len)
{
    srp_parser_feed(&s->parser, data, len, on_request, s);
}

static void change_rate(svc_t *s, uint32_t baud, bool rtscts)
{
    s->pf.set_baud(s->pf.ctx, baud, rtscts);
    s->baud = baud;
    s->rtscts = rtscts;
    s->parser.n = 0;
}

void svc_tick(svc_t *s)
{
    if (!s->pf.set_baud) {
        return;
    }
    uint32_t now = s->pf.now_ms(s->pf.ctx);
    if (s->confirming) {
        if (now - s->confirm_since >= SRP_BAUD_CONFIRM_MS) {
            s->confirming = false;
            change_rate(s, s->old_baud, s->old_rtscts);
        }
    } else if ((s->baud != SRP_BOOT_BAUD || s->rtscts) && now - s->last_good >= SRP_IDLE_REVERT_MS) {
        change_rate(s, SRP_BOOT_BAUD, false);
    }
}

int svc_event(svc_t *s, uint8_t type, const void *payload, size_t len)
{
    if (len > SRP_MAX_PAYLOAD) {
        return -1;
    }
    lock(s);
    if (len > 0) {
        memcpy(s->tx + SRP_HDR_LEN, payload, len);
    }
    int rc = send(s, SRP_F_EVENT, type, s->event_seq++, len);
    unlock(s);
    return rc;
}

void svc_announce(svc_t *s)
{
    uint8_t buf[SRP_HELLO_LEN];
    size_t n = 0;
    srp_frame_t none = {0};
    if (h_hello(s, &none, buf, sizeof(buf), &n) == SRP_OK) {
        svc_event(s, SRP_T_HELLO, buf, n);
    }
}
