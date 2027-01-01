/*
 * Which radio carries the saved Wi-Fi network when the app has two: the Tab5's ESP32-C6 and a
 * second Wi-Fi radio registered as an extra interface with join() and leave() (the ESP32-C5's
 * bridge, sapp_radio). sapp_net.h, "Two Wi-Fi radios", describes the behaviour for apps.
 *
 * Plain C with no ESP-IDF calls, so tests/host/test_net_pick.c can drive it. net.c owns one np_t,
 * touches it only on the default event task, feeds it what the radios report, and carries out
 * the actions each call returns (a bit set: the leaves first, then the joins).
 *
 * The policy, for the pick "auto" with both radios usable:
 *   - A network that last came up on the C6 (or one never seen) starts on the C6 alone. The other
 *     radio joins too when the C6 reports the network missing or gives up, or after
 *     NP_C6_ALONE_MS without an address.
 *   - A network that last came up on the other radio, and a new network (net_connect), start on
 *     both at once; the C6 is preferred if it gets an address within NP_SETTLE_MS.
 *   - The first radio with an address carries the traffic; the other one leaves. A radio that
 *     carries is never dropped for the other one, so open connections live as long as their radio.
 *   - When the carrier loses the network for NP_DOWN_GRACE_MS (at once when the C6 reports it
 *     missing), the other radio joins as well, and again the first with an address carries.
 * The pick "c6" uses only the C6, the pick "x" only the other radio. Without a second radio, or
 * when it is pinned but not registered, everything goes to the C6 as before.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { NP_NONE = 0, NP_C6, NP_X } np_radio_t;
typedef enum { NP_AUTO = 0, NP_PIN_C6, NP_PIN_X } np_pick_t;

enum {
    NP_C6_LEAVE = 0x01,
    NP_X_LEAVE = 0x02,
    NP_C6_JOIN = 0x04,
    NP_X_JOIN = 0x08,
    NP_CARRIER = 0x10,  /* np.carrier changed */
    NP_LEARN = 0x20,    /* ... in auto, to a radio that np.learned did not name: np.learned now does;
                         * store it for this network */
};

#define NP_C6_ALONE_MS 15000
#define NP_SETTLE_MS 20000
#define NP_DOWN_GRACE_MS 5000
#define NP_SEARCH_MS 40000       /* both radios had their time: np_search_due() */
#define NP_SEARCH_ALONE_MS 20000 /* ... the C6 alone: on a network that gives no address it never gives up */

typedef struct {
    /* Inputs: net.c sets these, then calls np_replan() (or np_start()). */
    np_pick_t pick;
    np_radio_t learned;     /* the radio that last carried this network; NP_NONE: not known */
    bool c6_ok;             /* the C6 is up (its link to the P4 works) */
    bool x_ok;              /* a second radio is registered */

    /* State. c6_on, c6_up, x_on and x_up mirror the radios; the rest is np's own. */
    bool want;              /* a network is wanted */
    bool race;              /* this round started both radios at once */
    bool c6_on, x_on;       /* asked to join and not asked to leave since */
    bool c6_up, x_up;       /* has an address */
    bool c6_lost;           /* the C6 found no network or gave up, since it last had an address */
    bool c6_gave_up;        /* ... and it gave up (used up its retries): only then is it hopeless */
    bool down;              /* the carrier has lost its address ... */
    int64_t t_down;         /* ... at this time (ms) */
    int64_t t_start;        /* when this round started (ms) */
    np_radio_t carrier;     /* the radio picked to carry the traffic; may be down (np.down) */
} np_t;

void np_init(np_t *p);

/* A network is wanted from now: connect, rejoin after Ethernet went away, or adopt a C6 that is
 * already joining or joined (set c6_on / c6_up first). fresh: a network not seen before, which
 * starts on both radios in auto. */
unsigned np_start(np_t *p, int64_t now, bool fresh);
/* No network wanted (forgotten, or Wi-Fi parked for Ethernet): both radios leave. */
unsigned np_stop(np_t *p);

unsigned np_c6_up(np_t *p, int64_t now, bool up);   /* the C6 got (true) or lost (false) its address */
/* The C6 found no such network (gave_up false: it keeps trying), or gave up (true). Either brings
 * in the other radio in auto; only giving up makes np hopeless. */
unsigned np_c6_lost(np_t *p, int64_t now, bool gave_up);
unsigned np_x_up(np_t *p, int64_t now, bool up);    /* the other radio got or lost its address */

/* Timers, and after pick, learned, c6_ok or x_ok changed. */
unsigned np_replan(np_t *p, int64_t now);

/* The radio carrying the network now (it has an address), else NP_NONE. */
np_radio_t np_active(const np_t *p);
/* A network is wanted but nothing will bring it: the radios np wants have given up (only the C6
 * can: np_c6_lost(gave_up)), or np wants none (the C6 pinned and down). */
bool np_hopeless(const np_t *p);
/* Time to look for another saved network: nothing has carried this one for down_ms, and neither radio is likely to. x_usable:
 * the second radio can join at all now; a C5 that is registered but not plugged in counts as trying (x_on) for ever. */
/* Wanted and not up, but a radio may still get there: it waits for an address, or has not had its time. */
bool np_slow(const np_t *p, bool x_usable);
/* Whether to look for another network now: when it is due, and NP_SEARCH_AGAIN_MS after the last search has ended. Asked every
 * second, also while one runs (`searching`): counted from its start, a long one would be followed by the next at once, and a
 * slow network would not get its time in between. *next starts at 0. */
#define NP_SEARCH_AGAIN_MS 30000
bool np_search_now(int64_t *next, int64_t now_ms, bool searching, bool due);
bool np_search_due(const np_t *p, bool x_usable, int64_t down_ms);

#ifdef __cplusplus
}
#endif
