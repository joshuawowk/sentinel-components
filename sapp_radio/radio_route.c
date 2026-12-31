/* The choice of the route to the C5 (radio_route.h). Plain C. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "radio_route.h"
#include "radio_share.h"

#define ROUTES 4

static const char *const KEYS[ROUTES] = {"auto", "usb", "mbus", "grove"};

const char *radio_route_key(radio_route_t r)
{
    return (unsigned)r < ROUTES ? KEYS[r] : KEYS[0];
}

bool radio_route_parse(const char *s, radio_route_t *out)
{
    for (int i = 0; s && i < ROUTES; i++) {
        if (!strcmp(s, KEYS[i])) {
            *out = (radio_route_t)i;
            return true;
        }
    }
    return false;
}

const char *radio_route_name(radio_route_t r)
{
    static const char *const NAMES[ROUTES] = {"Auto", "USB-A", "M-Bus", "Grove"};
    return (unsigned)r < ROUTES ? NAMES[r] : NAMES[0];
}

radio_route_t rroute_setting(const char *own, const char *shared, int old, bool grove, bool no_mbus, bool *store,
                             radio_route_t *ignored)
{
    radio_route_t r = RADIO_ROUTE_AUTO;
    *store = false;
    *ignored = RADIO_ROUTE_AUTO;
    if (own) {
        radio_route_parse(own, &r);     /* a value that is no route: Auto */
    } else if (old >= 0 && old < ROUTES) {
        r = (radio_route_t)old;
        *store = true;
    } else {
        radio_route_parse(shared, &r);
        if ((r == RADIO_ROUTE_GROVE && !grove) || (r == RADIO_ROUTE_MBUS && no_mbus)) {
            *ignored = r;
            r = RADIO_ROUTE_AUTO;
        }
    }
    return r;
}

static void add_place(const rroute_in_t *in, radio_route_t p, radio_route_t *out, int *n)
{
    bool can = p == RADIO_ROUTE_USB ? in->usb :
               p == RADIO_ROUTE_MBUS ? in->mbus && (!in->no_mbus || in->setting == RADIO_ROUTE_MBUS) :
               p == RADIO_ROUTE_GROVE ? in->grove_in_auto || in->setting == RADIO_ROUTE_GROVE : false;
    for (int i = 0; i < *n; i++) {
        can = can && out[i] != p;
    }
    if (can && *n < RROUTE_PLACES) {
        out[(*n)++] = p;
    }
}

int rroute_places(const rroute_in_t *in, radio_route_t out[RROUTE_PLACES])
{
    int n = 0;
    if (in->setting != RADIO_ROUTE_AUTO) {
        add_place(in, in->setting, out, &n);
        return n;
    }
    if (in->flashed_vid && in->flashed_new) {
        add_place(in, RADIO_ROUTE_USB, out, &n);
    }
    add_place(in, in->last, out, &n);
    add_place(in, RADIO_ROUTE_USB, out, &n);
    add_place(in, RADIO_ROUTE_MBUS, out, &n);
    add_place(in, RADIO_ROUTE_GROVE, out, &n);
    return n;
}

radio_route_t rroute_search(const rroute_in_t *in, rroute_try_fn try_place, void *ctx, unsigned *tried)
{
    radio_route_t places[RROUTE_PLACES];
    int n = rroute_places(in, places);
    *tried = 0;
    for (int i = 0; i < n; i++) {
        *tried |= RROUTE_BIT(places[i]);
        if (try_place(ctx, places[i])) {
            return places[i];
        }
    }
    return RADIO_ROUTE_AUTO;
}

uint32_t rroute_usb_wait_ms(const rroute_in_t *in)
{
    radio_route_t p[RROUTE_PLACES];
    if (in->setting == RADIO_ROUTE_AUTO && rroute_places(in, p) > 0 && p[0] != RADIO_ROUTE_USB) {
        return 0;                   /* Auto starts on the wire where it last answered */
    }
    return RROUTE_USB_WAIT_MS;
}

static bool by_pid(uint16_t vid, uint16_t pid)
{
    return (vid == 0x10c4 && (pid == 0xea60 || pid == 0xea70 || pid == 0xea71)) ||
           (vid == 0x1a86 && (pid == 0x7522 || pid == 0x7523 || pid == 0x5523));
}

int rroute_adapters(const rroute_in_t *in, const rroute_adapter_t *list, int n, rroute_adapter_t *out)
{
    int m = 0;
    /* The id narrows the USB-A route; a saved one must not hide the C5 from Auto. */
    const bool narrowed = in->setting == RADIO_ROUTE_USB;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            /* One of each CP210x or CH34x: their drivers open the first with the product ID. */
            bool again = false;
            for (int k = 0; k < i; k++) {
                again |= by_pid(list[i].vid, list[i].pid) && list[k].vid == list[i].vid && list[k].pid == list[i].pid;
            }
            bool flashed = in->flashed_vid && list[i].vid == in->flashed_vid && list[i].pid == in->flashed_pid;
            if (!again && flashed == (pass == 0) && rshare_usb_match(narrowed ? in->want_vid : RSHARE_USB_ANY,
                                                                    narrowed ? in->want_pid : RSHARE_USB_ANY, list[i].vid,
                                                                    list[i].pid)) {
                out[m++] = list[i];
            }
        }
    }
    return m;
}

