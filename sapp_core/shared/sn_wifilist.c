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

/* One network's pairs at *at. */
static bool put_net(uint8_t *out, size_t cap, size_t *at, int i, const sn_wifi_net_t *w)
{
    char key[SN_SHARED_KEY_MAX + 1], ip[SN_IP4_TEXT_LEN];
#define KEY(field) (snprintf(key, sizeof(key), "wn%u_%.11s", (unsigned)i % SN_WIFI_MAX, field), key)
    bool ok = sn_shared_put(out, cap, at, KEY("ssid"), w->ssid) &&
              (!w->pass[0] || sn_shared_put(out, cap, at, KEY("pass"), w->pass)) &&
              (!w->hidden || sn_shared_put(out, cap, at, KEY("hid"), "1")) &&
              (!w->ip.bits || sn_shared_put(out, cap, at, KEY("ip"), sn_ip4_format(&w->ip, ip))) &&
              (!w->keep || sn_shared_put(out, cap, at, KEY("keep"), "1"));
    for (size_t p = 0; ok && p < w->more_len;) {
        const char *f = w->more + p, *v = f + strlen(f) + 1;
        ok = sn_shared_put(out, cap, at, KEY(f), v);
        p = (size_t)(v + strlen(v) + 1 - w->more);
    }
#undef KEY
    return ok;
}

