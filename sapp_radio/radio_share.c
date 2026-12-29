/* Sharing the C5 between the app and sapp_net: the rule (radio_share.h). Plain C. */
#include <stdio.h>
#include "radio_share.h"

#define CAP_WIFI (1u << 2)  /* SRP_CAP_WIFI (srp_msg.h); a copy keeps this file free of the protocol */

bool rshare_claim(rshare_t *s)
{
    bool ends = s->shared && !s->claimed;
    s->claimed = true;
    return ends;
}

bool rshare_net_may_use(const rshare_t *s)
{
    return s->shared && !s->claimed;
}

bool rshare_lost(const rshare_t *s)
{
    return s->shared && s->claimed;
}

bool rshare_wifi_ok(const rshare_t *s, bool hello, uint32_t caps)
{
    return rshare_net_may_use(s) && hello && (caps & CAP_WIFI);
}

bool rshare_usb_match(uint16_t want_vid, uint16_t want_pid, uint16_t vid, uint16_t pid)
{
    if (want_vid != RSHARE_USB_ANY || want_pid != RSHARE_USB_ANY) {
        return vid == want_vid && pid == want_pid;
    }
    if (vid == 0x1a86 && pid >= 0x5394 && pid <= 0x5397) {
        return false;       /* WCH's USB Ethernet chips */
    }
    return (vid == 0x303a && pid == 0x1001) || vid == 0x1a86 || vid == 0x10c4;
}

int rshare_usb_open(uint16_t want_vid, uint16_t want_pid, const rshare_usb_id_t *ports, int n,
                    rshare_open_t (*open)(int port, void *ctx), void *ctx)
{
    for (int i = 0; i < n; i++) {
        if (!rshare_usb_match(want_vid, want_pid, ports[i].vid, ports[i].pid)) {
            continue;
        }
        rshare_open_t r = open(i, ctx);
        if (r != RSHARE_NEXT) {
            return r == RSHARE_OPENED ? i : -1;
        }
    }
    return -1;
}

void rshare_usb_text(uint16_t want_vid, uint16_t want_pid, bool open, uint16_t port_vid, uint16_t port_pid,
                     char out[RSHARE_USB_TEXT])
{
    if (want_vid != RSHARE_USB_ANY || want_pid != RSHARE_USB_ANY) {
        snprintf(out, RSHARE_USB_TEXT, "USB %04x:%04x%s", want_vid, want_pid, open ? "" : " not plugged in");
    } else if (open) {
        snprintf(out, RSHARE_USB_TEXT, "USB %04x:%04x (any C5 adapter accepted)", port_vid, port_pid);
    } else {
        snprintf(out, RSHARE_USB_TEXT, "USB (any C5 adapter accepted), none plugged in");
    }
}

bool rshare_same_link(uint8_t app_link, uint16_t app_vid, uint16_t app_pid, int app_uart, uint8_t open_link,
                      uint16_t open_vid, uint16_t open_pid, int open_uart)
{
    if (app_link != open_link) {
        return false;
    }
    if (app_link == 0) {
        return app_uart == open_uart;
    }
    if (app_vid == 0 && app_pid == 0) {     /* radio_init()'s default for USB: an ESP chip's own port */
        app_vid = 0x303a;
        app_pid = 0x1001;
    }
    return rshare_usb_match(app_vid, app_pid, open_vid, open_pid);
}
