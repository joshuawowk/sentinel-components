/* The C5 as the second Wi-Fi radio: state and network list rules (net_c5_rule.h). Plain C. */
#include <string.h>
#include "net_c5_rule.h"

net_c5_state_t net_c5_classify(const net_c5_in_t *in)
{
    if (!in->built) {
        return NET_C5_NONE;
    }
    if (in->own_radio) {
        return NET_C5_READY;    /* the app drives its C5 itself; sapp_net only sees the interface */
    }
    if (in->off) {
        return NET_C5_OFF;
    }
    if (in->app_has_it) {
        return NET_C5_APP;
    }
    if (!in->link_open) {
        return NET_C5_ABSENT;
    }
    if (!in->hello) {
        return in->open_ms >= NET_C5_SILENT_MS ? NET_C5_OTHER : NET_C5_WAIT;
    }
    return in->caps_wifi ? NET_C5_READY : NET_C5_OTHER;
}

const char *net_c5_state_text(net_c5_state_t s)
{
    switch (s) {
    case NET_C5_OFF:
        return "C5 Wi-Fi is off in this app's settings.";
    case NET_C5_APP:
        return "This app uses the C5 for something else.";
    case NET_C5_ABSENT:
        return "No C5 on the USB-A port: Wi-Fi uses the C6 (2.4 GHz).";
    case NET_C5_WAIT:
        return "Looking for the C5 radio service...";
    case NET_C5_OTHER:
        return "The C5 runs another image, so 5 GHz is off. An app that uses the C5 radio service switches it back.";
    case NET_C5_READY:
        return "C5 ready: 2.4 and 5 GHz.";
    case NET_C5_NONE:
    default:
        return "This app uses the C6 only (2.4 GHz).";
    }
}

const char *net_c5_console_word(net_c5_state_t s, net_c5_look_t look, const char **text)
{
    static const char *const words[] = {"none", "off", "app", "absent", "wait", "other", "ready"};
    if (s == NET_C5_ABSENT && look == NET_C5_LOOK_NOT_YET) {
        *text = "C5 not checked yet.";
        return "unchecked";
    }
    if (s == NET_C5_ABSENT && look == NET_C5_LOOK_FAILED) {
        *text = "C5 check failed: the link to it did not start.";
        return "failed";
    }
    *text = net_c5_state_text(s);
    return words[s];
}

void net_ap_merge(net_ap_t *list, int *n, int max, const char *ssid, int8_t rssi, uint8_t channel, bool secure,
                  uint8_t radio, bool known)
{
    if (!ssid || !ssid[0]) {
        return;
    }
    for (int i = 0; i < *n; i++) {
        if (!strncmp(list[i].ssid, ssid, sizeof(list[i].ssid) - 1)) {
            list[i].radios |= radio;
            if (rssi > list[i].rssi) {
                list[i].rssi = rssi;
                list[i].channel = channel;
            }
            list[i].secure |= secure;
            list[i].known |= known;
            return;
        }
    }
    if (*n >= max) {
        return;
    }
    net_ap_t *a = &list[(*n)++];
    memset(a, 0, sizeof(*a));
    strncpy(a->ssid, ssid, sizeof(a->ssid) - 1);
    a->rssi = rssi;
    a->channel = channel;
    a->secure = secure;
    a->known = known;
    a->radios = radio;
}

void net_ap_sort(net_ap_t *list, int n)
{
    for (int i = 1; i < n; i++) {     /* insertion sort: a few dozen entries, stable */
        net_ap_t t = list[i];
        int j = i - 1;
        while (j >= 0 && list[j].rssi < t.rssi) {
            list[j + 1] = list[j];
            j--;
        }
        list[j + 1] = t;
    }
}
