/*
 * The Tab5's radio client (srp_client.c) against the C5 service core (firmware/c5_radio/main/
 * svc.c) over an in-memory link with a fake clock. Bytes sent at one rate and read at another
 * arrive garbled, as on a real UART.
 */
#include <string.h>
#include "srp_client.h"
#include "svc.h"
#include "t.h"

#define CAP 65536

typedef struct {
    uint8_t b[CAP];
    uint32_t rate[CAP];         /* the sender's link rate for each byte */
    size_t r, w;
} pipe_t;

static pipe_t to_c5, to_tab5;
static uint32_t now;
static uint32_t tab5_baud = SRP_BOOT_BAUD, c5_baud = SRP_BOOT_BAUD;
static svc_t svc;
static int reboots;
static int drop_next_reply;
static int pass_replies;        /* let this many C5 frames through first, */
static int drop_replies;        /* then lose this many on the way back */
static int break_next_rate;     /* the C5 lands on a wrong rate once */

static void put(pipe_t *p, const uint8_t *d, size_t n, uint32_t rate)
{
    for (size_t i = 0; i < n && p->w < CAP; i++) {
        p->b[p->w] = d[i];
        p->rate[p->w] = rate;
        p->w++;
    }
}

static size_t take(pipe_t *p, uint8_t *out, size_t cap, uint32_t my_rate)
{
    size_t n = 0;
    while (p->r < p->w && n < cap) {
        uint8_t b = p->b[p->r];
        out[n++] = p->rate[p->r] == my_rate ? b : (uint8_t)(b * 7u + 13u);
        p->r++;
    }
    return n;
}

/* The C5 side runs whenever the Tab5 waits. */
static void run_c5(void)
{
    uint8_t buf[512];
    size_t n;
    while ((n = take(&to_c5, buf, sizeof(buf), c5_baud)) > 0) {
        svc_input(&svc, buf, n);
    }
    svc_tick(&svc);
}

/* --- the C5's platform --- */
static int c5_write(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    if (drop_next_reply) {
        drop_next_reply = 0;
        return (int)n;
    }
    if (pass_replies > 0) {
        pass_replies--;
    } else if (drop_replies > 0) {
        drop_replies--;
        return (int)n;
    }
    put(&to_tab5, d, n, c5_baud);
    return (int)n;
}
static void c5_set_baud(void *ctx, uint32_t baud, bool rtscts)
{
    (void)ctx;
    (void)rtscts;
    if (break_next_rate) {
        break_next_rate = 0;
        baud ^= 1u;
    }
    c5_baud = baud;
}
static void c5_reboot(void *ctx) { (void)ctx; reboots++; }
static uint32_t c5_now(void *ctx) { (void)ctx; return now; }
static void c5_status(void *ctx, srp_status_t *st)
{
    (void)ctx;
    st->uptime_ms = now;
    st->free_heap = 123456;
    st->min_free_heap = 100000;
    st->reset_reason = 1;
}

static const svc_platform_t C5 = {
    .write = c5_write, .set_baud = c5_set_baud, .reboot = c5_reboot, .now_ms = c5_now,
    .status = c5_status, .mac = {0x58, 0xE6, 0xC5, 0x00, 0x00, 0x01}, .fw_version = "0.1.0",
    .max_baud = 5000000,
};

/* --- the Tab5's link --- */
static int tab5_write(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    put(&to_c5, d, n, tab5_baud);
    return (int)n;
}
static int tab5_read(void *ctx, uint8_t *buf, size_t cap, uint32_t timeout_ms)
{
    (void)ctx;
    if (to_tab5.r == to_tab5.w) {
        run_c5();
    }
    if (to_tab5.r == to_tab5.w) {
        now += timeout_ms;
        run_c5();
        return 0;
    }
    return (int)take(&to_tab5, buf, cap, tab5_baud);
}
static int tab5_set_baud(void *ctx, uint32_t baud, bool rtscts)
{
    (void)ctx;
    (void)rtscts;
    tab5_baud = baud;
    return 0;
}
static uint32_t tab5_now(void *ctx) { (void)ctx; return now; }
static void tab5_sleep(void *ctx, uint32_t ms)
{
    (void)ctx;
    now += ms;
    run_c5();
}

