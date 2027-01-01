/*
 * NTP server and time zone as settings (docs/shared-settings.md). Plain C: the launcher compiles it too.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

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
/* A POSIX time zone rule, as far as the C library has to understand it: a name, an offset, and when there is daylight
 * saving, its name and both changes as M<month>.<week>.<day>, with an hour from 0 to 167. */
bool sn_tz_ok(const char *s);
/* The rule to use, from the app's own settings and the launcher's (each NULL or "" when not there): own tz, own tz_h, shared
 * tz, shared tz_h. False, and out "": none is valid. */
bool sn_tz_pick(const char *own_tz, const char *own_h, const char *shared_tz, const char *shared_h, char out[SN_TZ_LEN]);

#ifdef __cplusplus
}
#endif
