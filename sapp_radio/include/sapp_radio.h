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
 * The link is chosen once, at radio_init(); apps that offer both keep the choice in their settings.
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

/* The region in force on the C5 (srp_region_t), SRP_REGION_NONE before the first connect. */
uint8_t radio_region(void);
#define RADIO_LAB_BANNER "Licensed Laboratory: no power limits"
/* RADIO_LAB_BANNER while Licensed Laboratory is in force, else NULL (sapp_radio shows it itself). */
const char *radio_region_banner(void);

#ifdef __cplusplus
}
#endif
