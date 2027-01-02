/*
 * USB-C as a USB keyboard and mouse (TinyUSB on the P4's OTG FS controller, moved onto the
 * USB-C PHY), with an optional CDC-ACM console. From Sentinel KVM's usb_dev.c, shared so that
 * every app that is a HID device (KVM, Mouse jiggler, Macro deck) uses one copy.
 *
 * Two modes:
 *   console  USB-C is the USB-Serial-JTAG console (as under Sentinel)
 *   hid      USB-C is a composite USB device: boot keyboard, HID pointer (absolute and
 *            relative mouse, media keys, power keys) and, with setting usb_cdc 1, a CDC-ACM
 *            console that asks for the app password
 *
 * At start the app waits `usb_grace` ms (default 4000) in console mode; if a command arrives
 * on USB-Serial-JTAG in that time it stays there, otherwise it switches to the mode in setting
 * `usb_boot` (default from usbhid_cfg_t). Switching to hid with a dead-man time reverts to
 * console unless "usb keep" arrives in time, so a test that loses the board can never strand it.
 * Going back to console is a restart of the app.
 *
 * A third mode, for the app that asks for it with usbdev_enter_fido() and for nobody else:
 *   fido     USB-C is a FIDO security key: one HID interface with reports of 64 bytes each way, whose
 *            content is the app's business, and with usb_cdc 1 the CDC-ACM console. No setting and no
 *            command leads to it, so no restart does either. The hid_* calls below send nothing.
 *
 * Settings: usb_boot (hid|console), usb_grace (ms), usb_cdc (0|1), usb_vid, usb_pid, usb_mfr,
 * usb_product, usb_serial, jiggle (seconds, 0 off; see below).
 * Console commands: usb, hid, jiggle.
 *
 * sdkconfig the app needs: CONFIG_TINYUSB_HID_COUNT=3, CONFIG_TINYUSB_CDC_ENABLED=y,
 * CONFIG_TINYUSB_CDC_COUNT=1, CONFIG_TINYUSB_SUSPEND_CALLBACK=y, CONFIG_TINYUSB_RESUME_CALLBACK=y,
 * CONFIG_TINYUSB_MSC_ENABLED=n, CONFIG_TINYUSB_MODE_SLAVE=y (see README.md).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { USBC_CONSOLE = 0, USBC_HID, USBC_FIDO } usbc_mode_t;

typedef struct {
    /* Mode when setting usb_boot is not set: true = hid (KVM, jiggler), false = console. */
    bool boot_hid;
    /* Product string when setting usb_product is not set; NULL = the app's name (sapp_info). */
    const char *product;
    /* USB product IDs when setting usb_pid is not set (Espressif's VID 0x303A unless usb_vid):
     * without and with the CDC console. 0 = 0x4004 / 0x4005. */
    uint16_t pid, pid_cdc;
    /* The same for fido mode. 0 = 0x4014 / 0x4015. */
    uint16_t pid_fido, pid_fido_cdc;
    /*
     * Asked once the start-up grace period is over and nobody used the USB console, before
     * USB-C becomes hid. `explicit_boot` is true when setting usb_boot is set. Return NULL to go
     * ahead, or a short reason to keep USB-C as the console (it is logged). May block for a few
     * seconds (KVM waits for a wired adapter's address here). NULL callback: always go ahead.
     */
    const char *(*stay_console)(bool explicit_boot);
} usbhid_cfg_t;

typedef struct {
    usbc_mode_t mode;
    bool mounted;           /* the host configured the device */
    bool suspended;
    bool remote_wakeup;     /* the host allows us to wake it */
    uint8_t leds;           /* keyboard LEDs from the host: 1 num, 2 caps, 4 scroll */
    uint32_t reports;       /* HID reports sent */
    uint32_t dropped;       /* events dropped (not mounted or queue full) */
    int deadman_s;          /* seconds left before reverting to console, 0 = none */
    bool sink;              /* HID output goes to a sink (Bluetooth), not USB-C */
} usbdev_status_t;

/* Call early in app_main (after sapp_init): the start-up grace period counts from here. */
void usbhid_init(const usbhid_cfg_t *cfg);
void usbdev_status(usbdev_status_t *st);
esp_err_t usbdev_enter_hid(int deadman_s);
esp_err_t usbdev_enter_console(void);
void usbdev_keep(void);

/* ---- FIDO security key ---- */
#define USBHID_FIDO_REPORT 64
typedef struct {
    /* A report from the computer. Runs on the USB task: copy it and return. */
    void (*rx)(const uint8_t report[USBHID_FIDO_REPORT]);
    /* The computer configured the device (true), or let go of it: cable pulled, computer off (false). May be NULL. USB task. */
    void (*link)(bool up);
} usbhid_fido_t;
/*
 * From console mode only, else ESP_ERR_INVALID_STATE (hid mode ends with a restart). deadman_s as for usbdev_enter_hid().
 * usbdev_enter_console() leads back, by a restart of the app. The device has no serial number here: a
 * computer could tell two security keys apart by it. cb must stay valid.
 */
