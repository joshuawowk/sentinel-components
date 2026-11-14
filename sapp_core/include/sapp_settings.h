/*
 * Settings: short text values in this app's own NVS (namespace "sapp"). Keys are at most
 * 15 characters (an NVS limit: a longer key is refused). Keys ending in "_pass", "_pw" or
 * "_token" are secrets: the console lists them as "<set>" and never prints their value.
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
/* True if the key exists; out gets the value (or "" when missing). */
bool cfg_get_str(const char *key, char *out, size_t len);
int32_t cfg_get_int(const char *key, int32_t def);
esp_err_t cfg_set_str(const char *key, const char *val);
esp_err_t cfg_set_int(const char *key, int32_t val);
esp_err_t cfg_erase(const char *key);
bool cfg_is_secret(const char *key);

/* Called with (key, value) for every stored setting. */
typedef void (*cfg_iter_fn_t)(const char *key, const char *val, void *arg);
void cfg_foreach(cfg_iter_fn_t fn, void *arg);

#ifdef __cplusplus
}
#endif
