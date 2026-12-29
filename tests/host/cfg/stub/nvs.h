/* Host test stub: the nvs calls settings.c makes, for test_cfg_erase.c to provide. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef uint32_t nvs_handle_t;
typedef void *nvs_iterator_t;
typedef struct { char key[16]; } nvs_entry_info_t;
#define NVS_READWRITE 1
#define NVS_KEY_NAME_MAX_SIZE 16
#define NVS_TYPE_STR 0x21
#define NVS_DEFAULT_PART_NAME "nvs"
esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *h);
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *len);
esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *val);
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key);
esp_err_t nvs_commit(nvs_handle_t h);
esp_err_t nvs_entry_find(const char *part, const char *ns, int type, nvs_iterator_t *it);
esp_err_t nvs_entry_next(nvs_iterator_t *it);
esp_err_t nvs_entry_info(nvs_iterator_t it, nvs_entry_info_t *info);
void nvs_release_iterator(nvs_iterator_t it);
