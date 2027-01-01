/* The saved networks in the launcher's settings: a power cut after every single write, and writes that fail. */
#include <stdio.h>
#include <string.h>
#include "sn_shared.h"
#include "sn_wifistore.h"
#include "t.h"

/* Settings where each write happens whole or not at all, as in NVS. */
typedef struct {
    struct { char key[16], val[80]; bool there; } e[3];
    uint8_t list[SN_WIFI_SIZE];
    size_t len;
    bool has_list;
} flash_t;
static flash_t F;
static int s_left;          /* writes until the power goes; -1: never */
static int s_fail;          /* this write fails, the later ones work; -1: none */
static int s_writes;

static bool may_write(void)
{
    int n = s_writes++;
    if (n == s_fail) {
        return false;
    }
    if (!s_left) {
        return false;
    }
    s_left -= s_left > 0;
    return true;
}
static int slot(const char *key)
{
    static const char *const k[] = {"wifi_ssid", "wifi_pass", SN_WIFISTORE_MARK};
    for (int i = 0; i < 3; i++) {
        if (!strcmp(key, k[i])) {
            return i;
        }
    }
    CHECK(!"a known key");
    return 0;
}
static bool list_get(void *c, uint8_t *b, size_t *n)
{
    (void)c;
    CHECK(*n >= F.len);
    memcpy(b, F.list, F.len);
    *n = F.len;
    return F.has_list;
}
static bool list_put(void *c, const uint8_t *b, size_t n)
{
    (void)c;
    if (!may_write()) {
        return false;
    }
    memcpy(F.list, b, n);
    F.len = n;
    return F.has_list = true;
}
static bool str_get(void *c, const char *key, char *out, size_t cap)
{
    (void)c;
    int i = slot(key);
    out[0] = 0;
    if (F.e[i].there) {
        snprintf(out, cap, "%s", F.e[i].val);
    }
    return F.e[i].there;
}
static bool str_put(void *c, const char *key, const char *val)
{
    (void)c;
    int i = slot(key);
    if (!may_write()) {
        return false;
    }
    F.e[i].there = val;
    snprintf(F.e[i].val, sizeof(F.e[i].val), "%s", val ? val : "");
    return true;
}
static const sn_wifistore_t IO = {.list_get = list_get, .list_put = list_put, .str_get = str_get, .str_put = str_put};
static uint8_t s_block[SN_WIFI_SIZE];

/* An older launcher saves one network, or forgets it. */
static void old_launcher(const char *ssid, const char *pass)
{
    s_left = s_fail = -1;
    str_put(NULL, "wifi_ssid", ssid);
    str_put(NULL, "wifi_pass", pass);
}

static void start(sn_wifilist_t *l)
{
    bool cleared;
    s_left = s_fail = -1;
    CHECK(sn_wifistore_start(&IO, s_block, l, &cleared));
}

static bool equal(const sn_wifilist_t *a, const sn_wifilist_t *b)
{
    bool eq = a->n == b->n;
    for (int i = 0; eq && i < a->n; i++) {
        eq = !strcmp(a->net[i].ssid, b->net[i].ssid) && !strcmp(a->net[i].pass, b->net[i].pass) && a->net[i].hidden == b->net[i].hidden;
    }
    return eq;
}

static void check_pair(const sn_wifilist_t *l)
{
    int i = sn_wifilist_first(l);
    CHECK(F.e[0].there == (i >= 0) && F.e[1].there == (i >= 0) && !F.e[2].there);
    CHECK(i < 0 || (!strcmp(F.e[0].val, l->net[i].ssid) && !strcmp(F.e[1].val, l->net[i].pass)));
}

enum { ADD, ADD_NEW_PASS, USE_OTHER, FORGET_FIRST, FORGET_OTHER, FORGET_ALL, SEEN, OPS };

static void change(sn_wifilist_t *l, int op)
{
    switch (op) {
    case ADD: sn_wifilist_put(l, "new", "password9", true, NULL); break;
    case ADD_NEW_PASS: sn_wifilist_put(l, "home", "changed11", false, NULL); break;
    case USE_OTHER: sn_wifilist_put(l, "work", "password2", false, NULL); break;
    case FORGET_FIRST: sn_wifilist_remove(l, l->net[0].ssid); break;
    case FORGET_OTHER: sn_wifilist_remove(l, "cafe"); break;
    case FORGET_ALL: sn_wifilist_wipe(l); break;
    case SEEN: l->net[0].hidden = !l->net[0].hidden; break;
    }
}

