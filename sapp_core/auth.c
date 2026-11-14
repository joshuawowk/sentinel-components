#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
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

esp_err_t sapp_auth_set(const char *password)
{
    size_t n = strlen(password);
    if (n < 6 || n > 64) {
        return ESP_ERR_INVALID_ARG;
    }
    return cfg_set_str(KEY, password);
}

/*
 * password            show it - only on a USB console (physical access)
 * password NEW        set it (6-64 characters)
 */
static void cmd_password(int argc, char **argv)
{
    console_tp_t *tp = console_current();
    bool local = tp && !strncmp(tp->name, "usb", 3);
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
        console_err("the password is shown only on a USB console");
        return;
    }
    char pw[65];
    sapp_auth_password(pw, sizeof(pw));
    console_ok("password %s", pw);
}

void sapp_auth_register_cmds(void)
{
    console_register("password", "password [NEW]: show (USB only) or set the app password", cmd_password);
}
