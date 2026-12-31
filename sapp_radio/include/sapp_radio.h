/*
 * sapp_radio: an app's link to the C5 radio service, Sentinel's own firmware on the ESP32-C5
 * (firmware/c5_radio). The protocol is in shared/srp.h and shared/srp_msg.h.
 *
 *   radio_init(NULL);                       // pins and rate from Kconfig (menu "Sentinel radio")
 *   ...
 *   if (radio_ready()) {
 *       srp_status_t st;
 *       radio_status(&st);
 *   }
 *
 * radio_init() returns at once; a link task connects in the background: hello at the boot rate
 * (115200 bit/s), then the configured rate, checked with a ping and dropped back to the boot rate
 * if the check fails. It reconnects the same way when the C5 stops answering (a restart puts the
 * C5 back on the boot rate) or announces that it restarted. While no C5 answers, calls return
 * SRP_E_BUSY.
 *
 * Two links (radio_cfg_t.link):
 *   RADIO_LINK_UART  the wiring to the C5: M-Bus (UART2) or Grove (UART1). The C5 runs its default
 *                    build (link on its UART0).
 *   RADIO_LINK_USB   the C5's own USB port plugged into the Tab5's USB-A port, through
 *                    sapp_usbserial. The C5 runs the build with the protocol on its USB-Serial-JTAG
 *                    (firmware/c5_radio, sdkconfig.bench). The link picks the first USB serial port
 *                    with the configured VID:PID (the ESP chip's own 303a:1001), keeps DTR and RTS
 *                    released (on that port RTS resets the C5 and DTR with RTS enters its download
 *                    mode), and opens it again when it is plugged back in or the C5 restarts. The
 *                    C5's own USB has no rate, so `baud` and the rate change are unused there. A
 *                    USB-UART bridge in front of the C5's UART0 (any other VID:PID, e.g. the
 *                    Waveshare kit's CH343, 1a86:55d3, with the C5's default build) moves to
 *                    `baud` like the UART: the C5 first, then the bridge's line coding, back to
 *                    115200 on both if the check fails. sapp_usbserial
 *                    opens one port per app, so an app on this link cannot also use another USB
 *                    serial adapter.
 * With radio_init() the link is chosen once; with radio_init_route() sapp_radio finds the C5.
 *
 * The route (radio_init_route()). One setting for every app, RADIO_SET_ROUTE (sapp_radio_route.h):
 * Auto (the default), USB-A, M-Bus or Grove; an app offers it in its Settings and saves it with
 * radio_route_set(). A route the app saved under its own earlier setting is carried over once
 * (radio_route_cfg_t.old_route). sapp_radio holds the pins of the two wired routes.
 * Auto looks on the link task for a C5 that answers the hello: first where it last answered
 * (RADIO_SET_LAST), or on USB-A when the launcher's note of where it wrote the C5's image (shared
 * RADIO_SET_FLASHED) changed since the app's last start; the adapter it names leads within USB-A.
 * Then every
 * adapter on USB-A that may hold a C5, then M-Bus, then Grove. Grove is part of it only for an app
 * that says so (radio_route_cfg_t.grove), as trying it drives G53; M-Bus is left out by an app that
 * uses those pins for something else (no_mbus). A shared setting of such a place is not followed
 * (radio_route_note()). The pins of a place that did not answer are released. A USB-A adapter that
 * stayed silent for 10 looks is asked every 30 s until it is replugged or a route is picked; the
 * one the launcher names keeps the normal pace. While no C5 answers it looks again 2 s after the last look ended, and a C5
 * that stops answering is looked for the same way. Until one answers, calls return SRP_E_BUSY and
 * radio_absent_text() names the places tried.
 * A look with nothing connected takes about 4.5 s the first time (up to 3 s for a USB-A adapter to
 * show up) and about 1.5 s after that; each silent adapter adds about 1 s (0.9 s on the C5's kind of
 * port, 1.2 s on a bridge). None of it is on the caller: radio_init_route() only starts the link task
 * (and the USB host when USB-A is the chosen route).
 * The USB host, USB-A power and about 26 KB of internal RAM (four 4 KB task stacks and an 8 KB
 * buffer; the host library's own memory comes on top) come when the search first gets to USB-A, and
 * then stay, as sapp_usbserial has no way to stop: not when the C5 answers at the first look on the
 * wiring it last answered on.
 * USB host: usbser_start() shares a host library that is already installed. The search starts it at
 * no fixed time, so an app that installs its own must do so before radio_init_route(), or take
 * ESP_ERR_INVALID_STATE from usb_host_install() as installed (sapp_usbkbd does).
 * USB-A adapters: every CDC-ACM one (the C5's own USB, 303a:1001; CH343) is asked, and the first
 * CP210x or CH34x of each product ID; a second identical one is not.
 * sapp_usbserial opens one port per app: the search never takes a port the app has open, and an app
 * that opens one while the search is on USB-A gets it, the search then leaving it alone.
 *
 * Calls are serialised; any task may make them. Events (radio_on_event) are delivered on the link
 * task, or inside a call that was reading when they arrived, with the link held: keep the callback
 * short. Radio calls from it return SRP_E_BUSY (radio_info() false).
 *
 * Region: each connect sets the region the settings ask for, since the C5 keeps whatever the last
 * app set. The setting is radio_region, "us_ca" (the default) or "lab" (Licensed Laboratory: no
 * power, duty-cycle or listen-before-talk limits); apps get it from the launcher's Radio region
 * setting (shared settings, sapp_settings.h). On a unit the launcher marks as sold (shared
 * radio_sold, which an app cannot override) the C5 refuses Licensed Laboratory and US/Canada is
 * used. While Licensed Laboratory is in force sapp_radio shows RADIO_LAB_BANNER at the top of the
 * screen, over the app, on LVGL's system layer (sapp_gfx).
 *
 * Transmit log: every CC1101 and nRF24 transmit the C5 accepts is logged, merged into bursts (the
 * same module, frequency, power and region, each within 1 s of the last, at most 60 s). The last 32
 * bursts stay in RAM (`radio txlog`), and each one is appended to
 * <CONFIG_SAPP_RADIO_TXLOG_DIR>/<app id>.csv on the SD card (columns: time, uptime_s, module,
 * freq_hz, chip_dbm, region, sends, packets, bytes, span_s). Without the card, bursts still among
 * the last 32 are written when it is back (tried every 10 s). chip_dbm is the chip's output setting
 * ("min": the CC1101's minimum; "-": not configured by the app since the C5 connected); the
 * module's amplifier adds to it.
 *
 * Console: `radio` shows the link and the C5; `radio ping [count] [bytes]`, `radio stat`,
 * `radio rate <bit/s> [rtscts]`, `radio mode <name>`, `radio region [us_ca|lab]` (until the app
 * restarts), `radio txlog`, `radio reboot`.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdkconfig.h"
#include "sapp_radio_route.h"
#include "srp.h"
#include "srp_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RADIO_LINK_UART = 0,    /* the wiring to the C5 */
    RADIO_LINK_USB = 1,     /* the C5's USB port in the Tab5's USB-A port */
} radio_link_t;

