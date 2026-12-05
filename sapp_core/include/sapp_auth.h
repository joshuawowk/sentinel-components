/*
 * The app password, for everything that reaches the app over the network (web interface,
 * network console). Setting "admin_pass". If it is not set, a random one is made on first
 * use and shown on the Tab5's screen; there is no default password.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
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
 * password, and the device-wide lockout below applies either way. The struct must outlive the
 * app (static); NULL removes it.
 */
typedef struct {
    bool (*blocked)(void);
    void (*fail)(const char *who);
    void (*ok)(void);
} sapp_auth_guard_t;
void sapp_auth_set_guard(const sapp_auth_guard_t *guard);
/*
 * The device-wide lockout (since v0.21.0). Five wrong app passwords within 60 s, from any way
 * in, block new sign-ins for 60 s; what is already signed in keeps working. The console's
 * "auth" and the screen mirror use it; an app that checks the password itself (its own login)
 * should too: refuse while sapp_auth_lockout_s() > 0, call sapp_auth_fail() after a wrong
 * password and sapp_auth_ok() after a right one.
 */
int sapp_auth_lockout_s(void);              /* seconds left of a block, 0 when not blocked */
bool sapp_auth_fail(const char *who);       /* true when this one started a block */
void sapp_auth_ok(void);
/* Fill `out` with `nbytes` random bytes as lower-case hex (2 * nbytes + 1 chars). */
void sapp_random_hex(char *out, size_t nbytes);

#ifdef __cplusplus
}
#endif