static int find(const rroute_quiet_t *q, uint8_t addr)
{
    for (int i = 0; i < RROUTE_ADAPTERS; i++) {
        if (q->e[i].addr == addr) {
            return i;
        }
    }
    return -1;
}

void rroute_present(rroute_quiet_t *q, const rroute_adapter_t *list, int n)
{
    for (int i = 0; i < RROUTE_ADAPTERS; i++) {
        bool there = false;
        for (int k = 0; k < n; k++) {
            there |= list[k].addr == q->e[i].addr;
        }
        if (!there) {
            memset(&q->e[i], 0, sizeof(q->e[i]));
        }
    }
}

bool rroute_due(const rroute_quiet_t *q, const rroute_in_t *in, const rroute_adapter_t *a, uint32_t now_ms)
{
    if (in->flashed_vid && a->vid == in->flashed_vid && a->pid == in->flashed_pid) {
        return true;
    }
    int i = find(q, a->addr);
    return i < 0 || q->e[i].silent < RROUTE_QUIET_AFTER || now_ms - q->e[i].asked_ms >= RROUTE_QUIET_MS;
}

void rroute_silent(rroute_quiet_t *q, const rroute_adapter_t *a, uint32_t now_ms)
{
    int i = find(q, a->addr);
    if (i < 0) {
        i = find(q, 0);
        if (i < 0) {
            return;                 /* more adapters than remembered: asked at every look */
        }
        q->e[i].addr = a->addr;
        q->e[i].silent = 0;
    }
    if (q->e[i].silent < RROUTE_QUIET_AFTER) {
        q->e[i].silent++;
    }
    q->e[i].asked_ms = now_ms;
}

void rroute_heard(rroute_quiet_t *q, const rroute_adapter_t *a)
{
    int i = find(q, a->addr);
    if (i >= 0) {
        memset(&q->e[i], 0, sizeof(q->e[i]));
    }
}

/* Whether the hello sent with this sequence number holds a 0x03 byte. */
static bool holds_etx(uint8_t seq)
{
    const uint8_t req[2] = {SRP_PROTO_MAJOR, SRP_PROTO_MINOR};
    uint8_t f[SRP_OVERHEAD + sizeof(req)];
    size_t n = srp_encode(f, sizeof(f), 0, SRP_T_HELLO, seq, req, sizeof(req));
    return memchr(f, 0x03, n) != NULL;
}

int rroute_hello(srp_client_t *c, srp_hello_t *out, uint32_t timeout_ms, int tries)
{
    int rc = SRP_E_TIMEOUT;
    for (int i = 0; i < tries && rc != SRP_OK; i++) {
        uint8_t seq = (uint8_t)(c->seq + 1);
        for (int k = 0; k < 255 && holds_etx(seq); k++) {
            seq++;
        }
        c->seq = (uint8_t)(seq - 1);    /* srp_call() counts up before it sends */
        rc = srp_hello(c, out, timeout_ms);
    }
    return rc;
}

bool rroute_usb_id(const char *s, uint16_t *vid, uint16_t *pid)
{
    char *end;
    if (!s) {
        return false;
    }
    unsigned long v = strtoul(s, &end, 16);
    if (end == s || *end != ':' || v == 0 || v > 0xffff) {
        return false;
    }
    const char *q = end + 1;
    unsigned long p = strtoul(q, &end, 16);
    if (end == q || *end || p == 0 || p > 0xffff) {
        return false;
    }
    *vid = (uint16_t)v;
    *pid = (uint16_t)p;
    return true;
}

void rroute_absent_text(unsigned tried, char *out, size_t n)
{
    static const radio_route_t ORDER[RROUTE_PLACES] = {RADIO_ROUTE_USB, RADIO_ROUTE_MBUS, RADIO_ROUTE_GROVE};
    static const char *const WHERE[RROUTE_PLACES] = {"USB-A", "the M-Bus pins", "the Grove port"};
    const char *names[RROUTE_PLACES];
    int m = 0;
    for (int i = 0; i < RROUTE_PLACES; i++) {
        if (tried & RROUTE_BIT(ORDER[i])) {
            names[m++] = WHERE[i];
        }
    }
    if (m == 0) {
        snprintf(out, n, "Looking for the C5");
    } else if (m == 1) {
        snprintf(out, n, "No C5 on %s", names[0]);
    } else if (m == 2) {
        snprintf(out, n, "No C5 on %s or %s", names[0], names[1]);
    } else {
        snprintf(out, n, "No C5 on %s, %s or %s", names[0], names[1], names[2]);
    }
}