static const srp_io_t TAB5 = {
    .write = tab5_write, .read = tab5_read, .set_baud = tab5_set_baud, .now_ms = tab5_now,
    .sleep_ms = tab5_sleep,
};

static srp_client_t cl;
static int events, hello_events, log_events, busy_in_event;
static char last_log[64];

static void on_event(void *ctx, const srp_frame_t *f)
{
    (void)ctx;
    events++;
    if (f->type == SRP_T_HELLO) {
        hello_events++;
    }
    if (f->type == SRP_T_LOG && f->len >= 1) {
        log_events++;
        size_t n = f->len - 1u < sizeof(last_log) - 1 ? f->len - 1u : sizeof(last_log) - 1;
        memcpy(last_log, f->payload + 1, n);
        last_log[n] = '\0';
    }
    /* a callback may not make calls */
    if (srp_ping(&cl, "x", 1, 100) == SRP_E_BUSY) {
        busy_in_event++;
    }
}

static void reset(void)
{
    memset(&to_c5, 0, sizeof(to_c5));
    memset(&to_tab5, 0, sizeof(to_tab5));
    now = 1000;
    tab5_baud = c5_baud = SRP_BOOT_BAUD;
    reboots = drop_next_reply = pass_replies = drop_replies = break_next_rate = 0;
    events = hello_events = log_events = busy_in_event = 0;
    svc_init(&svc, &C5);
    srp_client_init(&cl, &TAB5, SRP_BOOT_BAUD, false);
    srp_client_on_event(&cl, on_event, NULL);
}

static int h_slow_answer(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len)
{
    (void)req;
    (void)cap;
    /* a handler may send an event before its reply */
    static const uint8_t note[] = {3, 'b', 'u', 's', 'y'};
    svc_event(s, SRP_T_LOG, note, sizeof(note));
    memcpy(rsp, "late", 4);
    *rsp_len = 4;
    return SRP_OK;
}

/* The C5 reached the new rate but its replies were lost: the two ends must still meet. */
static void test_rate_lost_replies(void)
{
    /* replies lost only during the check: the Tab5 finds the C5 on the new rate */
    reset();
    CHECK(srp_set_baud(&cl, 2000000, false) == SRP_OK);
    pass_replies = 1;           /* the SET_BAUD reply, */
    drop_replies = 3;           /* then the three check pings */
    CHECK(srp_set_baud(&cl, 4000000, false) == SRP_OK);
    CHECK(tab5_baud == 4000000 && c5_baud == 4000000 && cl.baud == 4000000);
    CHECK(srp_ping(&cl, "ok", 2, 300) == SRP_OK);

    /* lost on the new rate for longer: both end up on the boot rate */
    reset();
    CHECK(srp_set_baud(&cl, 2000000, false) == SRP_OK);
    pass_replies = 1;
    drop_replies = 6;           /* three checks on the new rate, then three more */
    uint32_t t0 = now;
    CHECK(srp_set_baud(&cl, 4000000, false) == SRP_E_BAUD);
    CHECK(tab5_baud == SRP_BOOT_BAUD && c5_baud == SRP_BOOT_BAUD && cl.baud == SRP_BOOT_BAUD);
    CHECK(srp_ping(&cl, "ok", 2, 300) == SRP_OK);
    CHECK(now - t0 < 8000);

    /* the SET_BAUD reply itself is lost: the call fails, and the C5 is back on the old rate */
    reset();
    drop_replies = 1;
    CHECK(srp_set_baud(&cl, 2000000, false) == SRP_E_TIMEOUT);
    CHECK(c5_baud == SRP_BOOT_BAUD && cl.baud == SRP_BOOT_BAUD);
    CHECK(srp_ping(&cl, "ok", 2, 300) == SRP_OK);

    /* RTS/CTS on the boot rate also goes back to plain after a quiet spell */
    reset();
    CHECK(srp_set_baud(&cl, SRP_BOOT_BAUD, true) == SRP_OK && svc.rtscts);
    now += SRP_IDLE_REVERT_MS;
    svc_tick(&svc);
    CHECK(!svc.rtscts && svc.baud == SRP_BOOT_BAUD);
}