typedef struct {
    uint8_t link;           /* radio_link_t */
    /* RADIO_LINK_UART */
    int uart_port;
    int tx_gpio;            /* Tab5 pin to the C5's RX */
    int rx_gpio;            /* Tab5 pin from the C5's TX */
    int rts_gpio;           /* -1: not wired */
    int cts_gpio;           /* -1: not wired */
    uint32_t baud;          /* link rate after the hello; SRP_BOOT_BAUD stays on the boot rate */
    /* RADIO_LINK_USB: the C5's USB VID and PID (0: 303a and 1001, an ESP chip's USB-Serial-JTAG) */
    uint16_t usb_vid, usb_pid;
} radio_cfg_t;

#ifdef CONFIG_SAPP_RADIO_LINK_USB
#define RADIO_LINK_DEFAULT RADIO_LINK_USB
#else
#define RADIO_LINK_DEFAULT RADIO_LINK_UART
#endif

#define RADIO_CFG_DEFAULT() {                       \
    .link = RADIO_LINK_DEFAULT,                     \
    .uart_port = CONFIG_SAPP_RADIO_UART_PORT,       \
    .tx_gpio = CONFIG_SAPP_RADIO_TX_GPIO,           \
    .rx_gpio = CONFIG_SAPP_RADIO_RX_GPIO,           \
    .rts_gpio = CONFIG_SAPP_RADIO_RTS_GPIO,         \
    .cts_gpio = CONFIG_SAPP_RADIO_CTS_GPIO,         \
    .baud = CONFIG_SAPP_RADIO_BAUD,                 \
    .usb_vid = CONFIG_SAPP_RADIO_USB_VID,           \
    .usb_pid = CONFIG_SAPP_RADIO_USB_PID,           \
}

typedef struct {
    bool grove;             /* Auto may try Grove: the app has no other use for the port */
    bool no_mbus;           /* Auto leaves M-Bus alone: the app uses those pins for something else */
    int old_route;          /* the app's own earlier setting as a radio_route_t, if it saved one, else
                             * RADIO_ROUTE_NONE. Carried over once. */
    uint32_t baud;          /* link rate after the hello */
    uint16_t usb_vid, usb_pid;  /* the USB-A route only (not Auto): the adapter to use (RADIO_USB_ANY or 0, 0: any) */
} radio_route_cfg_t;

#define RADIO_ROUTE_CFG_DEFAULT() {                 \
    .grove = false,                                 \
    .no_mbus = false,                               \
    .old_route = RADIO_ROUTE_NONE,                  \
    .baud = CONFIG_SAPP_RADIO_BAUD,                 \
    .usb_vid = RADIO_USB_ANY,                       \
    .usb_pid = RADIO_USB_ANY,                       \
}

/* radio_init() by the route setting (above); cfg NULL: the defaults. Call after sapp_init().
 * ESP_ERR_INVALID_STATE when the app has the link open already; ESP_ERR_INVALID_ARG when the route
 * has nowhere to look (M-Bus chosen and its pins not set); ESP_FAIL when USB-A is chosen and the USB
 * host does not start. */
