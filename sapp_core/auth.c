#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sapp_auth.h"
#include "sapp_authlock.h"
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
 * The lockout for new sign-ins with the app password, per source (sapp_authlock.h): 5 wrong
 * passwords within 60 s from one source (a peer IP address, the TinyUSB CDC port) refuse new
 * sign-ins from that source for 60 s. Other sources are not refused, so a hostile USB host or a
 * guesser on the network cannot lock the owner out elsewhere. Connections already signed in keep
 * working.
 */
static portMUX_TYPE s_lock_mux = portMUX_INITIALIZER_UNLOCKED;
static sapp_authlock_t s_lock;
static const sapp_auth_src_t s_app_src = {.kind = SAPP_AUTH_SRC_APP};

void sapp_auth_src_ip(sapp_auth_src_t *src, const uint8_t addr[16])
{
    static const uint8_t zero[16];
    memset(src, 0, sizeof(*src));
    if (addr && memcmp(addr, zero, 16)) {
        src->kind = SAPP_AUTH_SRC_IP;
        memcpy(src->id, addr, 16);
    }
}

int sapp_auth_lockout_src_s(const sapp_auth_src_t *src)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock_mux);
    int s = sapp_al_retry_s(&s_lock, src ? src : &s_app_src, now);
    portEXIT_CRITICAL(&s_lock_mux);
    return s;
}

bool sapp_auth_fail_src(const sapp_auth_src_t *src, const char *who)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock_mux);
    bool started = sapp_al_fail(&s_lock, src ? src : &s_app_src, now);
    portEXIT_CRITICAL(&s_lock_mux);
    if (started) {
        ESP_LOGW("auth", "five wrong app passwords in a minute from one source (%s): its new sign-ins blocked "
                 "for a minute", who ? who : "?");
    }
    return started;
}

void sapp_auth_ok_src(const sapp_auth_src_t *src)
{
    portENTER_CRITICAL(&s_lock_mux);
    sapp_al_ok(&s_lock, src ? src : &s_app_src);
    portEXIT_CRITICAL(&s_lock_mux);
}

int sapp_auth_lockout_s(void)
{
    return sapp_auth_lockout_src_s(NULL);
}

bool sapp_auth_fail(const char *who)
{
    return sapp_auth_fail_src(NULL, who);
}

void sapp_auth_ok(void)
{
    sapp_auth_ok_src(NULL);
}

/* The source of a console transport: its peer's address when it has one, else the transport. */
static void tp_src(const console_tp_t *tp, sapp_auth_src_t *src)
{
    if (tp->peer_known) {
        sapp_auth_src_ip(src, tp->peer);
        if (src->kind == SAPP_AUTH_SRC_IP) {
            return;
        }
    }
    memset(src, 0, sizeof(*src));
    src->kind = SAPP_AUTH_SRC_TRANSPORT;
    uintptr_t p = (uintptr_t)tp;
    memcpy(src->id, &p, sizeof(p));
}

static const sapp_auth_guard_t *s_guard;

void sapp_auth_set_guard(const sapp_auth_guard_t *guard)
{
    s_guard = guard;
}

/*
 * auth PASSWORD       unlock this console transport (a network connection, the TinyUSB CDC
 *                     port). A wrong password counts toward the lockout of this source
 *                     (the peer's address, else the transport; sapp_auth_lockout_src_s); the third on one transport ends the connection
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
    sapp_auth_src_t src;
    tp_src(tp, &src);
    const sapp_auth_guard_t *g = s_guard;
    bool blocked = sapp_auth_lockout_src_s(&src) > 0 || (g && g->blocked && g->blocked());
    if (blocked || argc < 2 || !sapp_auth_check(argv[1])) {
        if (!blocked) {
            sapp_auth_fail_src(&src, tp->name);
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
    sapp_auth_ok_src(&src);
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
