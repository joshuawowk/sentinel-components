/* sapp_radio/radio_route.c: which route to the C5 is in force, where it is looked for and what is
 * said when no C5 answers (sapp_radio.h, "The route"). */
#include <string.h>
#include "radio_route.h"
#include "radio_share.h"
#include "t.h"

#define ANY 0xffff

/* The C5 is at `at` (RADIO_ROUTE_AUTO: nowhere); the places asked are recorded. */
typedef struct {
    radio_route_t at, asked[8];
    int n;
} world_t;

static bool try_place(void *ctx, radio_route_t p)
{
    world_t *w = ctx;
    w->asked[w->n++] = p;
    return p == w->at;
}

static radio_route_t look(const rroute_in_t *in, radio_route_t at, world_t *w, unsigned *tried)
{
    *w = (world_t){.at = at};
    return rroute_search(in, try_place, w, tried);
}

static rroute_in_t fresh(void)
{
    return (rroute_in_t){.setting = RADIO_ROUTE_AUTO, .last = RADIO_ROUTE_AUTO, .usb = true, .mbus = true,
                         .grove_in_auto = true, .want_vid = ANY, .want_pid = ANY};
}

static void test_answers(void)
{
    rroute_in_t in = fresh();
    world_t w;
    unsigned tried;
    CHECK(look(&in, RADIO_ROUTE_USB, &w, &tried) == RADIO_ROUTE_USB && w.n == 1);
    CHECK(look(&in, RADIO_ROUTE_MBUS, &w, &tried) == RADIO_ROUTE_MBUS && w.n == 2 && w.asked[0] == RADIO_ROUTE_USB);
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.n == 3 && w.asked[1] == RADIO_ROUTE_MBUS);
    /* nowhere */
    CHECK(look(&in, RADIO_ROUTE_AUTO, &w, &tried) == RADIO_ROUTE_AUTO && w.n == 3);
    CHECK(tried == (RROUTE_BIT(RADIO_ROUTE_USB) | RROUTE_BIT(RADIO_ROUTE_MBUS) | RROUTE_BIT(RADIO_ROUTE_GROVE)));
}

static void test_grove_not_allowed(void)
{
    rroute_in_t in = fresh();
    in.grove_in_auto = false;
    world_t w;
    unsigned tried;
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_AUTO && w.n == 2);
    CHECK(!(tried & RROUTE_BIT(RADIO_ROUTE_GROVE)));
    in.last = RADIO_ROUTE_GROVE;    /* a stored Grove does not bring it back into Auto */
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_AUTO && w.n == 2);
    in.setting = RADIO_ROUTE_GROVE; /* but the user may choose it */
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.n == 1);
}

static void test_user_choice(void)
{
    static const radio_route_t chosen[] = {RADIO_ROUTE_USB, RADIO_ROUTE_MBUS, RADIO_ROUTE_GROVE};
    for (int i = 0; i < 3; i++) {
        rroute_in_t in = fresh();
        in.setting = chosen[i];
        in.last = RADIO_ROUTE_USB;          /* neither of these moves a chosen route */
        in.flashed_vid = 0x303a;
        in.flashed_pid = 0x1001;
        world_t w;
        unsigned tried;
        radio_route_t other = chosen[i] == RADIO_ROUTE_USB ? RADIO_ROUTE_MBUS : RADIO_ROUTE_USB;
        CHECK(look(&in, other, &w, &tried) == RADIO_ROUTE_AUTO);
        CHECK(w.n == 1 && w.asked[0] == chosen[i] && tried == RROUTE_BIT(chosen[i]));
    }
    bool store = true;
    radio_route_t ignored;
    CHECK(rroute_setting("mbus", NULL, RADIO_ROUTE_USB, true, false, &store, &ignored) == RADIO_ROUTE_MBUS && !store);
    CHECK(rroute_setting("auto", NULL, RADIO_ROUTE_USB, true, false, &store, &ignored) == RADIO_ROUTE_AUTO && !store);  /* Auto chosen later */
    CHECK(rroute_setting("junk", NULL, RADIO_ROUTE_USB, true, false, &store, &ignored) == RADIO_ROUTE_AUTO && !store);
    CHECK(rroute_setting(NULL, "usb", RADIO_ROUTE_NONE, true, false, &store, &ignored) == RADIO_ROUTE_USB && !store);   /* the launcher's */
    CHECK(rroute_setting("grove", "usb", RADIO_ROUTE_NONE, true, false, &store, &ignored) == RADIO_ROUTE_GROVE);
}