static void test_hello_and_basics(void)
{
    reset();
    srp_hello_t h;
    CHECK(srp_hello(&cl, &h, 300) == SRP_OK);
    CHECK(h.proto_major == SRP_PROTO_MAJOR && h.proto_minor == SRP_PROTO_MINOR);
    CHECK(h.mac[0] == 0x58 && h.mac[5] == 0x01);
    CHECK(strcmp(h.fw_version, "0.1.0") == 0);
    CHECK(h.region == SRP_REGION_US_CA && h.mode == SRP_MODE_IDLE);
    CHECK(h.max_baud == 5000000 && h.max_payload == SRP_MAX_PAYLOAD && h.caps == 0);

    static uint8_t big[SRP_MAX_PAYLOAD + 1];
    for (size_t i = 0; i < sizeof(big); i++) {
        big[i] = (uint8_t)i;
    }
    CHECK(srp_ping(&cl, NULL, 0, 300) == SRP_OK);
    CHECK(srp_ping(&cl, "a", 1, 300) == SRP_OK);
    CHECK(srp_ping(&cl, big, SRP_MAX_PAYLOAD, 300) == SRP_OK);
    CHECK(srp_ping(&cl, big, SRP_MAX_PAYLOAD + 1, 300) == SRP_E_TOO_BIG);

    srp_status_t st;
    CHECK(srp_status(&cl, &st, 300) == SRP_OK);
    CHECK(st.rx_frames == 5 && st.rx_bad == 0 && st.baud == SRP_BOOT_BAUD);
    CHECK(st.free_heap == 123456 && st.region == SRP_REGION_US_CA);

    /* unknown and reserved types */
    CHECK(srp_call(&cl, 0x55, NULL, 0, NULL, 0, NULL, 300) == SRP_ERR_UNKNOWN);
    CHECK(srp_call(&cl, 0xF0, NULL, 0, NULL, 0, NULL, 300) == SRP_ERR_UNKNOWN);

    /* a reply longer than the caller's buffer is cut */
    uint8_t small[4];
    size_t n = 0;
    CHECK(srp_call(&cl, SRP_T_PING, "abcdefgh", 8, small, sizeof(small), &n, 300) == SRP_OK);
    CHECK(n == 4 && memcmp(small, "abcd", 4) == 0);
    CHECK(cl.stray == 0);
}

static void test_mode_and_region(void)
{
    reset();
    CHECK(srp_set_mode(&cl, SRP_MODE_IDLE) == SRP_OK);
    CHECK(srp_set_mode(&cl, SRP_MODE_802154) == SRP_ERR_UNSUPPORTED);
    CHECK(srp_call(&cl, SRP_T_SET_MODE, NULL, 0, NULL, 0, NULL, 300) == SRP_ERR_BAD_PAYLOAD);

    CHECK(srp_set_region(&cl, SRP_REGION_US_CA, false) == SRP_OK);
    CHECK(srp_set_region(&cl, SRP_REGION_LAB, false) == SRP_OK);
    srp_hello_t h;
    CHECK(srp_hello(&cl, &h, 300) == SRP_OK && h.region == SRP_REGION_LAB);
    CHECK(srp_set_region(&cl, SRP_REGION_US_CA, true) == SRP_OK);
    CHECK(srp_set_region(&cl, SRP_REGION_LAB, true) == SRP_ERR_DENIED);
    CHECK(strcmp(cl.err_text, "Licensed Laboratory is locked on sold units") == 0);
    CHECK(srp_hello(&cl, &h, 300) == SRP_OK && h.region == SRP_REGION_US_CA);
    CHECK(srp_set_region(&cl, 9, false) == SRP_ERR_BAD_PAYLOAD);
    CHECK(strcmp(cl.err_text, "unknown region") == 0);
    CHECK(srp_ping(&cl, "z", 1, 300) == SRP_OK && cl.err_text[0] == '\0');
}