int sn_wifilist_encode(const sn_wifilist_t *l, uint8_t *out, size_t cap, int *left_out)
{
    int n = l && l->n > 0 ? (l->n < SN_WIFI_MAX ? l->n : SN_WIFI_MAX) : 0, fit = 0;
    size_t at = SN_SHARED_HDR;
    if (left_out) {
        *left_out = n;
    }
    if (!out || cap < SN_SHARED_HDR) {
        return -1;
    }
    for (; fit < n; fit++) {
        size_t before = at;
        if (!put_net(out, cap, &at, fit, &l->net[fit])) {
            at = before;
            break;
        }
    }
    if (left_out) {
        *left_out = n - fit;
    }
    return sn_shared_finish(out, at);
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
        } else if (!strcmp(f, "keep")) {
            w->keep = !strcmp(v, "1");
        } else if (!strcmp(f, "ip") && sn_ip4_parse(v, &w->ip) == SN_IP4_OK) {
            continue;
        } else if (f[0]) {
            size_t n = strlen(f) + 1 + strlen(v) + 1;
            w->foreign |= !strcmp(f, "sec");        /* no way to sign in but a password is known here yet */
            if (w->more_len + n <= sizeof(w->more)) {
                memcpy(w->more + w->more_len, f, strlen(f) + 1);
                memcpy(w->more + w->more_len + strlen(f) + 1, v, strlen(v) + 1);
                w->more_len = (uint16_t)(w->more_len + n);
            }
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

int sn_wifilist_first(const sn_wifilist_t *l)
{
    for (int i = 0; i < l->n; i++) {
        if (!l->net[i].foreign) {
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

void sn_wifilist_known(sn_wifilist_t *l)
{
    for (int i = l->n - 1; i >= 0; i--) {
        if (l->net[i].foreign) {
            take_out(l, i);
        }
    }
}

bool sn_wifilist_put(sn_wifilist_t *l, const char *ssid, const char *pass, bool hidden, char dropped[SN_WIFI_SSID_LEN])
{
    char name[SN_WIFI_SSID_LEN], pw[SN_WIFI_PASS_LEN];
    if (dropped) {
        dropped[0] = 0;
    }
    /* Copied first: the caller's strings may be in the list. */
    if (!ssid || !ssid[0] || !put(name, sizeof(name), ssid) || !put(pw, sizeof(pw), pass ? pass : "")) {
        return false;
    }
    int i = sn_wifilist_find(l, name);
    bool fresh = i < 0 || l->net[i].foreign;        /* what a foreign one signed in with says nothing about a password */
    if (i < 0 && l->n == SN_WIFI_MAX) {
        i = SN_WIFI_MAX - 1;
        if (dropped) {
            memcpy(dropped, l->net[i].ssid, SN_WIFI_SSID_LEN);
        }
    }
    if (i < 0) {
        i = l->n++;
    }
    /* It goes to the front step by step: the entries are too large for a copy on a small stack. */
    for (; i > 0; i--) {
        uint8_t *x = (uint8_t *)&l->net[i], *y = (uint8_t *)&l->net[i - 1];
        for (size_t k = 0; k < sizeof(l->net[0]); k++) {
            uint8_t t = x[k];
            x[k] = y[k];
            y[k] = t;
        }
    }
    if (fresh) {
        memset(&l->net[0], 0, sizeof(l->net[0]));
    }
    memset(l->net[0].ssid, 0, sizeof(l->net[0].ssid));
    memset(l->net[0].pass, 0, sizeof(l->net[0].pass));
    put(l->net[0].ssid, sizeof(name), name);
    put(l->net[0].pass, sizeof(pw), pw);
    l->net[0].hidden = hidden;
    memset(pw, 0, sizeof(pw));
    __asm__ __volatile__("" ::: "memory");
    return true;
}

/* Forget a kept key of this network. */
static void drop_more(sn_wifi_net_t *w, const char *field)
{
    for (size_t p = 0; p < w->more_len;) {
        size_t n = strlen(w->more + p) + 1;
        n += strlen(w->more + p + n) + 1;
        if (!strcmp(w->more + p, field)) {
            memmove(w->more + p, w->more + p + n, w->more_len - p - n);
            w->more_len = (uint16_t)(w->more_len - n);
        } else {
            p += n;
        }
    }
}

bool sn_wifilist_set_ip(sn_wifilist_t *l, const char *ssid, const sn_ip4_t *ip)
{
    int i = sn_wifilist_find(l, ssid);
    bool on = ip && ip->bits;
    if (i < 0 || (on && sn_ip4_check(ip) != SN_IP4_OK)) {
        return false;
    }
    drop_more(&l->net[i], "ip");        /* one in a format this version can't read */
    sn_ip4_t *was = &l->net[i].ip;
    l->net[i].keep &= on && ip->addr == was->addr && ip->gw == was->gw && ip->bits == was->bits;
    *was = on ? *ip : (sn_ip4_t){0};
    return true;
}

bool sn_wifilist_set_keep(sn_wifilist_t *l, const char *ssid)
{
    int i = sn_wifilist_find(l, ssid);
    if (i >= 0 && l->net[i].ip.bits) {
        l->net[i].keep = true;
    }
    return i >= 0 && l->net[i].keep;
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
        /* With nothing but foreign networks there was no pair before either. */
        bool had = sn_wifilist_first(l) >= 0;
        if (had) {
            sn_wifilist_wipe(l);
        }
        return had;
    }
    int i = sn_wifilist_find(l, ssid);
    if (i >= 0 && i == sn_wifilist_first(l) && !strcmp(l->net[i].pass, pass ? pass : "")) {
        return false;
    }
    return sn_wifilist_put(l, ssid, pass, i >= 0 && l->net[i].hidden, NULL);
}

int sn_wifilist_order(const sn_wifilist_t *l, const sn_wifi_seen_t *seen, int n_seen, uint8_t order[SN_WIFI_MAX])
{
    int rank[SN_WIFI_MAX], n = 0;       /* 0 near, 1 weak, 2 hidden and not seen; 3 more for an open one; 9 not here */
    for (int i = 0; i < l->n; i++) {
        int r = l->net[i].hidden ? 2 : 9;
        for (int s = 0; s < n_seen; s++) {
            if (!strcmp(seen[s].ssid, l->net[i].ssid)) {
                int q = seen[s].rssi >= SN_WIFI_NEAR_DBM ? 0 : 1;
                r = q < r ? q : r;
            }
        }
        rank[i] = l->net[i].foreign ? 9 : r < 9 && !l->net[i].pass[0] ? r + 3 : r;
    }
    for (int r = 0; r < 6; r++) {
        for (int i = 0; i < l->n; i++) {
            if (rank[i] == r) {
                order[n++] = (uint8_t)i;
            }
        }
    }
    return n;
}

static bool was_seen(const char *ssid, const sn_wifi_seen_t *seen, int n_seen)
{
    for (int i = 0; i < n_seen; i++) {
        if (!strcmp(seen[i].ssid, ssid)) {
            return true;
        }
    }
    return false;
}

int sn_wifilist_order_slow(const sn_wifilist_t *l, const sn_wifi_seen_t *seen, int n_seen, const char *slow,
                           uint8_t order[SN_WIFI_MAX])
{
    int m = sn_wifilist_order(l, seen, n_seen, order), at = -1;
    bool other = false;
    for (int i = 0; i < m; i++) {
        if (!strcmp(l->net[order[i]].ssid, slow)) {
            at = i;
        } else {
            other |= was_seen(l->net[order[i]].ssid, seen, n_seen);
        }
    }
    if (!other) {
        return 0;
    }
    if (at >= 0) {
        uint8_t was = order[at];
        memmove(order + at, order + at + 1, (size_t)(m - at - 1));
        order[m - 1] = was;
    }
    return m;
}

bool sn_wifilist_more(const sn_wifilist_t *l, const sn_wifi_seen_t *seen, int n_seen, const uint8_t *order, int m, int i)
{
    while (++i < m) {
        if (was_seen(l->net[order[i]].ssid, seen, n_seen)) {
            return true;
        }
    }
    return false;
}

sn_wifi_act_t sn_wifi_watch(sn_wifi_watch_t *w, int64_t now_ms, bool connecting, bool failed, int tries, bool others)
{
    int state = connecting ? 2 + tries : failed ? 1 : 0;
    if (!state || state != w->state) {
        w->state = state;
        w->since = now_ms;
        return SN_WIFI_WAIT;
    }
    int64_t t = now_ms - w->since;
    sn_wifi_act_t act = !connecting && t >= SN_WIFI_RETRY_MS ? SN_WIFI_RETRY :
                        connecting && others && t >= SN_WIFI_STUCK_MS ? SN_WIFI_GIVE_UP : SN_WIFI_WAIT;
    if (act != SN_WIFI_WAIT) {
        w->since = now_ms;
    }
    return act;
}
