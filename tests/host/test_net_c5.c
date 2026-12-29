/* sapp_net/net_c5_rule.c: the C5's state for the app, and the merged network list. */
#include <string.h>
#include "net_c5_rule.h"
#include "t.h"

static net_c5_state_t st(net_c5_in_t in)
{
    return net_c5_classify(&in);
}

static void test_states(void)
{
    CHECK(st((net_c5_in_t){0}) == NET_C5_NONE);
    CHECK(st((net_c5_in_t){.built = true, .own_radio = true}) == NET_C5_READY);
    CHECK(st((net_c5_in_t){.built = true, .off = true, .link_open = true, .hello = true, .caps_wifi = true}) == NET_C5_OFF);
    CHECK(st((net_c5_in_t){.built = true, .app_has_it = true, .link_open = true, .hello = true, .caps_wifi = true}) ==
          NET_C5_APP);
    CHECK(st((net_c5_in_t){.built = true}) == NET_C5_ABSENT);
    CHECK(st((net_c5_in_t){.built = true, .link_open = true}) == NET_C5_WAIT);
    CHECK(st((net_c5_in_t){.built = true, .link_open = true, .open_ms = NET_C5_SILENT_MS - 1}) == NET_C5_WAIT);
    CHECK(st((net_c5_in_t){.built = true, .link_open = true, .open_ms = NET_C5_SILENT_MS}) == NET_C5_OTHER);
    CHECK(st((net_c5_in_t){.built = true, .link_open = true, .hello = true}) == NET_C5_OTHER);    /* no Wi-Fi mode */
    CHECK(st((net_c5_in_t){.built = true, .link_open = true, .hello = true, .caps_wifi = true}) == NET_C5_READY);
    for (int s = NET_C5_NONE; s <= NET_C5_READY; s++) {
        const char *t = net_c5_state_text((net_c5_state_t)s);
        CHECK(t && t[0] && strlen(t) < 120);
    }
}

/* Issue 128 (point 5): no "absent" before something looked. Every other state is told as it is. */
static void test_console_word(void)
{
    static const char *const words[] = {"none", "off", "app", "absent", "wait", "other", "ready"};
    const char *t = NULL;
    CHECK(!strcmp(net_c5_console_word(NET_C5_ABSENT, NET_C5_LOOK_NOT_YET, &t), "unchecked") &&
          !strcmp(t, "C5 not checked yet."));
    CHECK(!strcmp(net_c5_console_word(NET_C5_ABSENT, NET_C5_LOOK_FAILED, &t), "failed") && strstr(t, "failed"));
    for (int s = NET_C5_NONE; s <= NET_C5_READY; s++) {
        for (int look = NET_C5_LOOK_NOT_YET; look <= NET_C5_LOOK_FAILED; look++) {
            if (s == NET_C5_ABSENT && look != NET_C5_LOOK_DONE) {
                continue;
            }
            CHECK(!strcmp(net_c5_console_word((net_c5_state_t)s, (net_c5_look_t)look, &t), words[s]));
            CHECK(!strcmp(t, net_c5_state_text((net_c5_state_t)s)));
        }
    }
}

static void test_merge(void)
{
    net_ap_t l[4];
    int n = 0;
    net_ap_merge(l, &n, 4, "Office", -60, 6, true, NET_AP_C6, false);
    net_ap_merge(l, &n, 4, "Guest", -50, 1, false, NET_AP_C6, true);
    net_ap_merge(l, &n, 4, "Office", -48, 36, true, NET_AP_EXTRA, false);    /* same network, 5 GHz, louder */
    net_ap_merge(l, &n, 4, "Lab5G", -70, 149, true, NET_AP_EXTRA, false);    /* 5 GHz only */
    net_ap_merge(l, &n, 4, "Guest", -80, 11, false, NET_AP_EXTRA, true);     /* quieter: keeps the C6's */
    net_ap_merge(l, &n, 4, "", -10, 1, false, NET_AP_EXTRA, false);          /* hidden: left out */
    CHECK(n == 3);
    CHECK(!strcmp(l[0].ssid, "Office") && l[0].rssi == -48 && l[0].channel == 36 &&
          l[0].radios == (NET_AP_C6 | NET_AP_EXTRA));
    CHECK(!strcmp(l[1].ssid, "Guest") && l[1].rssi == -50 && l[1].channel == 1 && l[1].known &&
          l[1].radios == (NET_AP_C6 | NET_AP_EXTRA));
    CHECK(!strcmp(l[2].ssid, "Lab5G") && l[2].radios == NET_AP_EXTRA && l[2].channel == 149);
    net_ap_merge(l, &n, 4, "A", -90, 1, false, NET_AP_C6, false);
    net_ap_merge(l, &n, 4, "B", -20, 1, false, NET_AP_C6, false);              /* full: dropped */
    CHECK(n == 4);
    net_ap_merge(l, &n, 4, "Lab5G", -40, 153, true, NET_AP_C6, false);        /* full, but known: merged */
    CHECK(l[2].rssi == -40 && l[2].radios == (NET_AP_C6 | NET_AP_EXTRA));
    net_ap_sort(l, n);
    CHECK(!strcmp(l[0].ssid, "Lab5G") && !strcmp(l[1].ssid, "Office") && !strcmp(l[2].ssid, "Guest") &&
          !strcmp(l[3].ssid, "A"));
    /* a 32-byte SSID fits whole */
    net_ap_t m[1];
    int k = 0;
    const char *s32 = "0123456789abcdef0123456789ABCDEF";
    net_ap_merge(m, &k, 1, s32, -50, 1, false, NET_AP_C6, false);
    net_ap_merge(m, &k, 1, s32, -40, 40, false, NET_AP_EXTRA, false);
    CHECK(k == 1 && !strcmp(m[0].ssid, s32) && m[0].radios == 3 && m[0].channel == 40);
}

int main(void)
{
    test_states();
    test_console_word();
    test_merge();
    return DONE();
}
