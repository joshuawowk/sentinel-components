/*
 * The route to the C5: the one setting every app shares (sapp_radio.h, "The route"). Plain C with no
 * ESP-IDF calls, so it can be used and tested on the PC.
 */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RADIO_ROUTE_AUTO = 0,   /* use the C5 where it answers (the default) */
    RADIO_ROUTE_USB = 1,    /* the C5's USB port, or its board's USB-UART bridge, in the Tab5's USB-A port */
    RADIO_ROUTE_MBUS = 2,   /* the M-Bus wiring (menu "Sentinel radio": UART2, G37/G38) */
    RADIO_ROUTE_GROVE = 3,  /* the Grove port: UART1, TX G53, RX G54 */
} radio_route_t;

#define RADIO_ROUTE_NONE     (-1)           /* radio_route_cfg_t.old_route: the app saved no route before */
#define RADIO_ABSENT_TEXT    64             /* radio_absent_text() needs no more */

/* Settings keys (sapp_settings.h). */
#define RADIO_SET_ROUTE      "c5_route"     /* auto, usb, mbus or grove */
#define RADIO_SET_LAST       "c5_last"      /* where the C5 last answered under Auto: usb, mbus or grove */
#define RADIO_SET_SEEN       "c5_seen"      /* RADIO_SET_FLASHED as of the app's last start */
#define RADIO_SET_FLASHED    "c5_flashed"   /* shared, from the launcher: "vvvv:pppp" of the USB-A adapter
                                             * it wrote or found the C5 on just before this start; not there: unknown */

/* "auto", "usb", "mbus", "grove": the stored value and the console word. */
const char *radio_route_key(radio_route_t r);
bool radio_route_parse(const char *s, radio_route_t *out);
/* "Auto", "USB-A", "M-Bus", "Grove": for the screen. */
const char *radio_route_name(radio_route_t r);

#ifdef __cplusplus
}
#endif
