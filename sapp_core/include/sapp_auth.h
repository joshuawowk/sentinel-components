/*
 * The app password, for everything that reaches the app over the network (web interface,
 * network console). Setting "admin_pass". If it is not set, a random one is made on first
 * use and shown on the Tab5's screen; there is no default password.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sapp_authlock.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

void sapp_auth_password(char *out, size_t len);
bool sapp_auth_check(const char *password);
esp_err_t sapp_auth_set(const char *password);
/* Called after every successful sapp_auth_set() (console or app), e.g. to drop connections
 * that logged in with the old password. One callback; NULL removes it. */
void sapp_auth_on_change(void (*cb)(void));
/*
 * A lockout shared with the app's other ways in. An app that checks the password elsewhere too
 * (web login, VNC) registers its lockout here, and the console's "auth" uses it: while
 * blocked() is true "auth" refuses without checking, a wrong password calls fail("console"), a
 * right one ok(). Without a guard "auth" still ends the connection after the third wrong
 * password, and the per-source lockout below applies either way. The guard is the app's own and
 * not per source: wrong passwords from any source count toward it. The struct must outlive the
 * app (static); NULL removes it.
 */
typedef struct {
    bool (*blocked)(void);
    void (*fail)(const char *who);
    void (*ok)(void);
} sapp_auth_guard_t;
void sapp_auth_set_guard(const sapp_auth_guard_t *guard);
/*
 * The lockout for new sign-ins (since v0.21.0), per source (sapp_authlock.h). Five wrong app
 * passwords within 60 s from one source block new sign-ins from that source for 60 s, the right
 * password included; other sources are not refused, and what is already signed in keeps working.
 * The console's "auth" counts per peer address (network console) or per transport (TinyUSB CDC),
 * the screen mirror per peer address. An app that checks the password itself (its own login)
 * should do the same: refuse while sapp_auth_lockout_src_s() > 0, call sapp_auth_fail_src()
 * after a wrong password and sapp_auth_ok_src() after a right one. The calls without a source
 * (and src NULL) share one source of their own, which no other source shares.
 */
/* src for a peer address (16 bytes, IPv4 in the first 4). An unknown address (NULL, all zero)
 * gives the one shared SAPP_AUTH_SRC_UNKNOWN source. */
void sapp_auth_src_ip(sapp_auth_src_t *src, const uint8_t addr[16]);
int sapp_auth_lockout_src_s(const sapp_auth_src_t *src);   /* seconds left of a block, 0 when none */
bool sapp_auth_fail_src(const sapp_auth_src_t *src, const char *who);  /* true when it started a block */
void sapp_auth_ok_src(const sapp_auth_src_t *src);
int sapp_auth_lockout_s(void);
bool sapp_auth_fail(const char *who);
void sapp_auth_ok(void);
/*
 * Random bytes for keys, passwords and tokens. esp_random() alone is not enough for those: the ESP32-P4 has no radio that would feed it
 * noise. This has a generator of its own, seeded from true random numbers in sapp_init(). Safe from any task at the same time, not from
 * an interrupt or a critical section. About 1.5 ms; before sapp_init() the first call seeds, which takes some 12 ms and SAR ADC 1. Since v0.39.0.
 */
void sapp_random(void *out, size_t len);
/* Fill `out` with `nbytes` of them as lower-case hex (2 * nbytes + 1 chars). */
void sapp_random_hex(char *out, size_t nbytes);

#ifdef __cplusplus
}
#endif
