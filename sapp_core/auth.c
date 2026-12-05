#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sapp_auth.h"
#include "sapp_console.h"
#include "sapp_settings.h"

#define KEY "admin_pass"

void sapp_random_hex(char *out, size_t nbytes)
{
    for (size_t i = 0; i < nbytes; i++) {
        snprintf(out + 2 * i, 3, "%02x", (unsigned)(esp_random() & 0xFF));
    }
    out[2 * nbytes] = 0;
}

void sapp_auth_password(char *out, size_t len)
{
    if (cfg_get_str(KEY, out, len) && out[0]) {
        return;
    }
    /* No look-alike characters: it is read off the screen and typed. */
    static const char A[] = "abcdefghjkmnpqrstuvwxyz23456789";
    char pw[11];
    for (int i = 0; i < 10; i++) {
        pw[i] = A[esp_random() % (sizeof(A) - 1)];
    }
    pw[10] = 0;
    cfg_set_str(KEY, pw);
    ESP_LOGI("auth", "made a new app password (shown on the screen)");
    snprintf(out, len, "%s", pw);
}

bool sapp_auth_check(const char *password)
{
    char pw[65];
    sapp_auth_password(pw, sizeof(pw));
    size_t a = strlen(pw), b = strlen(password);
    unsigned diff = (unsigned)(a ^ b);
    for (size_t i = 0; i < b; i++) {
        diff |= (unsigned)(password[i] ^ pw[i % (a ? a : 1)]);
    }
    return diff == 0;
}

static void (*s_on_change)(void);

void sapp_auth_on_change(void (*cb)(void))
{
    s_on_change = cb;
}

esp_err_t sapp_auth_set(const char *password)
{
    size_t n = strlen(password);
    if (n < 6 || n > 64) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t e = cfg_set_str(KEY, password);
    if (e == ESP_OK && s_on_change) {
        s_on_change();
    }
    return e;
}

/*
 * password            show it - only on USB-Serial-JTAG (someone at the Tab5's USB-C port
 *                     with the console; a TinyUSB CDC port belongs to the target computer)
 * password NEW        set it (6-64 characters)
 */
static void cmd_password(int argc, char **argv)
{
    console_tp_t *tp = console_current();
    bool local = tp && tp == console_usj();
    if (argc > 1) {
        esp_err_t e = sapp_auth_set(argv[1]);
        if (e == ESP_OK) {
            console_ok("password set");
        } else {
            console_err("password must be 6-64 characters");
        }
        return;
    }
    if (!local) {
        console_err("the password is shown only on the USB-Serial-JTAG console");
        return;
    }
    char pw[65];
    sapp_auth_password(pw, sizeof(pw));
    console_ok("password %s", pw);
}

/*
 * The device-wide lockout for new sign-ins with the app password: 5 wrong passwords within
 * 60 s, from any way in (console "auth", the screen mirror, an app's own login through
 * sapp_auth_fail), refuse new sign-ins for 60 s. Connections already signed in keep working.
 */
#define LOCK_FAILS 5
#define LOCK_WINDOW_US (60 * 1000000LL)
#define LOCK_BLOCK_US (60 * 1000000LL)

static portMUX_TYPE s_lock_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_fail_us[LOCK_FAILS];
static int s_fail_next;
static int64_t s_blocked_until_us;

int sapp_auth_lockout_s(void)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock_mux);
    int64_t until = s_blocked_until_us;
    portEXIT_CRITICAL(&s_lock_mux);
    return now >= until ? 0 : (int)((until - now + 999999) / 1000000);
}

bool sapp_auth_fail(const char *who)
{
    int64_t now = esp_timer_get_time();
    if (now < 1) {
        now = 1;
    }
    bool started = false;
    portENTER_CRITICAL(&s_lock_mux);
    s_fail_us[s_fail_next] = now;
    s_fail_next = (s_fail_next + 1) % LOCK_FAILS;
    int recent = 0;
    for (int i = 0; i < LOCK_FAILS; i++) {
        recent += s_fail_us[i] && now - s_fail_us[i] < LOCK_WINDOW_US;
    }
    if (recent >= LOCK_FAILS) {
        s_blocked_until_us = now + LOCK_BLOCK_US;
        memset(s_fail_us, 0, sizeof(s_fail_us));
        s_fail_next = 0;
        started = true;
    }
    portEXIT_CRITICAL(&s_lock_mux);
    if (started) {
        ESP_LOGW("auth", "five wrong app passwords in a minute (last: %s): new sign-ins blocked for a minute",
                 who ? who : "?");
    }
    return started;
}

void sapp_auth_ok(void)
{
    portENTER_CRITICAL(&s_lock_mux);
    memset(s_fail_us, 0, sizeof(s_fail_us));
    s_fail_next = 0;
    portEXIT_CRITICAL(&s_lock_mux);
}

static const sapp_auth_guard_t *s_guard;

void sapp_auth_set_guard(const sapp_auth_guard_t *guard)
{
    s_guard = guard;
}

/*
 * auth PASSWORD       unlock this console transport (a network connection, the TinyUSB CDC
 *                     port). A wrong password counts toward the device-wide lockout
 *                     (sapp_auth_lockout_s); the third on one transport ends the connection
 *                     where the transport can (its drop hook). With an app's lockout
 *                     registered (sapp_auth_set_guard), guesses here count toward it too and
 *                     it blocks "auth" as well. The reply is immediate: this runs on the one
 *                     console task every transport shares, so the delay after a wrong
 *                     password belongs to the transport's own task (netcon waits a second).
 */
static void cmd_auth(int argc, char **argv)
{
    console_tp_t *tp = console_current();
    if (!tp) {
        return;
    }
    if (tp->authed) {
        console_ok("auth");
        return;
    }
    const sapp_auth_guard_t *g = s_guard;
    bool blocked = sapp_auth_lockout_s() > 0 || (g && g->blocked && g->blocked());
    if (blocked || argc < 2 || !sapp_auth_check(argv[1])) {
        if (!blocked) {
            sapp_auth_fail("console");
            if (g && g->fail) {
                g->fail("console");
            }
        }
        console_err(blocked ? "too many wrong passwords: try again later" : "wrong password");
        if (tp->auth_fails < 255) {
            tp->auth_fails++;
        }
        if (tp->auth_fails >= 3 && tp->drop) {
            tp->drop(tp);
        }
        return;
    }
    sapp_auth_ok();
    if (g && g->ok) {
        g->ok();
    }
    tp->authed = true;
    console_ok("auth");
}

void sapp_auth_register_cmds(void)
{
    console_register("password", "password [NEW]: show (USB only) or set the app password", cmd_password);
    console_register("auth", "auth <password>: unlock a network or USB CDC console", cmd_auth);
}