esp_err_t usbdev_enter_fido(const usbhid_fido_t *cb, int deadman_s);
/* One report to the computer, from any task but the USB task. Waits up to 200 ms for the one before; false when the computer doesn't take it. */
bool usbhid_fido_send(const uint8_t report[USBHID_FIDO_REPORT]);

/* ---- Mouse jiggler ----
 * Setting-driven (KVM): while USB-C is in hid mode with the host attached and awake, and nothing
 * at all has been sent with the hid_* calls below for `jiggle` seconds, the HID task nudges the
 * pointer +1, -1 in x, and again every `jiggle` seconds while it stays idle. "jiggle": 0 = off
 * (default), else 10-3600 seconds. A nudge is not input: it does not restart the idle time. */
int usbdev_jiggle_s(void);              /* the interval in effect, 0 = off (also for an out-of-range setting) */
uint32_t usbdev_jiggle_nudges(void);    /* nudges sent since start, by the setting or usbhid_nudge() */
uint32_t usbdev_idle_s(void);           /* seconds since the last hid_* input call or finished event */
/* App-driven (Mouse jiggler): one nudge now, `px` pixels out (1-127) along x and back, so the
 * pointer ends where it was. Not input either. False if it could not be queued; whether it was
 * sent shows in usbdev_jiggle_nudges(). */
bool usbhid_nudge(int px);

/* ---- HID output (any task; events are queued and sent in order) ---- */
#define HID_BTN_LEFT   0x01
#define HID_BTN_RIGHT  0x02
#define HID_BTN_MIDDLE 0x04
#define HID_BTN_BACK   0x08
#define HID_BTN_FWD    0x10

void hid_key(uint8_t usage, bool down);
void hid_release_all(void);         /* every key and button up (queued: typing in progress finishes first) */
void hid_stop_typing(void);         /* cut a hid_type / hid_keys sequence short between two keys, then release all */
/* Absolute pointer: x, y in 0..32767 across the host's screen. */
void hid_mouse_abs(uint8_t buttons, uint16_t x, uint16_t y, int8_t wheel, int8_t pan);
void hid_mouse_rel(uint8_t buttons, int16_t dx, int16_t dy, int8_t wheel, int8_t pan);
/* Consumer page usage (0xE9 volume up, 0xCD play/pause, ...): pressed and released. */
void hid_consumer(uint16_t usage);
/* Generic Desktop system control: 0x81 power down, 0x82 sleep, 0x83 wake up. */
void hid_system(uint8_t usage);
/* Type text on a US layout. Returns the number of characters queued. */
int hid_type(const char *text);
/* Type n steps of (usage, mods) byte pairs, in order, each as a press with those modifiers and a
 * release: the caller has done the character -> key mapping for the host's layout. A usage of
 * 0xE0-0xE7 is a modifier key on its own. At most HID_KEYS_MAX steps. Returns the steps queued.
 * Only hid_stop_typing() cuts a sequence short. */
#define HID_KEYS_MAX 4096
int hid_keys(const uint8_t *steps, int n);
/* Called with the keyboard LED state whenever the host changes it. */
void hid_set_led_callback(void (*cb)(uint8_t leds));

/* ---- Another way out: a sink (sapp_blehid, Bluetooth) ----
 * While a sink is set, every hid_* call above, typing and the jiggler go to it instead of USB-C,
 * as the same reports (no report ID byte):
 *   HID_OUT_KBD       8 bytes: modifiers, 0, six key usages
 *   HID_OUT_REL       5 bytes: buttons, dx, dy, wheel, pan (signed 8-bit)
 *   HID_OUT_ABS       7 bytes: buttons, x (LE16, 0..32767), y (LE16), wheel, pan
 *   HID_OUT_CONSUMER  2 bytes: Consumer page usage (LE16), then 0 to release
 *   HID_OUT_SYSTEM    1 byte:  0x81 power, 0x82 sleep, 0x83 wake (2-bit array index 1-3), then 0
 * ready() says whether the link takes reports now (events are dropped and counted when it does
 * not); send() may block to pace the link and returns false when the report was lost. Both run
 * on the HID task. USB-C keeps whatever mode it is in. NULL gives the output back to USB-C;
 * either way nothing stays held across the switch. */
typedef enum { HID_OUT_KBD, HID_OUT_REL, HID_OUT_ABS, HID_OUT_CONSUMER, HID_OUT_SYSTEM } hid_out_t;
typedef struct {
    bool (*ready)(void);
    bool (*send)(hid_out_t what, const uint8_t *report, uint16_t len);
} hid_sink_t;
void usbhid_set_sink(const hid_sink_t *sink);
bool usbhid_sink_active(void);
/* A sink passes on the keyboard LEDs its host sets (1 num, 2 caps, 4 scroll). */
void usbhid_sink_leds(uint8_t leds);

#ifdef __cplusplus
}
#endif