static void test_rate(void)
{
    reset();
    CHECK(srp_set_baud(&cl, 2000000, false) == SRP_OK);
    CHECK(tab5_baud == 2000000 && c5_baud == 2000000 && cl.baud == 2000000);
    CHECK(srp_ping(&cl, "fast", 4, 300) == SRP_OK);
    /* traffic keeps the rate */
    now += SRP_IDLE_REVERT_MS - 1;
    svc_tick(&svc);
    CHECK(c5_baud == 2000000);
    CHECK(srp_ping(&cl, "fast", 4, 300) == SRP_OK);
    now += SRP_IDLE_REVERT_MS - 1;
    svc_tick(&svc);
    CHECK(c5_baud == 2000000);

    /* out of range */
    CHECK(srp_set_baud(&cl, 100, false) == SRP_ERR_BAD_PAYLOAD);
    CHECK(srp_set_baud(&cl, 6000000, false) == SRP_ERR_BAD_PAYLOAD);
    CHECK(strcmp(cl.err_text, "rate out of range") == 0);
    CHECK(tab5_baud == 2000000 && c5_baud == 2000000);

    /* the C5 does not land on the new rate: both ends end up on the old one */
    CHECK(srp_ping(&cl, "keep", 4, 300) == SRP_OK);
    break_next_rate = 1;
    CHECK(srp_set_baud(&cl, 4000000, true) == SRP_E_BAUD);
    CHECK(tab5_baud == 2000000 && c5_baud == 2000000 && cl.baud == 2000000);
    CHECK(srp_ping(&cl, "back", 4, 300) == SRP_OK);

    /* the C5's own timer: a change that no good frame confirms is undone */
    reset();
    uint8_t req[5];
    srp_put32(req, 3000000);
    req[4] = 0;
    CHECK(srp_call(&cl, SRP_T_SET_BAUD, req, sizeof(req), NULL, 0, NULL, 300) == SRP_OK);
    CHECK(c5_baud == 3000000 && tab5_baud == SRP_BOOT_BAUD);
    now += SRP_BAUD_CONFIRM_MS - 1;
    svc_tick(&svc);
    CHECK(c5_baud == 3000000);
    now += 1;
    svc_tick(&svc);
    CHECK(c5_baud == SRP_BOOT_BAUD);
    CHECK(srp_ping(&cl, "boot", 4, 300) == SRP_OK);

    /* a quiet link goes back to the boot rate, where the next app finds it */
    CHECK(srp_set_baud(&cl, 2000000, false) == SRP_OK);
    now += SRP_IDLE_REVERT_MS;
    svc_tick(&svc);
    CHECK(c5_baud == SRP_BOOT_BAUD);
    CHECK(srp_ping(&cl, "gone", 4, 300) == SRP_E_TIMEOUT);
    tab5_set_baud(NULL, SRP_BOOT_BAUD, false);
    cl.parser.n = 0;
    CHECK(srp_ping(&cl, "here", 4, 300) == SRP_OK);
    /* and stays there */
    now += 10 * SRP_IDLE_REVERT_MS;
    svc_tick(&svc);
    CHECK(c5_baud == SRP_BOOT_BAUD && svc.baud == SRP_BOOT_BAUD);
}

static void test_events_and_noise(void)
{
    reset();
    /* the hello the C5 sends when it starts */
    svc_announce(&svc);
    CHECK(srp_pump(&cl, 50) == 1);
    CHECK(hello_events == 1 && busy_in_event == 1);
    CHECK(srp_pump(&cl, 50) == 0);

    /* an event waiting ahead of a reply */
    uint8_t log[] = {2, 'h', 'i'};
    CHECK(svc_event(&svc, SRP_T_LOG, log, sizeof(log)) == 0);
    CHECK(srp_ping(&cl, "p", 1, 300) == SRP_OK);
    CHECK(log_events == 1 && strcmp(last_log, "hi") == 0 && cl.events == 2);

    /* noise on the line in both directions */
    static const uint8_t junk[] = "garbage \xA5\xC3\x10\x01 more garbage\r\n";
    put(&to_tab5, junk, sizeof(junk), tab5_baud);
    put(&to_c5, junk, sizeof(junk), c5_baud);
    CHECK(srp_ping(&cl, "q", 1, 300) == SRP_OK);
    CHECK(cl.parser.skipped > 0 && svc.parser.skipped > 0);
    srp_status_t st;
    CHECK(srp_status(&cl, &st, 300) == SRP_OK && st.rx_skipped == svc.parser.skipped);
}

