/* App handoff, the app's side (sapp_handoff.h; format in shared/sn_handoff.h). */
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "sapp.h"
#include "sapp_handoff.h"
#include "sn_handoff.h"

static const char *TAG = "handoff";
static sn_handoff_t *s_got;         /* the delivery this app was started with, or NULL */

static const esp_partition_t *mailbox(void)
{
    const esp_partition_t *p =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, SN_HANDOFF_LABEL);
    return p && p->size >= SN_HANDOFF_SIZE ? p : NULL;
}

static void *psram_alloc(size_t n)
{
    void *b = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return b ? b : malloc(n);
}

/* sapp_init(): take what the launcher left in the mailbox, then erase it so it is read once. */
void handoff_load(void)
{
    const esp_partition_t *p = mailbox();
    uint8_t hdr[SN_SHARED_HDR];
    if (!p || esp_partition_read(p, 0, hdr, sizeof(hdr)) != ESP_OK || sn_handoff_blank(hdr, sizeof(hdr))) {
        return;
    }
    size_t len = sn_shared_block_len(hdr, sizeof(hdr));
    uint8_t *b = len ? psram_alloc(len) : NULL;
    sn_handoff_t *h = psram_alloc(sizeof(*h));
    sn_handoff_kind_t kind = SN_HANDOFF_NONE;
    if (b && h && esp_partition_read(p, 0, b, len) == ESP_OK) {
        kind = sn_handoff_parse(b, len, h);
    }
    const char *self = esp_app_get_description()->project_name;
    if (kind == SN_HANDOFF_DELIVERY && !strcmp(h->app, self)) {
        ESP_LOGI(TAG, "started by %s with an argument of %u bytes", h->from[0] ? h->from : "another app",
                 (unsigned)strlen(h->arg));
        s_got = h;
        h = NULL;
    } else {
        ESP_LOGW(TAG, "mailbox held %s: erased", kind == SN_HANDOFF_DELIVERY ? "another app's handoff"
                                                 : kind == SN_HANDOFF_REQUEST ? "an unsent request"
                                                                              : "no handoff");
    }
    free(b);
    free(h);
    esp_partition_erase_range(p, 0, p->size);
}

bool sapp_handoff_available(void)
{
    return mailbox() != NULL;
}

void sapp_exit_begin(void);     /* sapp.c */

static esp_err_t write_request(const char *app, const char *arg, bool leaving)
{
    if (!app || !app[0] || strlen(app) > SAPP_HANDOFF_MAX || (arg && strlen(arg) > SAPP_HANDOFF_MAX)) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_partition_t *p = mailbox();
    if (!p) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    uint8_t *want = psram_alloc(2 * SN_HANDOFF_SIZE);
    if (!want) {
        return ESP_ERR_NO_MEM;
    }
    uint8_t *have = want + SN_HANDOFF_SIZE;
    int len = sn_handoff_request(app, arg, want, SN_HANDOFF_SIZE);
    if (len <= 0) {
        free(want);
        return ESP_ERR_INVALID_ARG;
    }
    if (leaving) {
        sapp_exit_begin();          /* the first flash write of this way out */
    }
    esp_err_t err = esp_partition_erase_range(p, 0, p->size);
    if (err == ESP_OK) {
        err = esp_partition_write(p, 0, want, (size_t)len);
    }
    if (err == ESP_OK && (esp_partition_read(p, 0, have, (size_t)len) != ESP_OK || memcmp(want, have, (size_t)len))) {
        err = ESP_FAIL;
    }
    free(want);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "writing the handoff failed: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "asking the launcher to start %s", app);
    return ESP_OK;
}

/* Write the request only. The app may go on running: Timelapse uses this before it powers the Tab5 off. */
esp_err_t handoff_write(const char *app, const char *arg)
{
    return write_request(app, arg, false);
}

/* Write the request; the caller then returns to the launcher (cmds_core.c replies in between), also after ESP_FAIL:
 * the camera has stopped for good by then. After any other error nothing has happened and the app goes on. */
esp_err_t handoff_write_leaving(const char *app, const char *arg)
{
    return write_request(app, arg, true);
}

esp_err_t sapp_handoff(const char *app, const char *arg)
{
    esp_err_t err = handoff_write_leaving(app, arg);
    if (err == ESP_OK || err == ESP_FAIL) {
        sapp_return_to_launcher();
    }
    return err;
}

bool sapp_handoff_arg(char *arg, size_t arg_len, char *from, size_t from_len)
{
    if (arg && arg_len) {
        strlcpy(arg, s_got ? s_got->arg : "", arg_len);
    }
    if (from && from_len) {
        strlcpy(from, s_got ? s_got->from : "", from_len);
    }
    return s_got != NULL;
}
