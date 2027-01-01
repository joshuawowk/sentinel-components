/* The saved networks: list, block, choice; and which place they fit in (docs/shared-settings.md). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sn_remote.h"
#include "sn_shared.h"
#include "sn_wifilist.h"
#include "t.h"

#define KEYS_MAX 128
static struct {
    sn_shared_kv_t kv[KEYS_MAX];
    char key[KEYS_MAX][16], val[KEYS_MAX][SN_SHARED_VAL_MAX + 1];
    int n;
} S;

static void add(const char *key, int len)
{
    snprintf(S.key[S.n], sizeof(S.key[0]), "%s", key);
    memset(S.val[S.n], 'x', (size_t)len);
    S.val[S.n][len] = 0;
    S.kv[S.n].key = S.key[S.n];
    S.kv[S.n].val = S.val[S.n];
    S.n++;
}

/* The longest values: what the launcher shares today, then the NTP server and the time zone. */
static void add_settings(bool later)
{
    /* The order of build() in the launcher's main/shared.c. */
    add("radio_region", 3);
    add("radio_sold", 1);
    add("c5_flashed", 40);
    add("wifi_ssid", 32);
    add("wifi_pass", 64);
    add("wifi_auto", 11);
    add("tz_h", 11);
    add("bright", 11);
    if (later) {
        add("ntp_server", 64);
        add("tz", 48);
        add("tz_name", 32);
    }
}

static void add_nets(int n, bool ip, int eap)
{
    static const struct { const char *f; int len; } E[] = {{"sec", 3}, {"eap", 8}, {"id", 64}, {"user", 64}, {"ca", 40}, {"dom", 64}};
    char k[16];
    for (int i = 0; i < n; i++) {
#define A(field, len) (snprintf(k, sizeof(k), "wn%u_%.8s", (unsigned)i % 8, field), add(k, len))
        A("ssid", 32);
        A("pass", 64);
        A("hid", 1);
        if (ip) {
            A("keep", 1);
            A("ip", 66);        /* 255.255.255.255/32 and three more addresses */
        }
        for (size_t e = 0; i < eap && e < sizeof(E) / sizeof(E[0]); e++) {
            A(E[e].f, E[e].len);
        }
    }
}

static int size_of(void)
{
    static uint8_t b[SN_SHARED_SIZE];
    return sn_shared_encode(S.kv, S.n, b, sizeof(b));
}

/* The question of where the list lives, answered by the real encoder. */
static void test_where(void)
{
    static uint8_t b[SN_SHARED_SIZE];
    S.n = 0; add_settings(false); int today = size_of();
    S.n = 0; add_settings(true); int later = size_of();
    CHECK(later > 0 && later <= (int)SN_REMOTE_AT);         /* the old block has room for the coming settings */
    S.n = 0; add_settings(false); add_nets(8, false, 0); int one174 = size_of();
    S.n = 0; add_settings(true); add_nets(8, true, 0); int one = size_of();
    CHECK(one > (int)SN_REMOTE_AT && sn_shared_encode(S.kv, S.n, b, SN_REMOTE_AT) == -1);       /* no room beside them */
    S.n = 0; add_settings(true); add_nets(8, true, 2); int one_eap = size_of();
    CHECK(sn_shared_encode(S.kv, S.n, b, SN_REMOTE_AT) == -1);          /* does not fit below web control's record */
    S.n = 0; add_nets(8, false, 0); int own174 = size_of();
    S.n = 0; add_nets(8, true, 0); int own = size_of();
    S.n = 0; add_nets(8, true, 2); int own_eap = size_of();
    S.n = 0; add_nets(8, true, 8); int own_all = size_of();
    CHECK(own_eap > 0 && own_eap <= (int)SN_WIFI_SIZE);
    printf("settings today %d, with NTP and time zone %d (limit %u)\n", today, later, SN_REMOTE_AT);
    printf("one block:  8 networks %d, all of it %d, 2 of them Enterprise %d (limit %u)\n", one174, one, one_eap, SN_REMOTE_AT);
    printf("own sector: 8 networks %d, with addresses %d, 2 of them Enterprise %d, all 8 %d (limit %u)\n", own174, own, own_eap,
           own_all, SN_WIFI_SIZE);
}

