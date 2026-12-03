/*
 * Bluetooth LE keyboard and mouse: the Tab5 as a BLE HID device (HID over GATT) through the
 * on-board ESP32-C6. The C6 runs the BLE controller (esp_hosted 2.12 slave, HCI over SDIO); the
 * Bluedroid host stack and the HID service run on the P4.
 *
 * It is a sink for sapp_usbhid (see hid_sink_t there): while Bluetooth is on, every hid_* call,
 * typing and the mouse jiggler go to the paired computer instead of USB-C, which stays the
 * console. Off gives the output back to USB-C.
 *
 * Pairing: a computer pairs only while the pairing window is open (blehid_pair(), and on its own
 * the first time Bluetooth is turned on with no computer paired). The Tab5 shows a six-digit
 * passkey to type on the computer (LE Secure Connections, bonded); a host with no keyboard pairs
 * without one, also only inside the window. Outside it, an unknown host is refused and a paired
 * one reconnects by itself. One computer at a time; several can be remembered.
 *
 * Settings: ble (1 = on at start), ble_name (shown on the computer; default the app's name).
 * Console: ble [on | off | pair [s] | forget]  (status without arguments).
 *
 * sdkconfig the app needs, besides the esp-hosted block every app with Wi-Fi has (see README.md):
 * CONFIG_BT_ENABLED=y, CONFIG_BT_BLUEDROID_ENABLED=y, CONFIG_BT_CONTROLLER_DISABLED=y,
 * CONFIG_BT_BLE_42_FEATURES_SUPPORTED=y, CONFIG_BT_BLE_50_FEATURES_SUPPORTED=n,
 * CONFIG_ESP_HOSTED_ENABLE_BT_BLUEDROID=y.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* Name the computer shows when setting ble_name is not set; NULL = the app's name. */
    const char *name;
    /* Product ID in the Device Information service (vendor 0x303A, Espressif); 0 = 0x4004. */
    uint16_t pid;
} blehid_cfg_t;

typedef enum {
    BLE_OFF = 0,        /* Bluetooth off: HID output goes to USB-C */
    BLE_STARTING,       /* bringing up the C6's controller and the host stack */
    BLE_IDLE,           /* on, not advertising: nothing paired and the pairing window is shut */
    BLE_ADVERTISING,    /* waiting for a computer */
    BLE_CONNECTED,      /* a computer is connected, the link is not encrypted yet */
    BLE_READY,          /* encrypted: reports go out */
    BLE_FAILED,         /* the stack did not start (see err) */
} blehid_state_t;

typedef struct {
    blehid_state_t state;
    int pairing_s;          /* seconds the pairing window stays open, 0 = shut */
    uint32_t passkey;       /* to type on the computer while it pairs; valid if passkey_shown */
    bool passkey_shown;
    int bonded;             /* computers remembered */
    uint8_t peer[6];        /* the connected computer's address (as it shows itself) */
    uint32_t reports, lost; /* reports sent, and lost on the link */
    char name[32];
    char err[48];
} blehid_status_t;

/* Call once after usbhid_init(). Registers the console command; starts Bluetooth if setting
 * ble is 1. Cheap: the stack only comes up the first time Bluetooth is turned on. */
void blehid_init(const blehid_cfg_t *cfg);
/* Turn Bluetooth on or off and remember it (setting ble). On returns at once; the state goes
 * BLE_STARTING and then BLE_ADVERTISING, or BLE_IDLE with nothing paired. */
esp_err_t blehid_set_on(bool on);
bool blehid_is_on(void);
/* Open the pairing window for `seconds` (0 = 120), advertising to any computer. */
esp_err_t blehid_pair(int seconds);
/* Forget every paired computer (and drop the one connected). */
esp_err_t blehid_forget(void);
void blehid_status(blehid_status_t *st);
const char *blehid_state_str(blehid_state_t st);
/* Called (on the Bluetooth task) whenever the status changes: pairing, passkey, link. Keep it
 * short; take the details with blehid_status(). */
void blehid_set_notify(void (*cb)(void));

#ifdef __cplusplus
}
#endif
