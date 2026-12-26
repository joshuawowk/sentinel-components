/*
 * The C5 as sapp_net's second Wi-Fi radio (CONFIG_SAPP_NET_C5, net_c5.c): what the app may be told
 * about it, and the merged network list of both radios. Plain C with no ESP-IDF calls, so
 * tests/host/test_net_c5.c can check it.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sapp_net.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool built;             /* CONFIG_SAPP_NET_C5, or the app registered a second radio itself */
    bool own_radio;         /* the app registered the second radio itself (no CONFIG_SAPP_NET_C5) */
    bool off;               /* setting c5_wifi off, or net = eth */
    bool app_has_it;        /* the app opened or claimed the C5 (sapp_radio.h, "Sharing the C5") */
    bool link_open;         /* a C5 adapter's port is open (USB), or the UART is set up */
    bool hello;             /* the C5 answers as Sentinel's radio service */
    bool caps_wifi;         /* ... with the Wi-Fi mode */
    uint32_t open_ms;       /* how long the link has been open without an answer */
} net_c5_in_t;

/* How long an open link may stay silent before the C5 counts as holding another image: the radio
 * service answers within about 2 s of a port open, a restart included. */
#define NET_C5_SILENT_MS 6000u

net_c5_state_t net_c5_classify(const net_c5_in_t *in);

/* Whether "absent" is known: something has looked for the C5 (net_c5_look()). Not states of net_c5_state_t: an app's
 * switch over those would no longer compile without a warning. */
typedef enum {
    NET_C5_LOOK_NOT_YET,
    NET_C5_LOOK_DONE,
    NET_C5_LOOK_FAILED,     /* the link did not start, so nothing looks */
} net_c5_look_t;

/* The `wifi` command's C5 line: the state's word, and its sentence in *text. An absent C5 is "unchecked" or "failed"
 * unless the look is done. */
const char *net_c5_console_word(net_c5_state_t s, net_c5_look_t look, const char **text);
/* A C5 on USB-A shows up within this time of the link's start: it enumerates, and the link looks twice a second. */
#define NET_C5_LOOK_MS 3000u

/* Add one network a radio found (radio: NET_AP_C6 or NET_AP_EXTRA) to list[0..*n), at most max:
 * a network already listed (same SSID) gets the radio's bit, and the stronger signal's RSSI and
 * channel; a new one goes at the end while there is room. known: it is the saved network. */
void net_ap_merge(net_ap_t *list, int *n, int max, const char *ssid, int8_t rssi, uint8_t channel, bool secure,
                  uint8_t radio, bool known);
/* Strongest first (stable for equal RSSI). */
void net_ap_sort(net_ap_t *list, int n);

#ifdef __cplusplus
}
#endif
