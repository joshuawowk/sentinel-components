/* cfg_get_str_ex(), cfg_foreach() and cfg_foreach_ex(): a value longer than the caller's buffer is
 * told from an absent key (issue 115). settings.c runs on the PC against a fake of the nvs calls
 * that, like NVS, refuses a short buffer with ESP_ERR_NVS_INVALID_LENGTH and gives the length for a
 * NULL buffer. */
#include <string.h>
#include "t.h"
#include "sapp_settings.h"
#include "nvs.h"

#define MAXK 4
static char s_key[MAXK][16], s_val[MAXK][256];
static int s_n, s_iter;

static int find(const char *key)
{
    for (int i = 0; i < s_n; i++) {
        if (!strcmp(s_key[i], key)) {
            return i;
        }
    }
    return -1;
}

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *h) { (void)ns; (void)mode; *h = 1; return ESP_OK; }
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *len)
{
    (void)h;
    int i = find(key);
    if (i < 0) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    size_t need = strlen(s_val[i]) + 1;
    if (out && *len < need) {
        *len = need;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    if (out) {
        memcpy(out, s_val[i], need);
    }
    *len = need;
    return ESP_OK;
}
esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *val)
{
    (void)h;
    int i = find(key);
    if (i < 0) {
        i = s_n++;
        strcpy(s_key[i], key);
    }
    strcpy(s_val[i], val);
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key) { (void)h; (void)key; return ESP_FAIL; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
esp_err_t nvs_entry_find(const char *p, const char *n, int t, nvs_iterator_t *it)
{
    (void)p; (void)n; (void)t;
    s_iter = 0;
    *it = NULL;
    return s_n ? ESP_OK : ESP_FAIL;
}
esp_err_t nvs_entry_next(nvs_iterator_t *it) { (void)it; return ++s_iter < s_n ? ESP_OK : ESP_FAIL; }
esp_err_t nvs_entry_info(nvs_iterator_t it, nvs_entry_info_t *i)
{
    (void)it;
    strcpy(i->key, s_key[s_iter]);
    return ESP_OK;
}
void nvs_release_iterator(nvs_iterator_t it) { (void)it; }

typedef struct { int n; char key[4][16]; char val[4][256]; size_t needed[4]; } seen_t;
static void on_item(const char *key, const char *val, void *arg)
{
    seen_t *s = arg;
    strcpy(s->key[s->n], key);
    strcpy(s->val[s->n], val);
    s->n++;
}
static void on_item_ex(const char *key, const char *val, size_t needed, void *arg)
{
    seen_t *s = arg;
    s->needed[s->n] = needed;
    on_item(key, val, arg);
}

int main(void)
{
    char buf[16], big[256];
    size_t need = 99;
    CHECK(cfg_init() == ESP_OK);

    /* Absent. */
    CHECK(cfg_get_str_ex("nokey", buf, sizeof(buf), &need) == ESP_ERR_NOT_FOUND);
    CHECK(buf[0] == 0);
    CHECK(!cfg_get_str("nokey", buf, sizeof(buf)));

    /* Fits exactly: 15 characters in a 16-byte buffer. */
    CHECK(cfg_set_str("exact", "123456789012345") == ESP_OK);
    CHECK(cfg_get_str_ex("exact", buf, sizeof(buf), &need) == ESP_OK);
    CHECK(need == 16 && !strcmp(buf, "123456789012345"));
    CHECK(cfg_get_str("exact", buf, sizeof(buf)) && !strcmp(buf, "123456789012345"));

    /* One too long: 16 characters. */
    CHECK(cfg_set_str("onelong", "1234567890123456") == ESP_OK);
    need = 0;
    CHECK(cfg_get_str_ex("onelong", buf, sizeof(buf), &need) == ESP_ERR_INVALID_SIZE);
    CHECK(need == 17 && buf[0] == 0);
    CHECK(!cfg_get_str("onelong", buf, sizeof(buf)));    /* cfg_get_str(): same as absent */
    CHECK(cfg_get_str_ex("onelong", buf, sizeof(buf), NULL) == ESP_ERR_INVALID_SIZE);

    /* Length query: NULL buffer, cap 0. */
    need = 0;
    CHECK(cfg_get_str_ex("onelong", NULL, 0, &need) == ESP_OK && need == 17);
    need = 0;
    CHECK(cfg_get_str_ex("exact", NULL, 0, &need) == ESP_OK && need == 16);
    CHECK(cfg_get_str_ex("nokey", NULL, 0, &need) == ESP_ERR_NOT_FOUND);

    /* foreach over a 200-byte value, a short one and an empty one. */
    memset(big, 'x', 200);
    big[200] = 0;
    CHECK(cfg_set_str("big", big) == ESP_OK);
    CHECK(cfg_set_str("empty", "") == ESP_OK);
    seen_t s = {0};
    cfg_foreach(on_item, &s);
    CHECK(s.n == 4);
    for (int i = 0; i < s.n; i++) {
        if (!strcmp(s.key[i], "big")) {
            CHECK(!strcmp(s.val[i], CFG_LONG_VALUE) && s.val[i][0]);
        } else if (!strcmp(s.key[i], "exact")) {
            CHECK(!strcmp(s.val[i], "123456789012345"));
        } else if (!strcmp(s.key[i], "empty")) {
            CHECK(!s.val[i][0]);
        }
    }
    memset(&s, 0, sizeof(s));
    cfg_foreach_ex(on_item_ex, &s);
    CHECK(s.n == 4);
    for (int i = 0; i < s.n; i++) {
        if (!strcmp(s.key[i], "big")) {
            CHECK(s.needed[i] == 201 && !s.val[i][0]);
        } else if (!strcmp(s.key[i], "exact")) {
            CHECK(s.needed[i] == 16);
        } else if (!strcmp(s.key[i], "empty")) {
            CHECK(s.needed[i] == 1);
        }
    }
    /* The 200-byte value read through a big enough buffer. */
    CHECK(cfg_get_str_ex("big", big, sizeof(big), &need) == ESP_OK && need == 201 && strlen(big) == 200);
    return DONE();
}
