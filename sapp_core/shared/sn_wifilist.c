/* Saved Wi-Fi networks: the list, its block and which network to try (sn_wifilist.h). */
#include <stdio.h>
#include <string.h>
#include "sn_shared.h"
#include "sn_wifilist.h"

void sn_wifilist_wipe(sn_wifilist_t *l)
{
    volatile uint8_t *v = (volatile uint8_t *)l;
    for (size_t i = 0; i < sizeof(*l); i++) {
        v[i] = 0;
    }
}

int sn_wifilist_encode(const sn_wifilist_t *l, uint8_t *out, size_t cap, int *left_out)
{
    char key[3 * SN_WIFI_MAX][SN_SHARED_KEY_MAX + 1];
    sn_shared_kv_t kv[3 * SN_WIFI_MAX];
    int upto[SN_WIFI_MAX + 1];      /* pairs of the first i networks */
    int n = l && l->n > 0 ? (l->n < SN_WIFI_MAX ? l->n : SN_WIFI_MAX) : 0, k = 0;
    upto[0] = 0;
    for (int i = 0; i < n; i++) {
        const sn_wifi_net_t *w = &l->net[i];
        const char *const val[3] = {w->ssid, w->pass, "1"};
        static const char *const name[3] = {"ssid", "pass", "hid"};
        const bool use[3] = {true, w->pass[0] != 0, w->hidden};
        for (int f = 0; f < 3; f++) {
            if (use[f]) {
                snprintf(key[k], sizeof(key[k]), "wn%d_%s", i, name[f]);
                kv[k].key = key[k];
                kv[k].val = val[f];
                k++;
            }
        }
        upto[i + 1] = k;
    }
    int fit = n, len = -1;
    while ((len = sn_shared_encode(kv, upto[fit], out, cap)) < 0 && fit > 0) {
        fit--;
    }
    if (left_out) {
        *left_out = n - fit;
    }
    return len;
}

/* "wn3_pass": 3, and the part after the "_". -1: another key. */
static int key_net(const char *k, const char **field)
{
    if (k[0] != 'w' || k[1] != 'n' || k[2] < '0' || k[2] >= '0' + SN_WIFI_MAX || k[3] != '_') {
        return -1;
    }
    *field = k + 4;
    return k[2] - '0';
}

/* False when it does not fit. */
static bool put(char *out, size_t cap, const char *v)
{
    size_t n = strlen(v);
    if (n >= cap) {
        return false;
    }
    memcpy(out, v, n + 1);
    return true;
}

bool sn_wifilist_decode(const uint8_t *blob, size_t len, sn_wifilist_t *l)
{
    sn_wifilist_wipe(l);
    if (!sn_shared_valid(blob, len)) {
        return false;
    }
    bool bad[SN_WIFI_MAX] = {false};
    size_t pos = 0;
    const char *k, *v, *f;
    while (sn_shared_next(blob, len, &pos, &k, &v)) {
        int i = key_net(k, &f);
        if (i < 0) {
            continue;
        }
        sn_wifi_net_t *w = &l->net[i];
        if (!strcmp(f, "ssid")) {
            bad[i] |= !put(w->ssid, sizeof(w->ssid), v);
        } else if (!strcmp(f, "pass")) {
            bad[i] |= !put(w->pass, sizeof(w->pass), v);
        } else if (!strcmp(f, "hid")) {
            w->hidden = !strcmp(v, "1");
        } else if (!strcmp(f, "sec")) {
            bad[i] = true;      /* no way to sign in but a password is known here yet */
        }
    }
    for (int i = 0; i < SN_WIFI_MAX; i++) {
        if (!bad[i] && l->net[i].ssid[0] && sn_wifilist_find(l, l->net[i].ssid) < 0) {
            if (l->n != i) {
                l->net[l->n] = l->net[i];
            }
            l->n++;
        }
    }
    for (int i = l->n; i < SN_WIFI_MAX; i++) {
        l->net[i] = (sn_wifi_net_t){0};
    }
    return true;
}

int sn_wifilist_find(const sn_wifilist_t *l, const char *ssid)
{
    for (int i = 0; ssid && ssid[0] && i < l->n; i++) {
        if (!strcmp(l->net[i].ssid, ssid)) {
            return i;
        }
    }
    return -1;
}

static void take_out(sn_wifilist_t *l, int i)
{
    memmove(&l->net[i], &l->net[i + 1], (size_t)(l->n - 1 - i) * sizeof(l->net[0]));
    l->net[--l->n] = (sn_wifi_net_t){0};
}

bool sn_wifilist_put(sn_wifilist_t *l, const char *ssid, const char *pass, bool hidden, char dropped[SN_WIFI_SSID_LEN])
{
    sn_wifi_net_t w = {.hidden = hidden};
    if (dropped) {
        dropped[0] = 0;
    }
    /* Copied first: the caller's strings may be in the list. */
    if (!ssid || !ssid[0] || !put(w.ssid, sizeof(w.ssid), ssid) || !put(w.pass, sizeof(w.pass), pass ? pass : "")) {
        return false;
    }
    int i = sn_wifilist_find(l, w.ssid);
    if (i < 0 && l->n == SN_WIFI_MAX) {
        i = SN_WIFI_MAX - 1;
        if (dropped) {
            memcpy(dropped, l->net[i].ssid, SN_WIFI_SSID_LEN);
        }
    }
    if (i >= 0) {
        take_out(l, i);
    }
    memmove(&l->net[1], &l->net[0], (size_t)l->n * sizeof(l->net[0]));
    l->net[0] = w;
    l->n++;
    return true;
}

bool sn_wifilist_remove(sn_wifilist_t *l, const char *ssid)
{
    int i = sn_wifilist_find(l, ssid);
    if (i >= 0) {
        take_out(l, i);
    }
    return i >= 0;
}

bool sn_wifilist_reconcile(sn_wifilist_t *l, const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0]) {
        bool had = l->n > 0;
        sn_wifilist_wipe(l);
        return had;
    }
    int i = sn_wifilist_find(l, ssid);
    if (i == 0 && !strcmp(l->net[0].pass, pass ? pass : "")) {
        return false;
    }
    return sn_wifilist_put(l, ssid, pass, i >= 0 && l->net[i].hidden, NULL);
}

int sn_wifilist_order(const sn_wifilist_t *l, const sn_wifi_seen_t *seen, int n_seen, uint8_t order[SN_WIFI_MAX])
{
    int rank[SN_WIFI_MAX], n = 0;       /* 0 near, 1 weak, 2 hidden and not seen, 3 not here */
    for (int i = 0; i < l->n; i++) {
        rank[i] = l->net[i].hidden ? 2 : 3;
        for (int s = 0; s < n_seen; s++) {
            if (!strcmp(seen[s].ssid, l->net[i].ssid)) {
                int r = seen[s].rssi >= SN_WIFI_NEAR_DBM ? 0 : 1;
                rank[i] = r < rank[i] ? r : rank[i];
            }
        }
    }
    for (int r = 0; r < 3; r++) {
        for (int i = 0; i < l->n; i++) {
            if (rank[i] == r) {
                order[n++] = (uint8_t)i;
            }
        }
    }
    return n;
}
