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
 * right one ok(). Without a guard "auth" still costs a second per wrong password and ends the
 * connection after the third. The struct must outlive the app (static); NULL removes it.
 */
typedef struct {
    bool (*blocked)(void);
    void (*fail)(const char *who);
    void (*ok)(void);
} sapp_auth_guard_t;
void sapp_auth_set_guard(const sapp_auth_guard_t *guard);
/* Fill `out` with `nbytes` random bytes as lower-case hex (2 * nbytes + 1 chars). */
void sapp_random_hex(char *out, size_t nbytes);

#ifdef __cplusplus
}
#endif
