/* The phone's position and the app's alerts for sapp_remote. See remote_feed.h. */
#include "remote_feed.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "json_flat.h"

static bool in(double v, double lo, double hi)
{
    return v >= lo && v <= hi;
}

/* Optional: absent or null leaves NAN; present must be a number in range. */
static bool opt(const char *b, size_t len, const char *key, double lo, double hi, float *out)
{
    double v;
    *out = NAN;
    if (jf_absent(b, len, key)) {
        return true;
    }
    if (!jf_number(b, len, key, &v) || !in(v, lo, hi)) {
        return false;
    }
    *out = (float)v;
    return true;
}

bool rf_fix_parse(const char *body, size_t len, rf_fix_t *out)
{
    double lat, lon, acc, t;
    memset(out, 0, sizeof(*out));
    if (!jf_number(body, len, "lat", &lat) || !jf_number(body, len, "lon", &lon) ||
        !jf_number(body, len, "acc_m", &acc) || !jf_number(body, len, "time", &t) || !in(lat, -90, 90) ||
        !in(lon, -180, 180) || !in(acc, 0, 100000) || !in(t, 1700000000.0, 4000000000.0)) {
        return false;
    }
    if (!opt(body, len, "alt_m", -1000, 100000, &out->alt_m) ||
        !opt(body, len, "speed_mps", 0, 1000, &out->speed_mps) ||
        !opt(body, len, "course_deg", 0, 360, &out->course_deg)) {
        return false;
    }
    out->lat = lat;
    out->lon = lon;
    out->acc_m = (float)acc;
    out->time = (uint32_t)t;
    return true;
}

/* At most max bytes of s into out, cut at a UTF-8 character boundary; control characters as spaces. */
static void cut(const char *s, char *out, size_t max)
{
    size_t n = s ? strlen(s) : 0;
    if (n > max) {
        n = max;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) {
            n--;                            /* s[n] continues a character: cut before it starts */
        }
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        out[i] = c < 0x20 || c == 0x7f ? ' ' : (char)c;
    }
    out[n] = 0;
}

uint32_t rf_alert_add(rf_ring_t *r, uint32_t time, const char *title, const char *text)
{
    rf_alert_t *a = &r->a[r->seq % RF_ALERTS];
    a->seq = ++r->seq;
    a->time = time;
    cut(title, a->title, RF_TITLE_MAX);
    cut(text, a->text, RF_TEXT_MAX);
    return a->seq;
}

size_t rf_alerts_json(const rf_ring_t *r, const char *run, uint32_t after, char *out, size_t cap)
{
    size_t o = 0;
    int n = snprintf(out, cap, "{\"run\":\"%s\",\"seq\":%lu,\"alerts\":[", run, (unsigned long)r->seq);
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    o = (size_t)n;
    bool first = true;
    uint32_t from = r->seq > RF_ALERTS ? r->seq - RF_ALERTS + 1 : 1;
    for (uint32_t s = from; s <= r->seq; s++) {
        const rf_alert_t *a = &r->a[(s - 1) % RF_ALERTS];
        if (a->seq != s || s <= after) {
            continue;
        }
        char t[6 * RF_TITLE_MAX + 1], x[6 * RF_TEXT_MAX + 1];
        jf_escape(a->title, t, sizeof(t));
        jf_escape(a->text, x, sizeof(x));
        n = snprintf(out + o, cap - o, "%s{\"seq\":%lu,\"time\":%lu,\"title\":\"%s\",\"text\":\"%s\"}", first ? "" : ",",
                     (unsigned long)a->seq, (unsigned long)a->time, t, x);
        if (n < 0 || (size_t)n >= cap - o) {
            return 0;
        }
        o += (size_t)n;
        first = false;
    }
    if (o + 3 > cap) {
        return 0;
    }
    memcpy(out + o, "]}", 3);
    return o + 2;
}