static void test_lost_and_stray(void)
{
    reset();
    /* a lost reply times out; the next call works */
    drop_next_reply = 1;
    uint32_t t0 = now;
    CHECK(srp_ping(&cl, "lost", 4, 300) == SRP_E_TIMEOUT);
    CHECK(now - t0 >= 300);
    CHECK(srp_ping(&cl, "next", 4, 300) == SRP_OK);

    /* an error reply with no payload reads as an internal error; the real reply is then stray */
    uint8_t fr[SRP_OVERHEAD];
    size_t n = srp_encode(fr, sizeof(fr), SRP_F_REPLY | SRP_F_ERROR, SRP_T_PING, (uint8_t)(cl.seq + 1), NULL, 0);
    put(&to_tab5, fr, n, tab5_baud);
    CHECK(srp_ping(&cl, "e", 1, 300) == SRP_ERR_INTERNAL);
    CHECK(srp_pump(&cl, 50) == 1 && cl.stray == 1);

    /* a reply for the wrong type does not answer the call */
    n = srp_encode(fr, sizeof(fr), SRP_F_REPLY, SRP_T_STATUS, (uint8_t)(cl.seq + 1), NULL, 0);
    put(&to_tab5, fr, n, tab5_baud);
    CHECK(srp_ping(&cl, "t", 1, 300) == SRP_OK && cl.stray == 2);

    /* handlers a mode adds */
    svc_register(&svc, 0x10, h_slow_answer);
    uint8_t out[8];
    size_t got = 0;
    int logs = log_events;
    CHECK(srp_call(&cl, 0x10, NULL, 0, out, sizeof(out), &got, 300) == SRP_OK);
    CHECK(got == 4 && memcmp(out, "late", 4) == 0);
    CHECK(log_events == logs + 1 && strcmp(last_log, "busy") == 0);

    /* restart */
    CHECK(srp_reboot(&cl) == SRP_OK && reboots == 1);
}

static int mode_calls;
static int c5_set_mode(void *ctx, uint8_t mode)
{
    (void)ctx;
    mode_calls++;
    return (mode == SRP_MODE_802154 || mode == SRP_MODE_IDLE) ? SRP_OK : SRP_ERR_NO_MODULE;
}

/* A link with no rate (USB-Serial-JTAG on a bench C5), and a firmware with a radio mode. */
static void test_usb_and_modes(void)
{
    reset();
    svc_platform_t pf = C5;
    pf.set_baud = NULL;
    pf.set_mode = c5_set_mode;
    pf.caps = SRP_CAP_802154;
    svc_init(&svc, &pf);
    srp_io_t io = TAB5;
    io.set_baud = NULL;
    srp_client_init(&cl, &io, SRP_BOOT_BAUD, false);

    CHECK(srp_set_baud(&cl, 2000000, true) == SRP_OK);
    CHECK(cl.baud == 2000000 && svc.baud == 2000000 && c5_baud == SRP_BOOT_BAUD);
    CHECK(srp_ping(&cl, "usb", 3, 300) == SRP_OK);

    srp_hello_t h;
    CHECK(srp_hello(&cl, &h, 300) == SRP_OK && h.caps == SRP_CAP_802154);
    CHECK(srp_set_mode(&cl, SRP_MODE_802154) == SRP_OK && mode_calls == 1);
    CHECK(srp_set_mode(&cl, SRP_MODE_802154) == SRP_OK && mode_calls == 1);   /* already on */
    CHECK(srp_set_mode(&cl, SRP_MODE_WIFI) == SRP_ERR_NO_MODULE);
    /* a mode that failed to start leaves the C5 idle */
    CHECK(srp_hello(&cl, &h, 300) == SRP_OK && h.mode == SRP_MODE_IDLE);
    CHECK(srp_set_mode(&cl, SRP_MODE_802154) == SRP_OK && mode_calls == 3);
    CHECK(srp_set_mode(&cl, SRP_MODE_IDLE) == SRP_OK && mode_calls == 4 && svc.mode == SRP_MODE_IDLE);
}

int main(void)
{
    test_hello_and_basics();
    test_mode_and_region();
    test_rate();
    test_events_and_noise();
    test_lost_and_stray();
    test_usb_and_modes();
    test_rate_lost_replies();
    return DONE();
}