/* An overflow leaves out what does not fit, never what came first. */
static void test_fit(void)
{
    static uint8_t b[SN_SHARED_SIZE];
    char v[SN_SHARED_VAL_MAX + 1];
    int left;
    S.n = 0; add_settings(true); add_nets(8, true, 2);
    int n = sn_shared_encode_fit(S.kv, S.n, b, SN_REMOTE_AT, &left);
    CHECK(n > 0 && n <= (int)SN_REMOTE_AT && left > 0);
    int there = 0;
    size_t pos = 0;
    while (sn_shared_next(b, (size_t)n, &pos, NULL, NULL)) {
        there++;
    }
    CHECK(there == S.n - left);                         /* and nothing is lost without being counted */
    for (int i = 0; i < 11; i++) {
        CHECK(sn_shared_get(b, (size_t)n, S.key[i], v, sizeof(v)) && !strcmp(v, S.val[i]));     /* all real settings came first */
    }
    CHECK(sn_shared_get(b, (size_t)n, "radio_region", v, sizeof(v)) && sn_shared_get(b, (size_t)n, "radio_sold", v, sizeof(v)));
    CHECK(sn_shared_get(b, (size_t)n, "wifi_pass", v, sizeof(v)));
    char toolong[SN_SHARED_VAL_MAX + 2];
    memset(toolong, 'x', sizeof(toolong) - 1);
    toolong[sizeof(toolong) - 1] = 0;
    sn_shared_kv_t kv[] = {{"radio_sold", "1"}, {"Bad", "1"}, {"long", toolong}, {NULL, "1"}, {"nov", NULL}, {"tz_h", "1"}};
    n = sn_shared_encode_fit(kv, 6, b, sizeof(b), &left);
    CHECK(left == 4 && sn_shared_get(b, (size_t)n, "radio_sold", v, sizeof(v)) && sn_shared_get(b, (size_t)n, "tz_h", v, sizeof(v)));
    CHECK(sn_shared_encode(kv, 6, b, sizeof(b)) == -1);
    CHECK(sn_shared_encode_fit(kv, 6, b, 11, NULL) == -1);
    CHECK(sn_shared_encode_fit(NULL, 0, b, sizeof(b), NULL) == (int)SN_SHARED_HDR);
}

static void full(sn_wifilist_t *l)
{
    memset(l, 0, sizeof(*l));
    for (int i = 0; i < SN_WIFI_MAX; i++) {
        char s[33], p[65];
        memset(s, 'a' + i, 32);
        memset(p, '0' + i, 64);
        s[32] = p[64] = 0;
        CHECK(sn_wifilist_put(l, s, p, i & 1, NULL));
    }
}

static void test_list(void)
{
    sn_wifilist_t l = {0};
    char d[33];
    CHECK(sn_wifilist_put(&l, "home", "password1", false, d) && !d[0]);
    CHECK(sn_wifilist_put(&l, "work", "password2", true, d) && !d[0]);
    CHECK(l.n == 2 && sn_wifilist_find(&l, "work") == 0 && sn_wifilist_find(&l, "home") == 1);
    CHECK(sn_wifilist_put(&l, l.net[1].ssid, "changed1", false, NULL));     /* a string of the list itself */
    CHECK(l.n == 2 && !strcmp(l.net[0].ssid, "home") && !strcmp(l.net[0].pass, "changed1") && l.net[1].hidden);
    CHECK(!sn_wifilist_put(&l, "", "x", false, NULL) && !sn_wifilist_put(&l, NULL, "x", false, NULL));
    CHECK(!sn_wifilist_put(&l, "123456789012345678901234567890123", "", false, NULL) && l.n == 2);
    CHECK(sn_wifilist_find(&l, "") == -1 && sn_wifilist_find(&l, NULL) == -1);
    CHECK(!sn_wifilist_remove(&l, "none") && sn_wifilist_remove(&l, "home") && l.n == 1 && !strcmp(l.net[0].ssid, "work"));
    CHECK(!l.net[1].ssid[0] && !l.net[1].pass[0]);      /* nothing of it is left behind */

    full(&l);
    CHECK(l.n == SN_WIFI_MAX && l.net[0].ssid[0] == 'h');
    CHECK(sn_wifilist_put(&l, "ninth", "", false, d) && l.n == SN_WIFI_MAX && d[0] == 'a' && strlen(d) == 32);
    CHECK(sn_wifilist_put(&l, "ninth", "password9", false, d) && !d[0] && l.n == SN_WIFI_MAX);
}

