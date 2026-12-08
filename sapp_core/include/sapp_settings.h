/*
 * Settings: short text values in this app's own NVS (namespace "sapp"). Keys are at most
 * 15 characters (an NVS limit: a longer key is refused). Keys ending in "_pass", "_pw",
 * "_token" or "_key" are secrets: the console lists them as "<set>" and never prints their value.
 *
 * Shared settings: under a Sentinel launcher that shares them (sapp_core/shared/sn_shared.h),
 * a key the app has not stored reads as the launcher's value: Wi-Fi (wifi_ssid, wifi_pass,
 * wifi_auto), the time zone (tz_h, whole hours from UTC) and the screen brightness (bright,
 * percent). The app's own value always wins; cfg_erase() goes back to the launcher's. To turn
 * a shared setting off in one app, store an empty value (wifi_ssid "" joins no network).
 *
 * Every cfg_set_*() and cfg_erase() is an NVS flash erase or write, which switches the flash cache
 * off for its duration. Do not call them from a capture or encode path (camera frames, hardware
 * JPEG, or any DMA through PSRAM): such an overlap has reset a Tab5 silently with a watchdog reset
 * (reset reason 7, no panic, no core dump; sentinel-components issue #83). Batch the writes for
 * when capture and encoding are idle (on stop, or on leaving the screen).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t cfg_init(void);
/* True if the key exists, in the app's own settings or else among the launcher's shared ones;
 * out gets the value (or "" when missing). A stored value longer than len-1 characters does not
 * fit: it returns false, exactly like an absent key, and out gets "". To tell the two apart use
 * cfg_get_str_ex(). */
bool cfg_get_str(const char *key, char *out, size_t len);
/* Like cfg_get_str(), but says why it failed. Returns ESP_OK (value copied to buf),
 * ESP_ERR_NOT_FOUND (no such key), ESP_ERR_INVALID_SIZE (the value does not fit in cap bytes; buf
 * gets ""), or another error from NVS. needed (may be NULL) gets the stored length including the
 * NUL on ESP_OK and ESP_ERR_INVALID_SIZE. A NULL buf with cap 0 is a pure length query. */
esp_err_t cfg_get_str_ex(const char *key, char *buf, size_t cap, size_t *needed);
int32_t cfg_get_int(const char *key, int32_t def);
esp_err_t cfg_set_str(const char *key, const char *val);
esp_err_t cfg_set_int(const char *key, int32_t val);
/* Removes the app's own value of key. ESP_OK also when the key was not stored (it is idempotent);
 * any other error (settings unavailable, a bad key, a flash error) is returned. */
esp_err_t cfg_erase(const char *key);
bool cfg_is_secret(const char *key);

/* The launcher's shared value of key, ignoring the app's own. With out NULL: only whether the
 * launcher shares key at all. */
bool cfg_get_shared(const char *key, char *out, size_t len);
/* True when cfg_get_str(key) gives the launcher's value (the app has not stored its own). */
bool cfg_is_shared(const char *key);

/* Called with (key, value) for every setting the app stored itself. cfg_foreach() reads each value
 * into a 128-byte buffer; a value that does not fit is passed as the marker CFG_LONG_VALUE (never
 * empty, so a caller that tests for a non-empty value still sees the key as set). */
typedef void (*cfg_iter_fn_t)(const char *key, const char *val, void *arg);
#define CFG_LONG_VALUE "<long>"
void cfg_foreach(cfg_iter_fn_t fn, void *arg);
/* As cfg_foreach(), but also passes the stored length including the NUL. A value that does not
 * fit in the 128-byte buffer (needed > 128) is passed as "". */
typedef void (*cfg_iter_ex_fn_t)(const char *key, const char *val, size_t needed, void *arg);
void cfg_foreach_ex(cfg_iter_ex_fn_t fn, void *arg);
/* Called with (key, value) for every shared setting the app has not overridden. */
void cfg_foreach_shared(cfg_iter_fn_t fn, void *arg);

/*
 * Import settings from <mount>/sentinel/<app id>.ini (see sdcfg.c), then rename it to
 * .ini.done with secrets blanked. Returns the number of settings imported.
 */
int sapp_sdcfg_import(const char *mount);

#ifdef __cplusplus
}
#endif
