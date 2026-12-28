/*
 * The choice of the route to the C5 (sapp_radio.h, "The route"): which setting is in force, which
 * places to try in which order, and what to say when none answered. Plain C with no ESP-IDF calls,
 * so tests/host/test_radio_route.c can check it. radio.c does the trying.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sapp_radio_route.h"
#include "srp_client.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RROUTE_PLACES      3        /* USB-A, M-Bus, Grove */
#define RROUTE_BIT(r)      (1u << (r))
#define RROUTE_USB_WAIT_MS 3000u    /* a USB-A adapter enumerates a while after USB-A is powered */
#define RROUTE_SETTLE_MS   400u     /* after the first adapter: a second one may follow */
#define RROUTE_HELLOS      3        /* per open of a USB-A port: see rroute_hello() */
#define RROUTE_HELLO_MS    300u
#define RROUTE_ADAPTERS    8        /* USB-A adapters remembered; sapp_usbserial lists 6 */
#define RROUTE_QUIET_AFTER 10       /* looks an adapter stays silent before it is asked less often */
#define RROUTE_QUIET_MS    30000u

/* The setting in force. own: the app's stored RADIO_SET_ROUTE, or NULL; shared: the launcher's, or
 * NULL; old: the route the app saved under its own earlier setting (a radio_route_t), or
 * RADIO_ROUTE_NONE. *store: the result is to be saved as the app's own (the earlier choice is
 * carried over, once: afterwards `own` is there). A shared M-Bus or Grove is not followed by an app
 * that uses those pins for something else (no_mbus, no grove): Auto, and *ignored names it
 * (RADIO_ROUTE_AUTO: nothing was ignored). */
radio_route_t rroute_setting(const char *own, const char *shared, int old, bool grove, bool no_mbus, bool *store,
                             radio_route_t *ignored);

typedef struct {
    radio_route_t setting;
    radio_route_t last;             /* where the C5 last answered; RADIO_ROUTE_AUTO: nowhere yet */
    bool usb;                       /* the USB host runs */
    bool mbus;                      /* the M-Bus pins are set */
    bool no_mbus;                   /* the app uses them for something else: not part of Auto */
    bool grove_in_auto;             /* the app has no other use for the Grove port */
    uint16_t want_vid, want_pid;    /* USB-A: which adapters may hold the C5 (RADIO_USB_ANY) */
    uint16_t flashed_vid, flashed_pid;  /* RADIO_SET_FLASHED; 0: not known */
    bool flashed_new;               /* it changed since the app's last start: USB-A goes first */
} rroute_in_t;

/* The places to try, in order; returns how many. A chosen route: that one. Auto: USB-A when the
 * launcher found the C5 there, else the last that answered; then USB-A, M-Bus, Grove. */
int rroute_places(const rroute_in_t *in, radio_route_t out[RROUTE_PLACES]);

/* Tries each place in turn until try_place() says the C5 answered there, and returns that place;
 * RADIO_ROUTE_AUTO when none answered. *tried: RROUTE_BIT() of every place asked. */
typedef bool (*rroute_try_fn)(void *ctx, radio_route_t place);
radio_route_t rroute_search(const rroute_in_t *in, rroute_try_fn try_place, void *ctx, unsigned *tried);

/* How long after the link's start the search waits for an adapter to show up on USB-A before it
 * goes on: not at all when the C5 last answered on the wiring and the launcher named no adapter. */
uint32_t rroute_usb_wait_ms(const rroute_in_t *in);

typedef struct {
    uint8_t addr;                   /* USB device address */
    uint16_t vid, pid;
} rroute_adapter_t;

/* The adapters in list[0..n) that may hold the C5, the launcher's first; out holds n. */
int rroute_adapters(const rroute_in_t *in, const rroute_adapter_t *list, int n, rroute_adapter_t *out);

/* Which silent adapters are asked less often. A replugged adapter has a new USB address, so it
 * starts afresh; so does everything after a memset (the user picked a route). */
typedef struct {
    struct {
        uint8_t addr;               /* 0: free */
        uint8_t silent;             /* looks without an answer, up to RROUTE_QUIET_AFTER */
        uint32_t asked_ms;
    } e[RROUTE_ADAPTERS];
} rroute_quiet_t;

/* Forgets the adapters that are not in list[0..n) any more. Call once per look. */
void rroute_present(rroute_quiet_t *q, const rroute_adapter_t *list, int n);
/* Whether to ask this adapter now: always while it has been silent for fewer than
 * RROUTE_QUIET_AFTER looks, then every RROUTE_QUIET_MS. The launcher's (flashed) always. */
bool rroute_due(const rroute_quiet_t *q, const rroute_in_t *in, const rroute_adapter_t *a, uint32_t now_ms);
void rroute_silent(rroute_quiet_t *q, const rroute_adapter_t *a, uint32_t now_ms);
void rroute_heard(rroute_quiet_t *q, const rroute_adapter_t *a);

/* Up to `tries` hellos, timeout_ms each, at the client's rate. Three are needed on a USB port that
 * was just opened: the host starts its data toggles at DATA0 and the device keeps its own, so the
 * device may drop the first hello as a repeat, and the host may drop the first reply. The sequence
 * numbers are chosen so that no hello holds the byte 0x03, which stops a MicroPython program.
 * Returns as srp_hello(). */
int rroute_hello(srp_client_t *c, srp_hello_t *out, uint32_t timeout_ms, int tries);

/* "303a:1001". False, and the values untouched, when s is not that. */
bool rroute_usb_id(const char *s, uint16_t *vid, uint16_t *pid);

/* "No C5 on the M-Bus pins", "No C5 on USB-A or the M-Bus pins", ... for the places in `tried`;
 * "Looking for the C5" while tried is 0. */
void rroute_absent_text(unsigned tried, char *out, size_t n);

#ifdef __cplusplus
}
#endif
