/* NTP server and time zone as settings (sn_time.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sn_time.h"

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool sn_ntp_ok(const char *s)
{
    size_t n = s ? strlen(s) : 0;
    if (!n || n >= SN_NTP_LEN) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char before = i ? s[i - 1] : '.', after = s[i + 1];
        bool edge = before == '.' || !after || after == '.';
        if (!alpha(s[i]) && !digit(s[i]) && (edge || (s[i] != '-' && s[i] != '.'))) {
            return false;
        }
    }
    return true;
}

/* A number of at most `max` at *p. */
static bool number(const char **p, int min, int max)
{
    int v = 0, n = 0;
    while (digit(**p) && n < 3) {
        v = v * 10 + *(*p)++ - '0';
        n++;
    }
    return n && v >= min && v <= max;
}

/* "CET", or "<+0545>" */
static bool name(const char **p)
{
    bool quoted = **p == '<';
    int n = 0;
    *p += quoted;
    while (alpha(**p) || (quoted && (digit(**p) || **p == '+' || **p == '-'))) {
        (*p)++;
        n++;
    }
    return n >= 3 && n <= 9 && (!quoted || *(*p)++ == '>');
}

/* "5", "-5:45", "2:00:00" */
static bool hms(const char **p, int hours)
{
    *p += **p == '-' || **p == '+';
    if (!number(p, 0, hours)) {
        return false;
    }
    for (int i = 0; i < 2 && **p == ':'; i++) {
        (*p)++;
        if (!number(p, 0, 59)) {
            return false;
        }
    }
    return true;
}

/* ",M3.5.0/2" */
static bool change(const char **p)
{
    if (*(*p)++ != ',' || *(*p)++ != 'M' || !number(p, 1, 12) || *(*p)++ != '.' || !number(p, 1, 5) || *(*p)++ != '.' ||
        !number(p, 0, 6)) {
        return false;
    }
    if (**p == '/') {
        (*p)++;
        return **p != '-' && hms(p, 167);       /* the C library switches at the wrong hour for a negative one */
    }
    return true;
}

bool sn_tz_ok(const char *s)
{
    if (!s || strlen(s) >= SN_TZ_LEN) {
        return false;
    }
    if (!name(&s) || !hms(&s, 24)) {
        return false;
    }
    if (!*s) {
        return true;
    }
    return name(&s) && (*s == ',' || hms(&s, 24)) && change(&s) && change(&s) && !*s;
}

/* tz_h: whole hours from UTC. POSIX counts the other way: UTC+5 is 5 h behind. */
static bool hours(const char *h, char out[SN_TZ_LEN])
{
    char *end;
    long v = h && h[0] ? strtol(h, &end, 10) : 99;
    if (v < -12 || v > 14 || *end) {
        return false;
    }
    snprintf(out, SN_TZ_LEN, "UTC%+ld", -v);
    return true;
}

bool sn_tz_pick(const char *own_tz, const char *own_h, const char *shared_tz, const char *shared_h, char out[SN_TZ_LEN])
{
    const char *const tz[] = {own_tz, shared_tz}, *const h[] = {own_h, shared_h};
    for (int i = 0; i < 2; i++) {
        if (sn_tz_ok(tz[i])) {
            strcpy(out, tz[i]);
            return true;
        }
        if (hours(h[i], out)) {
            return true;
        }
    }
    out[0] = 0;
    return false;
}
