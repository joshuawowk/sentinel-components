/*
 * Sentinel app core: the lifecycle every app in this repository shares.
 *
 * An app runs under Sentinel Bootloader as a "view": its image is ota_0, it has its own NVS,
 * and a reset or power cycle returns to the launcher. See docs/app-guidelines.md.
 */
#pragma once
#include <time.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;   /* shown to people: "Sentinel KVM" */
    const char *id;     /* short, lower case, no spaces: "kvm" (hostname, NVS) */
} sapp_info_t;

/*
 * First call in app_main(). Gives USB-C back to the USB-Serial-JTAG console if a previous
 * run left the PHYs remapped, initialises NVS and the settings store, hooks the log into
 * the ring buffer and starts the console on USB-Serial-JTAG.
 *
 * It never erases NVS. When NVS cannot be opened (for example ESP_ERR_NVS_NO_FREE_PAGES or
 * ESP_ERR_NVS_NEW_VERSION_FOUND) it logs an error and returns that error; the app keeps
 * running with its own settings unavailable (reads fall back to the launcher's shared values,
 * writes fail). The app should tell the user, for example on screen.
 *
 * `info` and its strings are copied (name up to 47 bytes, id up to 23), so a compound literal or a struct
 * on app_main's stack is fine; sapp_info() returns the copy. Since v0.30.0: before, the pointer was kept,
 * and such an app showed a garbled name once app_main returned.
 */
esp_err_t sapp_init(const sapp_info_t *info);
/* The app's info alone, for an app with a console and a start-up of its own that does not call sapp_init(): the other
 * components take the app's name and id from it (web control, the host name, settings on the SD card). Once, before
 * net_start() and sapp_remote_start(): net_start() takes the host name from it and keeps it, and without it every such app
 * is "sentinel-tab5" on the network. NULL changes nothing. Since v0.37.0. */
void sapp_set_info(const sapp_info_t *info);

/* Minutes that local time is ahead of UTC at t, daylight saving included. For an app that writes the offset down; to show a
 * time, localtime_r() is enough. Do not compute it from the setting tz_h: that has whole hours only. */
int sapp_utc_offset_min(time_t t);
/* NULL before either of them. */
const sapp_info_t *sapp_info(void);

/* True when started by Sentinel Bootloader: an ota_0 image and no factory partition. */
bool sapp_under_sentinel(void);

/* Functions run, newest first, before the app restarts or returns to the launcher. The camera
 * (tab5_camera) has stopped before the first one, so they may write settings; the UI still runs, and
 * stops after the last one. Since v0.32.0. An app that writes settings on its way out before it calls
 * sapp_return_to_launcher() calls camera_exit_stop() first itself. All of them together must take less than 20 s: a
 * second task that leaves meanwhile (Return from the phone and on the screen) waits that long for them, then restarts
 * the Tab5 whatever they are doing (since v0.36.0). */
typedef void (*sapp_exit_fn_t)(void);
void sapp_on_exit(sapp_exit_fn_t fn);

/* Erase otadata and restart: Sentinel starts its launcher. Standalone it just restarts. */
void sapp_return_to_launcher(void) __attribute__((noreturn));
/* Restart this app (under Sentinel the launch stays armed). */
void sapp_restart(void) __attribute__((noreturn));

/*
 * The USB-C connector is wired to the P4's internal full-speed PHY 0. By default that PHY
 * belongs to USB-Serial-JTAG (console, esptool, reset). The USB OTG FS controller can be
 * moved onto it to make the Tab5 a USB device on USB-C; the console then moves to PHY 1,
 * whose pads (GPIO 26/27) are not connected to any connector. The mapping lives in LP_SYS
 * and survives every reset except a power cycle.
 */
void sapp_usb_c_to_console(void);
void sapp_usb_c_to_otg(void);
bool sapp_usb_c_is_otg(void);
/* Reset both USB controllers (if clocked) and give USB-C back to the console. Register
 * writes only; safe in a panic handler. Runs at start-up before app_main. */
void sapp_usb_hw_reset(void);

/* esp_reset_reason() of this boot, as text. */
const char *sapp_reset_reason_str(void);

#ifdef __cplusplus
}
#endif
