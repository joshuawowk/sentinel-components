#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "nvs.h"
#include "sapp_settings.h"
#include "sapp_networks.h"
#include "sn_shared.h"

#define NS "sapp"

static const char *TAG = "cfg";
static nvs_handle_t s_nvs;
static SemaphoreHandle_t s_lock;
static uint8_t *s_shared;           /* the launcher's shared settings block, or NULL */
static size_t s_shared_len;

/*
 * The launcher's shared settings (sn_shared.h): read once, kept for the app's lifetime. An app
 * that does not run under Sentinel, or under a launcher from before shared settings, has no
 * such partition and simply has its own settings only.
 */
static void shared_load(void)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY,
                                                        SN_SHARED_LABEL);
    uint8_t hdr[SN_SHARED_HDR];
    if (!p || p->size < SN_SHARED_HDR || esp_partition_read(p, 0, hdr, sizeof(hdr)) != ESP_OK) {
        return;
    }
    size_t len = sn_shared_block_len(hdr, sizeof(hdr));
    if (!len || len > p->size) {
        return;
    }
    uint8_t *b = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b) {
        b = malloc(len);
    }
    if (!b) {
        return;
    }
    if (esp_partition_read(p, 0, b, len) != ESP_OK || !sn_shared_valid(b, len)) {
        ESP_LOGW(TAG, "the launcher's shared settings are unreadable: ignored");
        free(b);
        return;
    }
    s_shared = b;
    s_shared_len = len;
    size_t pos = 0;
    int n = 0;
    while (sn_shared_next(b, len, &pos, NULL, NULL)) {
        n++;
    }
    ESP_LOGI(TAG, "%d shared settings from the launcher", n);
}

int sapp_networks_get(sn_wifilist_t *l)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, SN_WIFI_LABEL);
    size_t n = p && p->size < SN_WIFI_SIZE ? p->size : SN_WIFI_SIZE;
    uint8_t *b = p ? heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    if (p && !b) {
        b = malloc(n);
    }
    sn_wifilist_wipe(l);
    if (b) {
        if (esp_partition_read(p, 0, b, n) == ESP_OK) {
            sn_wifilist_decode(b, n, l);
            sn_wifilist_known(l);       /* an app never writes the list */
        }
        volatile uint8_t *v = b;            /* the passwords */
        for (size_t i = 0; i < n; i++) {
            v[i] = 0;
        }
        free(b);
    }
    return l->n;
}

esp_err_t cfg_init(void)
{
    if (s_nvs) {
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutex();
    shared_load();
    return nvs_open(NS, NVS_READWRITE, &s_nvs);
}


static bool own_has(const char *key)
{
    size_t n = 0;
    if (!s_nvs) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t e = nvs_get_str(s_nvs, key, NULL, &n);
    xSemaphoreGive(s_lock);
    return e == ESP_OK;
}

static bool shared_has(const char *key)
{
    size_t pos = 0;
    const char *k;
    while (sn_shared_next(s_shared, s_shared_len, &pos, &k, NULL)) {
        if (!strcmp(k, key)) {
            return true;
        }
    }
    return false;
}

bool cfg_get_shared(const char *key, char *out, size_t len)
{
    return out ? sn_shared_get(s_shared, s_shared_len, key, out, len) : shared_has(key);
}

bool cfg_is_shared(const char *key)
{
    return shared_has(key) && !own_has(key);
}

bool cfg_is_secret(const char *key)
{
    size_t n = strlen(key);
    static const char *const sfx[] = {"_pass", "_pw", "_token", "_key"};
    for (size_t i = 0; i < sizeof(sfx) / sizeof(sfx[0]); i++) {
        size_t m = strlen(sfx[i]);
        if (n >= m && !strcmp(key + n - m, sfx[i])) {
            return true;
        }
    }
    return false;
}

bool cfg_get_str(const char *key, char *out, size_t len)
{
    if (len) {
        out[0] = 0;
    }
    esp_err_t e = ESP_ERR_NVS_NOT_FOUND;
    if (s_nvs) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        size_t n = len;
        e = nvs_get_str(s_nvs, key, out, &n);
        xSemaphoreGive(s_lock);
    }
    if (e == ESP_OK) {
        return true;
    }
    if (len) {
        out[0] = 0;
    }
    /* Not stored by the app (or its NVS is unavailable): the launcher's value, if it shares one. */
    return e == ESP_ERR_NVS_NOT_FOUND && cfg_get_shared(key, out, len);
}