static void test_cut(int networks)
{
    static sn_wifilist_t before, after, now;
    for (int op = 0; op < OPS; op++) {
        for (int how = 0; how < 2; how++) {             /* 0: the power goes; 1: one write fails */
            for (int k = 0, done = 0; !done; k++) {
                memset(&F, 0, sizeof(F));
                start(&before);
                CHECK(before.n == 0);
                static const char *const names[] = {"cafe", "work", "home"};
                for (int i = 3 - networks; i < 3; i++) {
                    sn_wifilist_put(&before, names[i], i == 0 ? "" : i == 1 ? "password2" : "password3", i == 1, NULL);
                }
                CHECK(sn_wifistore_save(&IO, s_block, &before));
                after = before;
                if (!before.n && op != ADD && op != ADD_NEW_PASS && op != USE_OTHER) {
                    break;
                }
                change(&after, op);
                s_writes = 0;
                s_left = how ? -1 : k;
                s_fail = how ? k : -1;
                bool ok = sn_wifistore_save(&IO, s_block, &after);
                done = ok && s_writes <= k;             /* the cut came after the last write */
                CHECK(ok == (s_writes <= k));
                start(&now);
                CHECK(equal(&now, &before) || equal(&now, &after));
                CHECK(!ok || equal(&now, &after));
                check_pair(&now);
                start(&now);                            /* and nothing more changes */
                CHECK(equal(&now, &before) || equal(&now, &after));
                CHECK(k < 20);
            }
        }
    }
}

/* The start itself can be cut, as often as it likes. */
static void test_cut_start(void)
{
    static sn_wifilist_t l, now;
    bool cleared;
    for (int first = 0; first < 5; first++) {
        for (int again = 0; again < 5; again++) {
            memset(&F, 0, sizeof(F));
            start(&l);
            sn_wifilist_put(&l, "home", "password3", false, NULL);
            CHECK(sn_wifistore_save(&IO, s_block, &l));
            sn_wifilist_put(&l, "work", "password2", false, NULL);
            s_left = first;
            sn_wifistore_save(&IO, s_block, &l);
            s_left = again;
            sn_wifistore_start(&IO, s_block, &now, &cleared);
            CHECK(!cleared);
            start(&now);
            CHECK(now.n == 1 || now.n == 2);
            check_pair(&now);
        }
    }
}

/* Update, back, and forward again. */
static void test_older_launcher(void)
{
    static sn_wifilist_t l;
    bool cleared;
    for (int k = 0; k < 4; k++) {                       /* the first start after the update, cut after each write */
        memset(&F, 0, sizeof(F));
        old_launcher("home", "password3");
        s_left = k;
        sn_wifistore_start(&IO, s_block, &l, &cleared);
        start(&l);
        CHECK(l.n == 1 && !strcmp(l.net[0].ssid, "home") && !strcmp(l.net[0].pass, "password3"));
        check_pair(&l);
    }
    sn_wifilist_put(&l, "work", "password2", false, NULL);
    CHECK(sn_wifistore_save(&IO, s_block, &l));
    old_launcher("hotel", "password4");
    start(&l);
    CHECK(l.n == 3 && !strcmp(l.net[0].ssid, "hotel"));
    check_pair(&l);
    old_launcher(NULL, NULL);
    s_left = s_fail = -1;
    CHECK(sn_wifistore_start(&IO, s_block, &l, &cleared) && cleared && l.n == 0);
    check_pair(&l);
    for (size_t i = SN_SHARED_HDR; i < F.len; i++) {
        CHECK(!"an empty list holds nothing");
    }
}

/* A later launcher's Enterprise network, used last: the pair names the first one with a password. */
static void test_foreign_first(void)
{
    static sn_wifilist_t l;
    memset(&F, 0, sizeof(F));
    sn_shared_kv_t kv[] = {{"wn0_ssid", "office"}, {"wn0_sec", "eap"}, {"wn1_ssid", "home"}, {"wn1_pass", "password3"}};
    F.len = (size_t)sn_shared_encode(kv, 4, F.list, sizeof(F.list));
    F.has_list = true;
    old_launcher("home", "password3");
    start(&l);
    CHECK(l.n == 2 && l.net[0].foreign);
    check_pair(&l);
    F.len = (size_t)sn_shared_encode(kv, 2, F.list, sizeof(F.list));
    old_launcher(NULL, NULL);
    start(&l);
    CHECK(l.n == 1);                                    /* no pair before either: that is no "forgotten" */
}

int main(void)
{
    for (int n = 0; n <= 3; n++) {
        test_cut(n);
    }
    test_cut_start();
    test_older_launcher();
    test_foreign_first();
    return DONE();
}
