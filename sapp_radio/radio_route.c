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

radio_route_t rroute_setting(const char *own, const char *shared, int old, bool *store)
{
    radio_route_t r = RADIO_ROUTE_AUTO;
    *store = false;
    if (own) {
        radio_route_parse(own, &r);     /* a value that is no route: Auto */
    } else if (old >= 0 && old < ROUTES) {
        r = (radio_route_t)old;
        *store = true;
    } else {
        radio_route_parse(shared, &r);
    }
    return r;
}

static void add_place(const rroute_in_t *in, radio_route_t p, radio_route_t *out, int *n)
{
    bool can = p == RADIO_ROUTE_USB ? in->usb :
               p == RADIO_ROUTE_MBUS ? in->mbus :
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
    if (in->flashed_vid) {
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
    if (in->setting == RADIO_ROUTE_AUTO && !in->flashed_vid &&
        (in->last == RADIO_ROUTE_MBUS || in->last == RADIO_ROUTE_GROVE)) {
        return 0;
    }
    return RROUTE_USB_WAIT_MS;
}

int rroute_adapters(const rroute_in_t *in, const rroute_adapter_t *list, int n, rroute_adapter_t *out)
{
    int m = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            bool flashed = in->flashed_vid && list[i].vid == in->flashed_vid && list[i].pid == in->flashed_pid;
            if (flashed == (pass == 0) && rshare_usb_match(in->want_vid, in->want_pid, list[i].vid, list[i].pid)) {
                out[m++] = list[i];
            }
        }
    }
    return m;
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