static void test_block(void)
{
    static uint8_t b[SN_WIFI_SIZE];
    sn_wifilist_t l, m;
    int left;
    full(&l);
    int n = sn_wifilist_encode(&l, b, sizeof(b), &left);
    CHECK(n > 0 && left == 0 && sn_wifilist_decode(b, sizeof(b), &m) && !memcmp(&l, &m, sizeof(l)));
    CHECK(sn_wifilist_encode(&l, b, 500, &left) > 0 && left > 0);       /* whole networks, the oldest first */
    CHECK(sn_wifilist_decode(b, 500, &m) && m.n == SN_WIFI_MAX - left && !memcmp(l.net, m.net, (size_t)m.n * sizeof(l.net[0])));
    CHECK(sn_wifilist_encode(&l, b, 11, &left) == -1);
    CHECK(sn_wifilist_encode(&(sn_wifilist_t){0}, b, sizeof(b), NULL) == (int)SN_SHARED_HDR);
    CHECK(sn_wifilist_decode(b, sizeof(b), &m) && m.n == 0);
    memset(b, 0xFF, sizeof(b));                     /* erased flash */
    m.n = 3;
    CHECK(!sn_wifilist_decode(b, sizeof(b), &m) && m.n == 0);

    /* Every limit from nothing to all of it: exactly the networks that fit, and the count of the others. */
    for (size_t cap = SN_SHARED_HDR; cap <= (size_t)n; cap += 7) {
        int got = sn_wifilist_encode(&l, b, cap, &left);
        CHECK(got > 0 && (size_t)got <= cap && sn_wifilist_decode(b, cap, &m) && m.n + left == SN_WIFI_MAX);
        CHECK(!memcmp(l.net, m.net, (size_t)m.n * sizeof(l.net[0])));
    }

    /* From a later launcher: keys of its own, another sign-in, holes, the same name twice, values too long for a field. */
    sn_shared_kv_t kv[] = {
        {"wn0_ssid", "office"}, {"wn0_sec", "eap"}, {"wn0_id", "me"}, {"wn1_ssid", "home"}, {"wn1_pass", "password1"},
        {"wn1_ip", "10.0.0.2/24 10.0.0.1"}, {"wn3_pass", "nameless1"}, {"wn4_ssid", "cafe"}, {"wn5_ssid", "home"},
        {"wn6_ssid", "123456789012345678901234567890123"}, {"wn9_ssid", "nine"}, {"wn", "x"}, {"wn7_ssid", "last"}, {"wn7_hid", "1"},
    };
    n = sn_shared_encode(kv, sizeof(kv) / sizeof(kv[0]), b, sizeof(b));
    CHECK(sn_wifilist_decode(b, (size_t)n, &m) && m.n == 4 && m.net[0].foreign && sn_wifilist_first(&m) == 1);
    CHECK(!strcmp(m.net[1].ssid, "home") && !strcmp(m.net[1].pass, "password1") && !strcmp(m.net[2].ssid, "cafe") &&
          !m.net[2].pass[0] && !strcmp(m.net[3].ssid, "last") && m.net[3].hidden && !m.net[2].hidden);
    /* Written again, also after a change, it still has the keys this version does not know. */
    char v[SN_SHARED_VAL_MAX + 1];
    CHECK(sn_wifilist_put(&m, "home", "password2", false, NULL) && m.net[0].ip.bits == 24);
    n = sn_wifilist_encode(&m, b, sizeof(b), &left);
    CHECK(left == 0 && sn_shared_get(b, (size_t)n, "wn0_ip", v, sizeof(v)) && !strcmp(v, "10.0.0.2/24 10.0.0.1"));
    CHECK(sn_shared_get(b, (size_t)n, "wn1_sec", v, sizeof(v)) && !strcmp(v, "eap") && sn_shared_get(b, (size_t)n, "wn1_id", v, sizeof(v)));
    /* A foreign one is never joined; saved again with a password it is an ordinary one. */
    sn_wifi_seen_t seen[] = {{"office", -40}};
    uint8_t o[SN_WIFI_MAX];
    CHECK(sn_wifilist_order(&m, seen, 1, o) == 1 && !strcmp(m.net[o[0]].ssid, "last"));
    l = m;
    sn_wifilist_known(&m);
    CHECK(m.n == 3 && sn_wifilist_find(&m, "office") < 0);
    CHECK(sn_wifilist_put(&l, "office", "password3", false, NULL) && !l.net[0].foreign && !l.net[0].more_len && l.n == 4);
}