static void test_upgrade(void)
{
    bool store = false;
    radio_route_t ignored;
    /* nothing saved before: Auto, and nothing written */
    CHECK(rroute_setting(NULL, NULL, RADIO_ROUTE_NONE, true, false, &store, &ignored) == RADIO_ROUTE_AUTO && !store);
    /* a choice under the app's own earlier setting: carried over, ahead of the launcher's */
    static const radio_route_t old[] = {RADIO_ROUTE_USB, RADIO_ROUTE_MBUS, RADIO_ROUTE_GROVE};
    for (int i = 0; i < 3; i++) {
        CHECK(rroute_setting(NULL, "auto", old[i], true, false, &store, &ignored) == old[i] && store);
        /* once: with the new setting there, the old one is not read again */
        CHECK(rroute_setting(radio_route_key(old[i]), NULL, old[i], true, false, &store, &ignored) == old[i] && !store);
    }
    CHECK(rroute_setting(NULL, NULL, 99, true, false, &store, &ignored) == RADIO_ROUTE_AUTO && !store);
}

static void test_last(void)
{
    rroute_in_t in = fresh();
    world_t w;
    unsigned tried;
    in.last = RADIO_ROUTE_MBUS;
    CHECK(look(&in, RADIO_ROUTE_MBUS, &w, &tried) == RADIO_ROUTE_MBUS && w.n == 1);
    /* it no longer answers there: the others follow, each once */
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.n == 3);
    CHECK(w.asked[0] == RADIO_ROUTE_MBUS && w.asked[1] == RADIO_ROUTE_USB && w.asked[2] == RADIO_ROUTE_GROVE);
    CHECK(look(&in, RADIO_ROUTE_USB, &w, &tried) == RADIO_ROUTE_USB && w.n == 2);
    in.last = RADIO_ROUTE_GROVE;
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.n == 1);
    /* the launcher found it on USB-A: that goes first */
    in.flashed_vid = 0x1a86;
    in.flashed_pid = 0x55d3;
    in.flashed_new = true;
    CHECK(look(&in, RADIO_ROUTE_USB, &w, &tried) == RADIO_ROUTE_USB && w.n == 1);
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.asked[1] == RADIO_ROUTE_GROVE);
}

/* The launcher's note puts USB-A first only when it changed since the last start. */
static void test_flashed(void)
{
    rroute_in_t in = fresh();
    in.last = RADIO_ROUTE_MBUS;
    in.flashed_vid = 0x303a;
    in.flashed_pid = 0x1001;
    radio_route_t p[RROUTE_PLACES];
    CHECK(rroute_places(&in, p) == 3 && p[0] == RADIO_ROUTE_MBUS);      /* a C5 on the M-Bus: no USB host */
    world_t w;
    unsigned tried;
    CHECK(look(&in, RADIO_ROUTE_MBUS, &w, &tried) == RADIO_ROUTE_MBUS && w.n == 1);
    in.flashed_new = true;
    CHECK(rroute_places(&in, p) == 3 && p[0] == RADIO_ROUTE_USB && p[1] == RADIO_ROUTE_MBUS);
    /* either way the named adapter leads within the USB-A look */
    static const rroute_adapter_t list[] = {{2, 0x1a86, 0x55d3}, {3, 0x303a, 0x1001}};
    rroute_adapter_t out[2];
    for (int new = 0; new < 2; new++) {
        in.flashed_new = new;
        CHECK(rroute_adapters(&in, list, 2, out) == 2 && out[0].addr == 3);
    }
}

/* Two identical CP210x or CH34x: only the first can be opened. Two CDC-ACM ones: both. */
static void test_identical(void)
{
    static const rroute_adapter_t list[] = {{1, 0x10c4, 0xea60}, {2, 0x10c4, 0xea60}, {3, 0x1a86, 0x7523},
                                            {4, 0x1a86, 0x7523}, {5, 0x303a, 0x1001}, {6, 0x303a, 0x1001},
                                            {7, 0x1a86, 0x55d3}, {8, 0x1a86, 0x55d3}};
    rroute_adapter_t out[8];
    rroute_in_t in = fresh();
    CHECK(rroute_adapters(&in, list, 8, out) == 6 && out[0].addr == 1 && out[1].addr == 3 && out[2].addr == 5 &&
          out[5].addr == 8);
}

