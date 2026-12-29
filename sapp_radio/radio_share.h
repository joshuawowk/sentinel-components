/*
 * Sharing the C5 between the app and sapp_net (sapp_radio.h, "Sharing the C5 with sapp_net"): the
 * rule as plain C, so tests/host/test_radio_share.c can check it. radio.c owns one rshare_t and
 * changes it under its own lock.
 *
 * The rule: sapp_net may use the C5 as its second Wi-Fi radio only while
 *   - sapp_net opened the link itself (radio_init_shared(): the app had not called radio_init()),
 *   - the app has not claimed the C5 since (radio_init(), radio_set_mode() or radio_on_event(),
 *     the console's `radio mode` included; a claim lasts until the app exits), and
 *   - the C5 answers as Sentinel's radio service and has the Wi-Fi mode (SRP_CAP_WIFI). A C5 that
 *     holds another image (JanOS, Thread RCP) does not answer at all.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool shared;    /* sapp_net opened the link (radio_init_shared) */
    bool claimed;   /* the app has claimed the C5 */
} rshare_t;

/* The app claims the C5. True when this ends sapp_net's use of it (the first claim of a link that
 * sapp_net opened), so the caller tells sapp_net. */
bool rshare_claim(rshare_t *s);
/* sapp_net may drive the C5 now (join, leave, scan, set the Wi-Fi mode). */
bool rshare_net_may_use(const rshare_t *s);
/* sapp_net opened the link and the app took it since: sapp_net is done with the C5. */
bool rshare_lost(const rshare_t *s);
/* The C5 can carry sapp_net's Wi-Fi: sapp_net may use it, the C5 answered (hello) and it has the
 * Wi-Fi mode (caps, srp_hello_t.caps). */
bool rshare_wifi_ok(const rshare_t *s, bool hello, uint32_t caps);

/* USB adapters a C5 sits behind, as the launcher's companion radio manager takes them: the C5's
 * own USB-Serial-JTAG (303a:1001) and the USB-UART bridges of C5 boards (WCH 1a86:*, Silicon Labs
 * 10c4:*), but not WCH's USB Ethernet chips (1a86:5394 to 5397). want_vid and want_pid
 * RADIO_USB_ANY (0xffff): any of those; otherwise exactly that VID:PID. */
#define RSHARE_USB_ANY 0xffffu
bool rshare_usb_match(uint16_t want_vid, uint16_t want_pid, uint16_t vid, uint16_t pid);

/*
 * Tries the matching adapters in order until open() takes one: one that does not open (RSHARE_NEXT) must not hide a C5
 * behind it (on a hub). The index of the port that opened, or -1.
 *
 * RSHARE_STOP ends the round: the port was on the list but is not there. That is a C5 on its own USB port that has just
 * restarted; its old entry stays listed for up to half a second. Going on would open some other adapter on the hub (a
 * GNSS receiver, say), and an open port is kept. The next round finds the C5 again.
 */
typedef enum { RSHARE_OPENED, RSHARE_NEXT, RSHARE_STOP } rshare_open_t;
typedef struct {
    uint16_t vid, pid;
} rshare_usb_id_t;
int rshare_usb_open(uint16_t want_vid, uint16_t want_pid, const rshare_usb_id_t *ports, int n,
                    rshare_open_t (*open)(int port, void *ctx), void *ctx);

/* The adapter in the console's `radio` line; port_vid and port_pid are the open port's.
 *            open                                       not open
 *   pinned   "USB 1a86:55d3"                            "USB 1a86:55d3 not plugged in"
 *   any      "USB 1a86:55d3 (any C5 adapter accepted)"  "USB (any C5 adapter accepted), none plugged in"
 * out: RSHARE_USB_TEXT bytes. */
#define RSHARE_USB_TEXT 56
void rshare_usb_text(uint16_t want_vid, uint16_t want_pid, bool open, uint16_t port_vid, uint16_t port_pid,
                     char out[RSHARE_USB_TEXT]);

/* An app's radio_init() while sapp_net has the link open: the app keeps that link (and gets
 * ESP_OK) when it asks for the same kind. link: 0 UART, 1 USB (radio_link_t). The open link's
 * VID:PID is the port it actually opened; the app's may be exact or RSHARE_USB_ANY. */
bool rshare_same_link(uint8_t app_link, uint16_t app_vid, uint16_t app_pid, int app_uart, uint8_t open_link,
                      uint16_t open_vid, uint16_t open_pid, int open_uart);

#ifdef __cplusplus
}
#endif