esp_err_t radio_init_route(const radio_route_cfg_t *cfg);
/* The route in settings now (a change applies when the app starts again). */
radio_route_t radio_route_setting(void);
esp_err_t radio_route_set(radio_route_t r);
/* For the settings page: why the route is not the shared setting's, or NULL. */
const char *radio_route_note(void);
/* Where the C5 answers, after radio_init_route(); RADIO_ROUTE_AUTO while none does. */
radio_route_t radio_route_found(void);
/* What to show while no C5 answers: "No C5 on the M-Bus pins", "No C5 on USB-A or the M-Bus pins",
 * ..., or "Looking for the C5" before the first look has ended. "" while one answers. After
 * radio_init() too. Never waits. */
void radio_absent_text(char *out, size_t n);

/* Open the link, register the `radio` console command and start connecting. cfg NULL: Kconfig.
 * UART: ESP_ERR_INVALID_ARG when the TX or RX pin is not set. USB: starts sapp_usbserial (USB-A
 * power and the USB host) and returns before the C5 is found. ESP_ERR_INVALID_STATE when already
 * open. */
esp_err_t radio_init(const radio_cfg_t *cfg);

bool radio_ready(void);
/* The C5's hello from the last connect, with the region and mode in force now (radio_set_mode()
 * updates the mode). False while no C5 answers. */
bool radio_info(srp_hello_t *out);
/* The link rate in use now (UART or a USB-UART bridge; 0 on the C5's own USB). */
uint32_t radio_baud(void);

typedef void (*radio_event_cb_t)(void *ctx, const srp_frame_t *f);
void radio_on_event(radio_event_cb_t cb, void *ctx);

/* One request; see srp_call() in shared/srp_client.h for the arguments and results. */
int radio_call(uint8_t type, const void *req, size_t req_len, void *rsp, size_t rsp_cap, size_t *rsp_len,
               uint32_t timeout_ms);
int radio_status(srp_status_t *out);
int radio_set_mode(uint8_t mode);
/* Text for the last call's positive (refused) result: the C5's own error reply, or "not sent: a value
 * is out of range" for a request the Tab5 refused before sending. "" after a call that succeeded or
 * failed with a negative code. */
const char *radio_err_text(void);

/*
 * Sharing the C5 with sapp_net. An app built with CONFIG_SAPP_NET_C5 lets sapp_net use the C5 as
 * its second Wi-Fi radio (sapp_net.h, "Two Wi-Fi radios"): sapp_net opens the link with
 * radio_init_shared() when the app has not opened it, and feeds the Wi-Fi bridge the C5's events
 * while the app sets no radio_on_event() callback. The C5 stays sapp_net's until the app claims
 * it: radio_init(), radio_set_mode() (also the console's `radio mode`) or radio_on_event() with a
 * callback. A claim lasts until the app exits; sapp_net then stops using the C5 at once (its
 * radio_on_claim() callback) and the bridge makes no more radio calls. An app's radio_init() on a
 * link sapp_net opened keeps that link and returns ESP_OK when it asks for the same kind (USB with
 * a matching VID:PID, or the same UART); for another link it returns ESP_ERR_INVALID_STATE.
 * sapp_net carries Wi-Fi over the C5 only while radio_wifi_usable(): the C5 answers as Sentinel's
 * radio service with the Wi-Fi mode (a C5 holding JanOS or a Thread RCP image does not answer).
 */
#define RADIO_USB_ANY 0xffff    /* usb_vid and usb_pid: any C5 adapter (303a:1001, 1a86:*, 10c4:*) */
/* Open the link for sapp_net. ESP_ERR_INVALID_STATE when the app has opened or claimed it. */
esp_err_t radio_init_shared(const radio_cfg_t *cfg);
bool radio_shared(void);        /* sapp_net opened the link and the app has not claimed the C5 */
bool radio_share_lost(void);    /* sapp_net opened the link and the app has claimed the C5 since */
bool radio_claimed(void);       /* the app has claimed the C5 (any of the calls above) */
/* sapp_net may carry Wi-Fi over the C5 now: radio_shared(), and the C5's hello names the Wi-Fi mode. */
bool radio_wifi_usable(void);
/* The C5 answered its hello on this link (*caps: its SRP_CAP_* bits). Unlike radio_info() it never
 * waits for a radio call in progress, so a UI may call it every second. */
bool radio_caps(uint32_t *caps);
/* The link is open: on USB, a C5 adapter is attached and its port open (it may not answer). */
bool radio_link_open(void);
/* Called once, on the claiming task, when the app claims a C5 that sapp_net opened. */
void radio_on_claim(void (*cb)(void *ctx), void *ctx);

/* The region in force on the C5 (srp_region_t), SRP_REGION_NONE before the first connect. */
uint8_t radio_region(void);
#define RADIO_LAB_BANNER "Licensed Laboratory: no power limits"
/* RADIO_LAB_BANNER while Licensed Laboratory is in force, else NULL (sapp_radio shows it itself). */
const char *radio_region_banner(void);

#ifdef __cplusplus
}
#endif