/* WCH's USB Ethernet chips (#205): neither Auto nor the USB-A route asks one, however it got on the list, and the C5 behind it is found. */
static void test_network_adapter(void)
{
    static const rroute_adapter_t list[] = {{1, 0x1a86, 0x5397}, {2, 0x1a86, 0x5394}, {3, 0x1a86, 0x55d3}};
    rroute_adapter_t out[8];
    rroute_in_t in = fresh();
    CHECK(rroute_adapters(&in, list, 3, out) == 1 && out[0].addr == 3);
    in.setting = RADIO_ROUTE_USB;
    in.want_vid = in.want_pid = RSHARE_USB_ANY;
    CHECK(rroute_adapters(&in, list, 3, out) == 1 && out[0].addr == 3);
}

static void test_no_usb_no_mbus(void)
{
    rroute_in_t in = fresh();
    in.usb = false;
    in.last = RADIO_ROUTE_USB;
    radio_route_t p[RROUTE_PLACES];
    CHECK(rroute_places(&in, p) == 2 && p[0] == RADIO_ROUTE_MBUS && p[1] == RADIO_ROUTE_GROVE);
    in.mbus = false;
    in.grove_in_auto = false;
    CHECK(rroute_places(&in, p) == 0);
    in.setting = RADIO_ROUTE_MBUS;
    CHECK(rroute_places(&in, p) == 0);
}

static void test_usb_wait(void)
{
    rroute_in_t in = fresh();
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);
    in.last = RADIO_ROUTE_USB;
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);
    in.last = RADIO_ROUTE_MBUS;
    CHECK(rroute_usb_wait_ms(&in) == 0);
    in.last = RADIO_ROUTE_GROVE;
    CHECK(rroute_usb_wait_ms(&in) == 0);
    in.flashed_vid = 0x303a;
    CHECK(rroute_usb_wait_ms(&in) == 0);                       /* seen before: the wire it answered on */
    in.flashed_new = true;
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);
    in.flashed_vid = 0;
    in.setting = RADIO_ROUTE_USB;
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);
}

static void test_adapters(void)
{
    static const rroute_adapter_t list[] = {
        {1, 0x0403, 0x6001},        /* FTDI: no C5 board */
        {2, 0x303a, 0x1001},
        {3, 0x1a86, 0x55d3},
        {4, 0x10c4, 0xea60},
    };
    rroute_adapter_t out[4];
    rroute_in_t in = fresh();
    CHECK(rroute_adapters(&in, list, 4, out) == 3 && out[0].addr == 2 && out[1].addr == 3 && out[2].addr == 4);
    in.flashed_vid = 0x10c4;
    in.flashed_pid = 0xea60;
    CHECK(rroute_adapters(&in, list, 4, out) == 3 && out[0].addr == 4 && out[1].addr == 2 && out[2].addr == 3);
    in.want_vid = 0x1a86;           /* the app's usb_id setting */
    in.want_pid = 0x55d3;
    CHECK(rroute_adapters(&in, list, 4, out) == 3);     /* saved, but the route is Auto: every adapter */
    in.setting = RADIO_ROUTE_USB;
    CHECK(rroute_adapters(&in, list, 4, out) == 1 && out[0].addr == 3);
    CHECK(rroute_adapters(&in, list, 0, out) == 0);
}