static void test_reconcile(void)
{
    sn_wifilist_t l = {0};
    CHECK(sn_wifilist_reconcile(&l, "home", "password1") && l.n == 1);      /* the first start after the update */
    CHECK(!sn_wifilist_reconcile(&l, "home", "password1"));
    CHECK(sn_wifilist_put(&l, "work", "password2", true, NULL));
    CHECK(sn_wifilist_reconcile(&l, "home", "password1") && l.n == 2 && !strcmp(l.net[0].ssid, "home"));
    CHECK(sn_wifilist_reconcile(&l, "work", "password3") && l.net[0].hidden && !strcmp(l.net[0].pass, "password3"));
    CHECK(sn_wifilist_reconcile(&l, "", "") && l.n == 0 && !l.net[1].pass[0]);
    CHECK(!sn_wifilist_reconcile(&l, NULL, NULL));
}

/* Open networks come after every protected one, also after weak and hidden ones. */
static void test_open_last(void)
{
    sn_wifilist_t l = {0};
    uint8_t o[SN_WIFI_MAX];
    sn_wifilist_put(&l, "quiet", "password1", true, NULL);
    sn_wifilist_put(&l, "weak", "password1", false, NULL);
    sn_wifilist_put(&l, "near", "password1", false, NULL);
    sn_wifilist_put(&l, "openhid", "", true, NULL);
    sn_wifilist_put(&l, "open", "", false, NULL);
    sn_wifi_seen_t s[] = {{"open", -20}, {"weak", -88}, {"near", -70}};
    static const char *const want[] = {"near", "weak", "quiet", "open", "openhid"};
    CHECK(sn_wifilist_order(&l, s, 3, o) == 5);
    for (int i = 0; i < 5; i++) {
        CHECK(!strcmp(l.net[o[i]].ssid, want[i]));
    }
    CHECK(sn_wifilist_order(&l, s, 1, o) == 3 && !strcmp(l.net[o[1]].ssid, "open"));     /* alone here: still joined */
}

/* The fixed address: kept with its network, through a new password, a later format, and a launcher that can't read it. */
static void test_ip(void)
{
    static uint8_t b[SN_WIFI_SIZE];
    sn_wifilist_t l = {0}, m;
    sn_ip4_t ip;
    int left;
    char v[SN_SHARED_VAL_MAX + 1];
    CHECK(sn_ip4_parse("192.168.1.50/24 192.168.1.1 1.1.1.1", &ip) == SN_IP4_OK);
    sn_wifilist_put(&l, "home", "password1", false, NULL);
    sn_wifilist_put(&l, "work", "password1", false, NULL);
    CHECK(sn_wifilist_set_ip(&l, "home", &ip) && !sn_wifilist_set_ip(&l, "nowhere", &ip) && !l.net[0].ip.bits && l.net[1].ip.bits == 24);
    int n = sn_wifilist_encode(&l, b, sizeof(b), &left);
    CHECK(left == 0 && sn_shared_get(b, (size_t)n, "wn1_ip", v, sizeof(v)) && !strcmp(v, "192.168.1.50/24 192.168.1.1 1.1.1.1"));
    CHECK(!sn_shared_get(b, (size_t)n, "wn0_ip", v, sizeof(v)));
    CHECK(sn_wifilist_decode(b, (size_t)n, &m) && !memcmp(&l, &m, sizeof(l)));
    CHECK(sn_wifilist_put(&m, "home", "password2", false, NULL) && m.net[0].ip.addr == ip.addr);
    ip.gw = 0x08080808;
    CHECK(!sn_wifilist_set_ip(&m, "home", &ip) && m.net[0].ip.gw == 0xC0A80101);        /* not valid: as before */
    CHECK(sn_wifilist_set_ip(&m, "home", NULL) && !m.net[0].ip.bits);
    /* A later format stays as it is, and DHCP is used; setting one here replaces it. */
    sn_shared_kv_t kv[] = {{"wn0_ssid", "home"}, {"wn0_eap", "x"}, {"wn0_ip", "fe80::1/64 fe80::2"}, {"wn0_min", "3"}};
    n = sn_shared_encode(kv, 4, b, sizeof(b));
    CHECK(sn_wifilist_decode(b, (size_t)n, &m) && m.n == 1 && !m.net[0].ip.bits);
    n = sn_wifilist_encode(&m, b, sizeof(b), &left);
    CHECK(sn_shared_get(b, (size_t)n, "wn0_ip", v, sizeof(v)) && !strcmp(v, "fe80::1/64 fe80::2"));
    CHECK(sn_wifilist_set_ip(&m, "home", &l.net[1].ip));
    n = sn_wifilist_encode(&m, b, sizeof(b), &left);
    CHECK(sn_wifilist_decode(b, (size_t)n, &m) && m.net[0].ip.bits == 24);
    CHECK(sn_shared_get(b, (size_t)n, "wn0_min", v, sizeof(v)) && sn_shared_get(b, (size_t)n, "wn0_eap", v, sizeof(v)));
    /* "Keep it" is written, read again, and ends with the address, not with another DNS server. */
    uint8_t kb[SN_WIFI_SIZE];
    CHECK(!sn_wifilist_set_keep(&l, "nowhere") && sn_wifilist_set_keep(&l, "home"));
    int kn = sn_wifilist_encode(&l, kb, sizeof(kb), NULL);
    CHECK(kn > 0 && sn_wifilist_decode(kb, (size_t)kn, &l) && l.net[1].keep && !l.net[1].more_len);
    sn_ip4_t other = l.net[1].ip;
    other.dns[0] = 0x01010101;
    CHECK(sn_wifilist_set_ip(&l, "home", &other) && l.net[1].keep);
    other.addr ^= 1;
    CHECK(sn_wifilist_set_ip(&l, "home", &other) && !l.net[1].keep);
    CHECK(sn_wifilist_set_keep(&l, "home") && sn_wifilist_set_ip(&l, "home", NULL) && !l.net[1].keep);
    CHECK(!sn_wifilist_set_keep(&l, "home"));
}

