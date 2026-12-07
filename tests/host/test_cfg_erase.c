/* cfg_erase(): an absent key is ESP_OK (v0.22.0); other errors pass through. sapp_core/settings.c
 * runs on the PC against a one-key fake of the nvs calls. */
#include <string.h>
#include "t.h"
#include "sapp_settings.h"
#include "nvs.h"

static char s_key[16], s_val[32];
static int s_have, s_commits, s_erase_err, s_commit_err;

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *h) { (void)ns; (void)mode; *h = 1; return ESP_OK; }
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *len)
{
    (void)h;
    if (!s_have || strcmp(key, s_key)) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (out && *len > strlen(s_val)) {
        strcpy(out, s_val);
    }
    *len = strlen(s_val) + 1;
    return ESP_OK;
}
esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *val)
{
    (void)h;
    strcpy(s_key, key);
    strcpy(s_val, val);
    s_have = 1;
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key)
{
    (void)h;
    if (s_erase_err) {
        return s_erase_err;
    }
    if (!s_have || strcmp(key, s_key)) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    s_have = 0;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; s_commits++; return s_commit_err; }
esp_err_t nvs_entry_find(const char *p, const char *n, int t, nvs_iterator_t *it) { (void)p; (void)n; (void)t; *it = NULL; return ESP_FAIL; }
esp_err_t nvs_entry_next(nvs_iterator_t *it) { (void)it; return ESP_FAIL; }
esp_err_t nvs_entry_info(nvs_iterator_t it, nvs_entry_info_t *i) { (void)it; (void)i; return ESP_FAIL; }
void nvs_release_iterator(nvs_iterator_t it) { (void)it; }

int main(void)
{
    char out[32];
    /* Before cfg_init() the settings are unavailable: still an error. */
    CHECK(cfg_erase("k") == ESP_ERR_INVALID_STATE);
    CHECK(cfg_init() == ESP_OK);

    /* A key that was never set: OK, nothing committed. */
    CHECK(cfg_erase("never_set") == ESP_OK);
    CHECK(s_commits == 0);

    /* A stored key: removed once, then erasing again is OK too. */
    CHECK(cfg_set_str("wifi_x", "v") == ESP_OK);
    CHECK(cfg_get_str("wifi_x", out, sizeof(out)) && !strcmp(out, "v"));
    int c = s_commits;
    CHECK(cfg_erase("wifi_x") == ESP_OK);
    CHECK(s_commits == c + 1);
    CHECK(!cfg_get_str("wifi_x", out, sizeof(out)));
    CHECK(cfg_erase("wifi_x") == ESP_OK);
    CHECK(s_commits == c + 1);

    /* Other errors still come back. */
    CHECK(cfg_set_str("k2", "v") == ESP_OK);
    s_erase_err = ESP_ERR_NVS_INVALID_HANDLE;
    CHECK(cfg_erase("k2") == ESP_ERR_NVS_INVALID_HANDLE);
    s_erase_err = 0;
    s_commit_err = ESP_FAIL;
    CHECK(cfg_erase("k2") == ESP_FAIL);
    s_commit_err = 0;
    return DONE();
}