static void test_text(void)
{
    uint16_t vid = 7, pid = 7;
    CHECK(rroute_usb_id("303a:1001", &vid, &pid) && vid == 0x303a && pid == 0x1001);
    vid = pid = 7;
    CHECK(!rroute_usb_id("", &vid, &pid) && !rroute_usb_id("303a", &vid, &pid) && !rroute_usb_id("303a:", &vid, &pid));
    CHECK(!rroute_usb_id("303a:1001x", &vid, &pid) && !rroute_usb_id("0:0", &vid, &pid) &&
          !rroute_usb_id("10000:1", &vid, &pid) && !rroute_usb_id(NULL, &vid, &pid));
    CHECK(vid == 7 && pid == 7);
    char t[RADIO_ABSENT_TEXT];
    const unsigned u = RROUTE_BIT(RADIO_ROUTE_USB), m = RROUTE_BIT(RADIO_ROUTE_MBUS), g = RROUTE_BIT(RADIO_ROUTE_GROVE);
    rroute_absent_text(0, t, sizeof(t));
    CHECK(!strcmp(t, "Looking for the C5"));
    rroute_absent_text(m, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on the M-Bus pins"));
    rroute_absent_text(u, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on USB-A"));
    rroute_absent_text(g, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on the Grove port"));
    rroute_absent_text(u | m, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on USB-A or the M-Bus pins"));
    rroute_absent_text(u | m | g, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on USB-A, the M-Bus pins or the Grove port"));
    radio_route_t r = RADIO_ROUTE_AUTO;
    CHECK(radio_route_parse("grove", &r) && r == RADIO_ROUTE_GROVE && !radio_route_parse("Grove", &r));
    CHECK(!strcmp(radio_route_key(RADIO_ROUTE_MBUS), "mbus") && !strcmp(radio_route_name(RADIO_ROUTE_USB), "USB-A"));
}

/* A launcher's "grove" or "mbus" must not drive pins the app uses for something else. */
static void test_shared_pins(void)
{
    bool store;
    radio_route_t ig;
    CHECK(rroute_setting(NULL, "grove", RADIO_ROUTE_NONE, false, false, &store, &ig) == RADIO_ROUTE_AUTO);
    CHECK(ig == RADIO_ROUTE_GROVE && !store);
    CHECK(rroute_setting(NULL, "grove", RADIO_ROUTE_NONE, true, false, &store, &ig) == RADIO_ROUTE_GROVE);
    CHECK(ig == RADIO_ROUTE_AUTO);
    CHECK(rroute_setting(NULL, "mbus", RADIO_ROUTE_NONE, false, true, &store, &ig) == RADIO_ROUTE_AUTO);
    CHECK(ig == RADIO_ROUTE_MBUS);
    /* chosen in the app itself: followed */
    CHECK(rroute_setting("grove", "grove", RADIO_ROUTE_NONE, false, false, &store, &ig) == RADIO_ROUTE_GROVE);
    CHECK(ig == RADIO_ROUTE_AUTO);

    rroute_in_t in = fresh();
    in.grove_in_auto = false;
    in.no_mbus = true;
    in.last = RADIO_ROUTE_MBUS;
    radio_route_t p[RROUTE_PLACES];
    CHECK(rroute_places(&in, p) == 1 && p[0] == RADIO_ROUTE_USB);
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);      /* nothing to try before USB-A */
    in.setting = RADIO_ROUTE_MBUS;
    CHECK(rroute_places(&in, p) == 1 && p[0] == RADIO_ROUTE_MBUS);
}

/* ------------------------------------------------------------ silent adapters */

/* Looks every 2 s from `from` to `to`; returns how often `a` was asked. */
static int asked(rroute_quiet_t *q, const rroute_in_t *in, const rroute_adapter_t *a, uint32_t from, uint32_t to)
{
    int n = 0;
    for (uint32_t t = from; t < to; t += 2000) {
        rroute_present(q, a, 1);
        if (rroute_due(q, in, a, t)) {
            rroute_silent(q, a, t);
            n++;
        }
    }
    return n;
}

static void test_quiet(void)
{
    rroute_quiet_t q = {0};
    rroute_in_t in = fresh();
    rroute_adapter_t a = {5, 0x1a86, 0x55d3};
    CHECK(asked(&q, &in, &a, 0, 2000 * RROUTE_QUIET_AFTER) == RROUTE_QUIET_AFTER);
    /* an hour more: every 30 s, not every 2 s */
    CHECK(asked(&q, &in, &a, 20000, 20000 + 3600 * 1000) == 120);
    /* replugged: a new address, and the old one is forgotten */
    a.addr = 6;
    CHECK(asked(&q, &in, &a, 4000000, 4000000 + 20000) == 10);
    /* the user picked a route */
    memset(&q, 0, sizeof(q));
    CHECK(rroute_due(&q, &in, &a, 4020000));
    /* the one the launcher named keeps the normal pace */
    in.flashed_vid = 0x1a86;
    in.flashed_pid = 0x55d3;
    CHECK(asked(&q, &in, &a, 0, 100000) == 50);
    /* one that answered starts afresh */
    in.flashed_vid = 0;
    rroute_heard(&q, &a);
    CHECK(asked(&q, &in, &a, 200000, 220000) == 10);
    /* more adapters than are remembered: the extra ones are simply asked */
    memset(&q, 0, sizeof(q));
    for (int i = 1; i <= RROUTE_ADAPTERS + 1; i++) {
        rroute_adapter_t x = {(uint8_t)i, 0x10c4, 0xea60};
        for (int k = 0; k < RROUTE_QUIET_AFTER; k++) {
            rroute_silent(&q, &x, 1000);
        }
        CHECK(rroute_due(&q, &in, &x, 2000) == (i > RROUTE_ADAPTERS));
    }
}

/* ------------------------------------------------------------ hellos after a port is opened */

/*
 * A C5 on its own USB port, as the Tab5 sees it. Each open starts the host's data toggles at
 * DATA0; the C5 keeps its own. A packet with the wrong toggle is acknowledged (so the sender
 * flips) and dropped. The protocol code is the real one (srp.c, srp_client.c).
 */
typedef struct {
    int host_out, host_in;          /* the host's toggles: 0 after an open */
    int dev_out, dev_in;            /* the C5's */
    uint32_t now, ready_at;         /* the C5 answers from ready_at */
    uint8_t reply[128];
    size_t reply_len;
    bool saw_etx;
    srp_parser_t rx;
    srp_client_t *client;
} c5_t;

static void c5_on_frame(void *ctx, const srp_frame_t *f)
{
    c5_t *d = ctx;
    uint8_t hello[SRP_HELLO_LEN] = {0};
    d->reply_len = srp_encode(d->reply, sizeof(d->reply), SRP_F_REPLY, f->type, f->seq, hello, sizeof(hello));
}

static int c5_write(void *ctx, const uint8_t *data, size_t len)
{
    c5_t *d = ctx;
    d->saw_etx |= memchr(data, 0x03, len) != NULL;
    bool match = d->host_out == d->dev_out;
    d->host_out ^= 1;
    if (match) {
        d->dev_out ^= 1;
        if (d->now >= d->ready_at) {
            srp_parser_feed(&d->rx, data, len, c5_on_frame, d);
        }
    }
    return (int)len;
}

static int c5_read(void *ctx, uint8_t *buf, size_t cap, uint32_t timeout_ms)
{
    c5_t *d = ctx;
    if (d->reply_len && d->reply_len <= cap) {
        size_t n = d->reply_len;
        d->reply_len = 0;
        bool match = d->dev_in == d->host_in;
        d->dev_in ^= 1;
        if (match) {
            d->host_in ^= 1;
            memcpy(buf, d->reply, n);
            return (int)n;
        }
    }
    d->now += timeout_ms;
    return 0;
}

static uint32_t c5_now(void *ctx)
{
    return ((c5_t *)ctx)->now;
}

static void c5_sleep(void *ctx, uint32_t ms)
{
    ((c5_t *)ctx)->now += ms;
}

/* One look: open the port, say hello, close. */
static bool c5_look(c5_t *d, int hellos)
{
    d->host_out = d->host_in = 0;
    d->reply_len = 0;
    srp_hello_t h;
    return rroute_hello(d->client, &h, RROUTE_HELLO_MS, hellos) == SRP_OK;
}

static void test_hellos(void)
{
    static srp_client_t cl;
    static c5_t d;
    const srp_io_t io = {.write = c5_write, .read = c5_read, .now_ms = c5_now, .sleep_ms = c5_sleep, .ctx = &d};
    for (int state = 0; state < 4; state++) {
        /* ready: found by the first look */
        d = (c5_t){.dev_out = state & 1, .dev_in = state >> 1, .client = &cl};
        srp_parser_init(&d.rx);
        srp_client_init(&cl, &io, SRP_BOOT_BAUD, false);
        CHECK(c5_look(&d, RROUTE_HELLOS));
        CHECK(c5_look(&d, RROUTE_HELLOS));      /* and again, whatever the first left behind */
        /* still starting: 300 ms after the port opens, or 1.8 s after power; a look every 2 s */
        static const uint32_t ready[] = {300, 1800};
        for (int r = 0; r < 2; r++) {
            d = (c5_t){.dev_out = state & 1, .dev_in = state >> 1, .client = &cl, .ready_at = ready[r]};
            srp_parser_init(&d.rx);
            bool found = false;
            for (int look = 0; look < 3 && !found; look++) {
                found = c5_look(&d, RROUTE_HELLOS);
                d.now += 2000;
            }
            CHECK(found);
        }
    }
    /* one hello per open never gets through from a wrong toggle: why there are three */
    d = (c5_t){.dev_out = 1, .client = &cl};
    srp_parser_init(&d.rx);
    bool found = false;
    for (int look = 0; look < 1000; look++) {
        found |= c5_look(&d, 1);
    }
    CHECK(!found);
    /* no hello ever holds 0x03 (it stops a MicroPython program), all round the sequence numbers */
    d = (c5_t){.client = &cl, .ready_at = UINT32_MAX};
    for (int i = 0; i < 600; i++) {
        c5_look(&d, 1);
    }
    CHECK(!d.saw_etx);
}

int main(void)
{
    test_answers();
    test_grove_not_allowed();
    test_user_choice();
    test_upgrade();
    test_last();
    test_no_usb_no_mbus();
    test_usb_wait();
    test_adapters();
    test_text();
    test_shared_pins();
    test_quiet();
    test_hellos();
    test_flashed();
    test_identical();
    test_network_adapter();
    return DONE();
}
