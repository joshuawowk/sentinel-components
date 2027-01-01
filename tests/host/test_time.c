/* NTP server and time zone as settings. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "sn_time.h"
#include "t.h"

static bool pick(const char *a, const char *b, const char *c, const char *d, const char *want)
{
    char out[SN_TZ_LEN];
    return sn_tz_pick(a, b, c, d, out) == (want[0] != 0) && !strcmp(out, want);
}

int main(void)
{
    static const char *const good[] = {"pool.ntp.org", "192.168.1.1", "a", "ntp-1.example.com", "TIME.Example.com"};
    static const char *const bad[] = {"", "two words", "http://x", "-a.b", "a-.b", "a..b", ".a", "a_b", "x:123", "a/b",
        "time.example.com."};           /* lwIP asks a malformed question for it */
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        CHECK(sn_ntp_ok(good[i]));
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!sn_ntp_ok(bad[i]));
    }
    char l[SN_NTP_LEN + 1];
    memset(l, 'a', sizeof(l));
    l[SN_NTP_LEN] = 0;
    CHECK(!sn_ntp_ok(l) && sn_ntp_ok(l + 1) && !sn_ntp_ok(NULL));

    static const char *const tz[] = {"UTC0", "CET-1CEST,M3.5.0,M10.5.0/3", "EST5EDT,M3.2.0,M11.1.0", "<+0545>-5:45", "IST-5:30",
        "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", "<-04>4<-03>,M9.1.6/24,M4.1.6/24", "NZST-12NZDT,M9.5.0,M4.1.0/3",
        "IST-2IDT,M3.4.4/26,M10.5.0", "CET-1CEST,M3.5.0/167,M10.5.0/167"};
    for (size_t i = 0; i < sizeof(tz) / sizeof(tz[0]); i++) {
        CHECK(sn_tz_ok(tz[i]));
    }
    static const char *const no[] = {"", "CET", "-1", "CET-1CEST", "CET-25", "Europe/Berlin", "CET-1CEST,M3.5.0", "CET-1CEST,M13.5.0,M10.5.0",
        "CET-1CEST,M3.6.0,M10.5.0", "CET-1CEST,M3.5.7,M10.5.0", "CET-1CEST,J60,J300", "<-02>2<-01>,M3.5.0/-1,M10.5.0/0", "<+0545-5:45", "CET-1 ", ":CET-1", "AB0", "CET-1CEST,M3.5.0,M10.5.0/3x",
        "CET-1CEST,M3.5.0/168,M10.5.0/3", "CET-1CEST,M3.5.0,M10.5.0/200", "CET-1CEST,M3.5.0,M10.5.0/1000"};
    for (size_t i = 0; i < sizeof(no) / sizeof(no[0]); i++) {
        CHECK(!sn_tz_ok(no[i]));
    }
    CHECK(!sn_tz_ok(NULL));

    CHECK(pick(NULL, NULL, NULL, NULL, "") && pick("", "", "", "", ""));
    CHECK(pick(NULL, NULL, NULL, "2", "UTC-2") && pick(NULL, NULL, NULL, "-5", "UTC+5") && pick(NULL, NULL, NULL, "0", "UTC+0"));
    CHECK(pick(NULL, NULL, tz[1], "1", tz[1]));             /* the new launcher: both are there */
    CHECK(pick(NULL, "3", tz[1], "1", "UTC-3"));            /* the app's own value wins */
    CHECK(pick(tz[2], "3", tz[1], "1", tz[2]));
    CHECK(pick(NULL, "", "nonsense", "1", "UTC-1") && pick(NULL, "15", "nonsense", "-13", "") && pick(NULL, "3x", NULL, "3", "UTC-3"));

    /* What a rule means, as the C library reads it. */
    setenv("TZ", tz[1], 1);
    tzset();
    time_t t = 1796083200;                                  /* 2026-12-01 00:00 UTC */
    struct tm m;
    localtime_r(&t, &m);
    CHECK(m.tm_hour == 1 && !m.tm_isdst);
    t = 1782864000;                                         /* 2026-07-01 00:00 UTC */
    localtime_r(&t, &m);
    CHECK(m.tm_hour == 2 && m.tm_isdst);

    /* When a silent time server is said: not at once, not without a network, and not between two questions. */
    sn_ntp_watch_t w = {0};
    const int64_t hour = 3600000, q = SN_NTP_QUIET_MS;
    char n[120];
#define NOTE(now) (sn_ntp_note(&w, now, hour, "10.0.0.5", n, sizeof(n)), n)
    CHECK(!NOTE(q * 100)[0]);
    sn_ntp_net(&w, 1000, true);
    sn_ntp_net(&w, 5000, true);
    CHECK(!NOTE(1000 + q - 1)[0] && strstr(NOTE(1000 + q), "10.0.0.5 doesn't answer. Clock not set since the start."));
    sn_ntp_answered(&w, 20000, t);
    CHECK(!NOTE(20000 + hour + q - 1)[0] && strstr(NOTE(20000 + hour + q), "last set 02:00."));
    CHECK(strstr(NOTE(20000 + 30 * hour), "last set 2026-07-01 02:00."));
    sn_ntp_net(&w, 30 * hour, false);
    CHECK(!NOTE(31 * hour)[0]);
    sn_ntp_net(&w, 31 * hour, true);
    CHECK(!NOTE(31 * hour + q - 1)[0] && NOTE(31 * hour + q)[0]);
    /* Another server after a good answer: it has its own minutes, and the clock was set all the same. */
    sn_ntp_answered(&w, 40 * hour, t);
    sn_ntp_changed(&w, 40 * hour + 1000);
    CHECK(!NOTE(40 * hour + 1000 + q - 1)[0] && strstr(NOTE(40 * hour + 1000 + q), "last set 02:00"));
    sn_ntp_answered(&w, 41 * hour, t);
    CHECK(!NOTE(42 * hour)[0]);
    return DONE();
}