/* A slow network is left only for another saved one that the scan showed. */
static void test_slow(void)
{
    sn_wifilist_t l = {0};
    uint8_t o[SN_WIFI_MAX];
    sn_wifilist_put(&l, "quiet", "password1", true, NULL);
    sn_wifilist_put(&l, "home", "password1", false, NULL);
    sn_wifilist_put(&l, "slow", "password1", false, NULL);
    sn_wifi_seen_t s[] = {{"slow", -40}, {"stranger", -30}, {"home", -80}};
    CHECK(sn_wifilist_order_slow(&l, s, 2, "slow", o) == 0);        /* a hidden one may be here or not: stay */
    CHECK(sn_wifilist_order_slow(&l, s, 0, "slow", o) == 0);
    CHECK(sn_wifilist_order_slow(&l, s, 3, "slow", o) == 3);
    CHECK(!strcmp(l.net[o[0]].ssid, "home") && !strcmp(l.net[o[1]].ssid, "quiet") && !strcmp(l.net[o[2]].ssid, "slow"));
    CHECK(sn_wifilist_more(&l, s, 3, o, 3, 0) && sn_wifilist_more(&l, s, 3, o, 3, 1) && !sn_wifilist_more(&l, s, 3, o, 3, 2));
    CHECK(sn_wifilist_order(&l, s, 3, o) == 3 && !strcmp(l.net[o[1]].ssid, "home"));
    CHECK(sn_wifilist_more(&l, s, 3, o, 3, 0) && !sn_wifilist_more(&l, s, 3, o, 3, 1));     /* only a hidden one is left */
    CHECK(sn_wifilist_order_slow(&l, s, 3, "forgotten", o) == 3);
}