esp_err_t cfg_get_str_ex(const char *key, char *buf, size_t cap, size_t *needed)
{
    if (!buf) {
        cap = 0;
    }
    if (cap) {
        buf[0] = 0;
    }
    esp_err_t e = ESP_ERR_NVS_NOT_FOUND;
    size_t n = cap;
    if (s_nvs) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        e = nvs_get_str(s_nvs, key, cap ? buf : NULL, &n);
        if (e == ESP_ERR_NVS_INVALID_LENGTH) {
            n = 0;
            e = nvs_get_str(s_nvs, key, NULL, &n);      /* the stored length */
            if (e == ESP_OK) {
                e = ESP_ERR_NVS_INVALID_LENGTH;
            }
        }
        xSemaphoreGive(s_lock);
    }
    if (e == ESP_OK) {
        if (needed) {
            *needed = n;
        }
        if (cap && n > cap) {
            return ESP_ERR_INVALID_SIZE;
        }
        return ESP_OK;
    }
    if (cap) {
        buf[0] = 0;
    }
    if (e == ESP_ERR_NVS_INVALID_LENGTH) {
        if (needed) {
            *needed = n;
        }
        return ESP_ERR_INVALID_SIZE;
    }
    if (e != ESP_ERR_NVS_NOT_FOUND) {
        return e;
    }
    /* Not stored by the app (or its NVS is unavailable): the launcher's value, if it shares one. */
    size_t pos = 0;
    const char *k, *v;
    while (sn_shared_next(s_shared, s_shared_len, &pos, &k, &v)) {
        if (!strcmp(k, key)) {
            size_t m = strlen(v) + 1;
            if (needed) {
                *needed = m;
            }
            if (m > cap && cap) {
                return ESP_ERR_INVALID_SIZE;
            }
            if (cap) {
                memcpy(buf, v, m);
            }
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

int32_t cfg_get_int(const char *key, int32_t def)
{
    char buf[16];
    if (!cfg_get_str(key, buf, sizeof(buf)) || !buf[0]) {
        return def;
    }
    /* Decimal, or hex with "0x": a leading zero is not octal ("030" is 30, "08" is 8). */
    char *end;
    bool hex = (buf[0] == '0' && (buf[1] == 'x' || buf[1] == 'X')) ||
               ((buf[0] == '-' || buf[0] == '+') && buf[1] == '0' && (buf[2] == 'x' || buf[2] == 'X'));
    long v = strtol(buf, &end, hex ? 16 : 10);
    return (*end || end == buf) ? def : (int32_t)v;
}

esp_err_t cfg_set_str(const char *key, const char *val)
{
    if (!s_nvs) {
        return ESP_ERR_INVALID_STATE;
    }
    if (strlen(key) > NVS_KEY_NAME_MAX_SIZE - 1) {
        return ESP_ERR_INVALID_ARG;     /* NVS would refuse it */
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t e = nvs_set_str(s_nvs, key, val);
    if (e == ESP_OK) {
        e = nvs_commit(s_nvs);
    }
    xSemaphoreGive(s_lock);
    return e;
}

esp_err_t cfg_set_int(const char *key, int32_t val)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%ld", (long)val);
    return cfg_set_str(key, buf);
}

esp_err_t cfg_erase(const char *key)
{
    if (!s_nvs) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t e = nvs_erase_key(s_nvs, key);
    if (e == ESP_ERR_NVS_NOT_FOUND) {
        e = ESP_OK;                     /* already gone: erasing twice, or a key never set, is no error */
    } else if (e == ESP_OK) {
        e = nvs_commit(s_nvs);
    }
    xSemaphoreGive(s_lock);
    return e;
}

void cfg_foreach_shared(cfg_iter_fn_t fn, void *arg)
{
    size_t pos = 0;
    const char *k, *v;
    while (sn_shared_next(s_shared, s_shared_len, &pos, &k, &v)) {
        if (!own_has(k)) {
            fn(k, v, arg);
        }
    }
}

void cfg_foreach_ex(cfg_iter_ex_fn_t fn, void *arg)
{
    nvs_iterator_t it = NULL;
    if (!s_nvs || nvs_entry_find(NVS_DEFAULT_PART_NAME, NS, NVS_TYPE_STR, &it) != ESP_OK) {
        return;
    }
    do {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        char val[128];
        size_t needed = 0;
        /* The app's own value only: the shared ones come from cfg_foreach_shared(). */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        size_t n = sizeof(val);
        esp_err_t e = nvs_get_str(s_nvs, info.key, val, &n);
        if (e == ESP_ERR_NVS_INVALID_LENGTH) {
            n = 0;
            e = nvs_get_str(s_nvs, info.key, NULL, &n);
            val[0] = 0;
        }
        xSemaphoreGive(s_lock);
        if (e != ESP_OK) {
            val[0] = 0;
        } else {
            needed = n;
        }
        fn(info.key, val, needed, arg);
    } while (nvs_entry_next(&it) == ESP_OK);
    nvs_release_iterator(it);
}

typedef struct {
    cfg_iter_fn_t fn;
    void *arg;
} foreach_adapt_t;

static void foreach_adapt(const char *key, const char *val, size_t needed, void *arg)
{
    foreach_adapt_t *a = arg;
    a->fn(key, needed > 128 ? CFG_LONG_VALUE : val, a->arg);
}

void cfg_foreach(cfg_iter_fn_t fn, void *arg)
{
    foreach_adapt_t a = {fn, arg};
    cfg_foreach_ex(foreach_adapt, &a);
}
