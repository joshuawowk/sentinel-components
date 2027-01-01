/* Which radio carries the saved Wi-Fi network (net_pick.h). */
#include <string.h>
#include "net_pick.h"

void np_init(np_t *p)
{
    memset(p, 0, sizeof(*p));
}

/* The carrier, when it has an address. */
np_radio_t np_active(const np_t *p)
{
    if (p->carrier == NP_C6 && p->c6_up) {
        return NP_C6;
    }
    if (p->carrier == NP_X && p->x_up) {
        return NP_X;
    }
    return NP_NONE;
}

/* Auto with both radios usable: the C6 may still take over from the other radio. */
static bool settling(const np_t *p, int64_t now)
{
    return p->race && now - p->t_start < NP_SETTLE_MS;
}

static bool both(const np_t *p)
{
    return p->pick == NP_AUTO && p->x_ok && p->c6_ok;
}

/* Which radios should be on the network now. */
static void desire(const np_t *p, int64_t now, bool *c6, bool *x)
{
    *c6 = false;
    *x = false;
    if (!p->want) {
        return;
    }
    if (p->pick == NP_PIN_C6 || !p->x_ok) {
        *c6 = p->c6_ok;
        return;
    }
    if (p->pick == NP_PIN_X || !p->c6_ok) {
        *x = true;
        return;
    }
    switch (np_active(p)) {
    case NP_C6:
        *c6 = true;
        return;
    case NP_X:
        *x = true;
        *c6 = p->c6_on && settling(p, now);     /* the C6 may still win the race */
        return;
    default:
        break;
    }
    bool grace_over = p->down && now - p->t_down >= NP_DOWN_GRACE_MS;
    if (p->carrier == NP_X) {
        /* the other radio lost the network: it keeps trying, and the C6 joins after the grace */
        *x = true;
        *c6 = p->c6_on || grace_over;
    } else {
        /* connecting, or the C6 lost the network: it keeps trying; the other radio joins when the
         * C6 has no luck, and stays until one of them has an address */
        *c6 = true;
        if (p->carrier == NP_NONE) {
            *x = p->x_on || p->race || p->c6_lost || now - p->t_start >= NP_C6_ALONE_MS;
        } else {
            *x = p->x_on || p->c6_lost || grace_over;
        }
    }
}

static unsigned plan(np_t *p, int64_t now)
{
    bool c6, x;
    desire(p, now, &c6, &x);
    unsigned a = 0;
    if (p->c6_on && !c6) {
        a |= NP_C6_LEAVE;
        p->c6_on = false;
        p->c6_up = false;
    }
    if (p->x_on && !x) {
        a |= NP_X_LEAVE;
        p->x_on = false;
        p->x_up = false;
    }
    if (!p->c6_on && c6) {
        a |= NP_C6_JOIN;
        p->c6_on = true;
        p->c6_lost = false;
        p->c6_gave_up = false;
    }
    if (!p->x_on && x) {
        a |= NP_X_JOIN;
        p->x_on = true;
    }
    /* A carrier that was told to leave carries nothing. */
    if ((p->carrier == NP_C6 && !p->c6_on) || (p->carrier == NP_X && !p->x_on)) {
        p->carrier = NP_NONE;
        p->down = false;
        a |= NP_CARRIER;
    }
    return a;
}

static unsigned set_carrier(np_t *p, np_radio_t r)
{
    if (p->carrier == r) {
        p->down = false;
        return 0;
    }
    p->carrier = r;
    p->down = false;
    if (p->pick == NP_AUTO && p->learned != r) {
        p->learned = r;
        return NP_CARRIER | NP_LEARN;
    }
    return NP_CARRIER;
}

unsigned np_start(np_t *p, int64_t now, bool fresh)
{
    p->want = true;
    p->t_start = now;
    p->race = both(p) && (fresh || p->learned == NP_X);
    p->c6_lost = false;
    p->c6_gave_up = false;
    p->down = false;
    p->carrier = NP_NONE;
    unsigned a = NP_CARRIER;
    /* Adopt a radio that already has the network. */
    if (p->c6_up && p->c6_on) {
        a |= set_carrier(p, NP_C6);
    } else if (p->x_up && p->x_on) {
        a |= set_carrier(p, NP_X);
    }
    return a | plan(p, now);
}

unsigned np_stop(np_t *p)
{
    p->want = false;
    p->race = false;
    p->down = false;
    unsigned a = plan(p, 0);
    if (p->carrier != NP_NONE) {
        p->carrier = NP_NONE;
        a |= NP_CARRIER;
    }
    return a;
}

unsigned np_c6_up(np_t *p, int64_t now, bool up)
{
    if (!p->c6_on) {
        p->c6_up = false;           /* an address np did not ask for (a leave on its way) */
        return 0;
    }
    unsigned a = 0;
    p->c6_up = up;
    if (up) {
        p->c6_lost = false;
        p->c6_gave_up = false;
        /* The C6 carries unless the other radio does and the race is over. */
        if (p->carrier != NP_C6 && (np_active(p) != NP_X || settling(p, now))) {
            a |= set_carrier(p, NP_C6);
        } else if (p->carrier == NP_C6) {
            p->down = false;
        }
    } else if (p->carrier == NP_C6 && !p->down) {
        p->down = true;
        p->t_down = now;
    }
    return a | plan(p, now);
}

unsigned np_c6_lost(np_t *p, int64_t now, bool gave_up)
{
    if (!p->c6_on || p->c6_up) {
        return 0;
    }
    p->c6_lost = true;
    p->c6_gave_up |= gave_up;
    if (p->carrier == NP_C6 && !p->down) {
        p->down = true;
        p->t_down = now;
    }
    return plan(p, now);
}

unsigned np_x_up(np_t *p, int64_t now, bool up)
{
    if (!p->x_on) {
        p->x_up = false;
        return 0;
    }
    unsigned a = 0;
    p->x_up = up;
    if (up) {
        if (p->carrier != NP_X && np_active(p) != NP_C6) {
            a |= set_carrier(p, NP_X);
        } else if (p->carrier == NP_X) {
            p->down = false;
        }
    } else if (p->carrier == NP_X && !p->down) {
        p->down = true;
        p->t_down = now;
    }
    return a | plan(p, now);
}

unsigned np_replan(np_t *p, int64_t now)
{
    return plan(p, now);
}

bool np_slow(const np_t *p, bool x_usable)
{
    bool c6_out = p->c6_gave_up || !p->c6_on;
    return p->want && np_active(p) == NP_NONE && !np_hopeless(p) && !(c6_out && !x_usable);
}

bool np_search_due(const np_t *p, bool x_usable, int64_t down_ms)
{
    if (!p->want || np_active(p) != NP_NONE) {
        return false;
    }
    return !np_slow(p, x_usable) || down_ms >= (x_usable ? NP_SEARCH_MS : NP_SEARCH_ALONE_MS);
}

bool np_search_now(int64_t *next, int64_t now_ms, bool searching, bool due)
{
    if (searching) {
        *next = now_ms + NP_SEARCH_AGAIN_MS;
        return false;
    }
    return due && now_ms >= *next;
}

bool np_hopeless(const np_t *p)
{
    return p->want && np_active(p) == NP_NONE && !p->x_on && (p->c6_gave_up || !p->c6_on);
}