/* A network that takes the Tab5 and gives no address. */
static void test_watch(void)
{
    sn_wifi_watch_t w = {0};
    CHECK(sn_wifi_watch(&w, 0, true, false, 0, true) == SN_WIFI_WAIT);
    CHECK(sn_wifi_watch(&w, 19000, true, false, 0, true) == SN_WIFI_WAIT);
    CHECK(sn_wifi_watch(&w, 20000, true, false, 0, true) == SN_WIFI_GIVE_UP);
    CHECK(sn_wifi_watch(&w, 25000, true, false, 0, true) == SN_WIFI_WAIT);      /* not again at once */
    CHECK(sn_wifi_watch(&w, 26000, true, false, 1, true) == SN_WIFI_WAIT);      /* a new attempt: its own time */
    CHECK(sn_wifi_watch(&w, 45000, true, false, 1, true) == SN_WIFI_WAIT);
    CHECK(sn_wifi_watch(&w, 90000, true, false, 1, false) == SN_WIFI_WAIT);     /* the only network: it waits, as before */
    CHECK(sn_wifi_watch(&w, 91000, false, true, 1, true) == SN_WIFI_WAIT);
    CHECK(sn_wifi_watch(&w, 120000, false, true, 1, true) == SN_WIFI_WAIT);
    CHECK(sn_wifi_watch(&w, 121000, false, true, 1, true) == SN_WIFI_RETRY);
    CHECK(sn_wifi_watch(&w, 122000, false, true, 1, true) == SN_WIFI_WAIT);
    CHECK(sn_wifi_watch(&w, 999000, false, false, 1, true) == SN_WIFI_WAIT);    /* connected, or off */
    CHECK(sn_wifi_watch(&w, 999999, true, false, 0, true) == SN_WIFI_WAIT);
}

static void test_order(void)
{
    sn_wifilist_t l = {0};
    uint8_t o[SN_WIFI_MAX];
    sn_wifilist_put(&l, "far", "password1", false, NULL);
    sn_wifilist_put(&l, "dark", "password1", true, NULL);
    sn_wifilist_put(&l, "near", "password1", false, NULL);
    sn_wifilist_put(&l, "weak", "password1", false, NULL);
    sn_wifi_seen_t s[] = {{"stranger", -30}, {"weak", -80}, {"near", -90}, {"near", -60}};
    CHECK(sn_wifilist_order(&l, s, 4, o) == 3 && !strcmp(l.net[o[0]].ssid, "near") && !strcmp(l.net[o[1]].ssid, "weak") &&
          !strcmp(l.net[o[2]].ssid, "dark"));
    sn_wifi_seen_t d[] = {{"dark", -40}, {"weak", -75}};
    CHECK(sn_wifilist_order(&l, d, 2, o) == 2 && !strcmp(l.net[o[0]].ssid, "weak") && !strcmp(l.net[o[1]].ssid, "dark"));
    CHECK(sn_wifilist_order(&l, NULL, 0, o) == 1 && !strcmp(l.net[o[0]].ssid, "dark"));
    CHECK(sn_wifilist_order(&(sn_wifilist_t){0}, s, 4, o) == 0);
}

/* Damaged blocks, half of them with a checksum that is right: no read outside, and what comes out is a sound list. */
static void test_fuzz(void)
{
    static uint8_t good[SN_WIFI_SIZE];
    sn_wifilist_t l, m;
    srand(174);
    full(&l);
    int n = sn_wifilist_encode(&l, good, sizeof(good), NULL), decoded = 0;
    for (int r = 0; r < 60000; r++) {
        size_t len = r % 5 ? (size_t)n : (size_t)(rand() % (n + 1));
        uint8_t *b = malloc(len ? len : 1);         /* its own block: ASan sees one byte too far */
        memcpy(b, good, len);
        for (int k = rand() % 6; k >= 0 && len; k--) {
            b[(size_t)rand() % len] = (uint8_t)(rand() % 3 ? rand() : 0);
        }
        if (r & 1 && len > SN_SHARED_HDR) {
            memcpy(b, good, 6);
            uint32_t body = (uint32_t)len - SN_SHARED_HDR, c = sn_shared_crc32(b + SN_SHARED_HDR, body);
            b[6] = (uint8_t)body; b[7] = (uint8_t)(body >> 8);
            for (int k = 0; k < 4; k++) {
                b[8 + k] = (uint8_t)(c >> 8 * k);
            }
        }
        decoded += sn_wifilist_decode(b, len, &m);
        CHECK(m.n >= 0 && m.n <= SN_WIFI_MAX);
        for (int i = 0; i < m.n; i++) {
            CHECK(m.net[i].ssid[0] && strlen(m.net[i].ssid) <= 32 && strlen(m.net[i].pass) <= 64 && sn_wifilist_find(&m, m.net[i].ssid) == i);
        }
        free(b);
    }
    CHECK(decoded > 1000);
    printf("fuzz: %d of 60000 damaged blocks decoded\n", decoded);
}

int main(void)
{
    test_where();
    test_fit();
    test_list();
    test_block();
    test_reconcile();
    test_order();
    test_open_last();
    test_watch();
    test_slow();
    test_ip();
    test_fuzz();
    return DONE();
}
