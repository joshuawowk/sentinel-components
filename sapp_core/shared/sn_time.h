/*
 * NTP server and time zone as settings (docs/shared-settings.md). Plain C: the launcher compiles it too.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SN_NTP_KEY     "ntp_server"
#define SN_NTP_DEFAULT "pool.ntp.org"
#define SN_NTP_LEN     64       /* with the NUL */
#define SN_TZ_KEY      "tz"
#define SN_TZ_NAME_KEY "tz_name"
#define SN_TZ_LEN      48
#define SN_TZ_NAME_LEN 32

/* A host name or an IPv4 address. */
bool sn_ntp_ok(const char *s);
/* Whether the server answers. There is no second one behind it: who sets a server of their own may not want questions to go outside,
 * so a silent one is said instead. */
#define SN_NTP_QUIET_MS 300000
typedef struct {
    int64_t up_ms;          /* asked since then; 0: no network */
    int64_t ok_ms;          /* its last answer; 0: none */
    time_t ok_at;           /* ... as a date */
    bool other;             /* that answer was another server's */
} sn_ntp_watch_t;
/* Every few seconds: is there a network? And at each answer. Times in ms from a clock that is never set, above 0. */
void sn_ntp_net(sn_ntp_watch_t *w, int64_t now_ms, bool up);
/* Another server is asked from now on. */
void sn_ntp_changed(sn_ntp_watch_t *w, int64_t now_ms);
void sn_ntp_answered(sn_ntp_watch_t *w, int64_t now_ms, time_t at);
/* A sentence when it has not answered for SN_NTP_QUIET_MS although it was asked; every_ms is the time between two questions. Else "". */
void sn_ntp_note(const sn_ntp_watch_t *w, int64_t now_ms, int64_t every_ms, const char *server, char *out, size_t len);
/* A POSIX time zone rule, as far as the C library has to understand it: a name, an offset, and when there is daylight
 * saving, its name and both changes as M<month>.<week>.<day>, with an hour from 0 to 167. */
bool sn_tz_ok(const char *s);
/* The rule to use, from the app's own settings and the launcher's (each NULL or "" when not there): own tz, own tz_h, shared
 * tz, shared tz_h. False, and out "": none is valid. */
bool sn_tz_pick(const char *own_tz, const char *own_h, const char *shared_tz, const char *shared_h, char out[SN_TZ_LEN]);

#ifdef __cplusplus
}
#endif
