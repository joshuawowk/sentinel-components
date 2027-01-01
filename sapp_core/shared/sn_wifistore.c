/* The saved networks in the launcher's settings (sn_wifistore.h). */
#include <string.h>
#include "sn_wifistore.h"

bool sn_wifistore_read(const sn_wifistore_t *s, uint8_t *block, sn_wifilist_t *l)
{
    size_t n = SN_WIFI_SIZE;
    sn_wifilist_wipe(l);
    return s->list_get(s->ctx, block, &n) && sn_wifilist_decode(block, n, l);
}

static bool same(const sn_wifistore_t *s, const char *key, const char *want)
{
    char v[SN_WIFI_PASS_LEN];
    bool have = s->str_get(s->ctx, key, v, sizeof(v));
    bool eq = want ? have && !strcmp(v, want) : !have;
    memset(v, 0, sizeof(v));
    __asm__ __volatile__("" ::: "memory");
    return eq;
}

/* What the pair has to be; NULLs without a network it may name. */
static void pair_of(const sn_wifilist_t *l, const char **ssid, const char **pass)
{
    int i = sn_wifilist_first(l);
    *ssid = i < 0 ? NULL : l->net[i].ssid;
    *pass = i < 0 ? NULL : l->net[i].pass;
}

static bool pair_right(const sn_wifistore_t *s, const sn_wifilist_t *l)
{
    const char *ssid, *pass;
    pair_of(l, &ssid, &pass);
    return same(s, "wifi_ssid", ssid) && same(s, "wifi_pass", pass);
}

static bool pair_put(const sn_wifistore_t *s, const sn_wifilist_t *l)
{
    const char *ssid, *pass;
    pair_of(l, &ssid, &pass);
    return (same(s, "wifi_ssid", ssid) || s->str_put(s->ctx, "wifi_ssid", ssid)) &&
           (same(s, "wifi_pass", pass) || s->str_put(s->ctx, "wifi_pass", pass));
}

bool sn_wifistore_save(const sn_wifistore_t *s, uint8_t *block, const sn_wifilist_t *l)
{
    int left = 0, len = sn_wifilist_encode(l, block, SN_WIFI_SIZE, &left);
    if (len < 0 || left) {
        return false;
    }
    if (pair_right(s, l)) {
        return s->list_put(s->ctx, block, (size_t)len);     /* one entry: no marker needed */
    }
    return s->str_put(s->ctx, SN_WIFISTORE_MARK, "1") && s->list_put(s->ctx, block, (size_t)len) && pair_put(s, l) &&
           s->str_put(s->ctx, SN_WIFISTORE_MARK, NULL);
}

bool sn_wifistore_start(const sn_wifistore_t *s, uint8_t *block, sn_wifilist_t *l, bool *cleared)
{
    char mark[4], ssid[SN_WIFI_SSID_LEN] = "", pass[SN_WIFI_PASS_LEN] = "";
    bool have = sn_wifistore_read(s, block, l);
    *cleared = false;
    if (s->str_get(s->ctx, SN_WIFISTORE_MARK, mark, sizeof(mark))) {
        if (have) {
            return pair_put(s, l) && s->str_put(s->ctx, SN_WIFISTORE_MARK, NULL);
        }
        /* Cut before there was ever a list: the pair is as it was. */
        if (!s->str_put(s->ctx, SN_WIFISTORE_MARK, NULL)) {
            return false;
        }
    }
    s->str_get(s->ctx, "wifi_ssid", ssid, sizeof(ssid));
    s->str_get(s->ctx, "wifi_pass", pass, sizeof(pass));
    int had = l->n;
    bool change = sn_wifilist_reconcile(l, ssid, pass);
    memset(pass, 0, sizeof(pass));
    __asm__ __volatile__("" ::: "memory");
    *cleared = had > 0 && !l->n;
    return !change || sn_wifistore_save(s, block, l);
}
