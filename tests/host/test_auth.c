/* sapp_auth_password() when NVS cannot be written (issue 84): the password made this boot is
 * kept and returned on every call, so the one on the screen matches what sapp_auth_check()
 * accepts. With working NVS the saved value is returned as before. sapp_core/auth.c runs on the
 * PC against a one-key fake of cfg_get_str/cfg_set_str. */
#include <string.h>
#include "t.h"
#include "sapp_auth.h"
#include "sapp_console.h"
#include "sapp_settings.h"

static char s_val[32];
static int s_have, s_fail_writes, s_sets;

int64_t esp_timer_get_time(void) { return 0; }
/* The only source of what must not be guessed: bytes 0, 1, 2, ... and first some that would favour a few letters. */
static uint8_t s_next = 246;
static int s_locked_draws;
extern int t_critical;                      /* stubs: inside a critical section */
void sapp_random(void *out, size_t len)
{
    s_locked_draws += t_critical;
    for (size_t i = 0; i < len; i++) {
        ((uint8_t *)out)[i] = s_next++;
    }
}
bool cfg_get_str(const char *key, char *out, size_t len)
{
    if (strcmp(key, "admin_pass") || !s_have) {
        return false;
    }
    snprintf(out, len, "%s", s_val);
    return true;
}
esp_err_t cfg_set_str(const char *key, const char *val)
{
    (void)key;
    s_sets++;
    if (s_fail_writes) {
        return ESP_FAIL;
    }
    snprintf(s_val, sizeof(s_val), "%s", val);
    s_have = 1;
    return ESP_OK;
}
void console_register(const char *n, const char *h, console_fn_t f) { (void)n; (void)h; (void)f; }
void console_ok(const char *fmt, ...) { (void)fmt; }
void console_err(const char *fmt, ...) { (void)fmt; }
console_tp_t *console_current(void) { return NULL; }
console_tp_t *console_usj(void) { return NULL; }

static int alphabet_ok(const char *p)
{
    return strlen(p) == 10 && strspn(p, "abcdefghjkmnpqrstuvwxyz23456789") == 10;
}

int main(void)
{
    char a[65], b[65], c[65];

    /* NVS cannot be written: every call gives the same password, and it signs in. */
    s_fail_writes = 1;
    sapp_auth_password(a, sizeof(a));
    sapp_auth_password(b, sizeof(b));
    sapp_auth_password(c, sizeof(c));
    CHECK(alphabet_ok(a));
    /* 246 and 247 are the last fair ones of 256 (8 x 31), 248 to 255 are left out. */
    CHECK(!strcmp(a, "89abcdefgh") && !s_locked_draws);
    char hex[2 * 40 + 1];
    s_next = 0;
    sapp_random_hex(hex, 40);
    CHECK(strlen(hex) == 80 && !strncmp(hex, "000102030405", 12) && !strcmp(hex + 74, "252627"));
    CHECK(!strcmp(a, b) && !strcmp(b, c));
    CHECK(s_sets == 1);
    CHECK(sapp_auth_check(a));
    CHECK(!sapp_auth_check("wrongpass1"));
    CHECK(!sapp_auth_check(""));

    /* NVS works again: the first call saves the one made this boot, and later calls read it. */
    s_fail_writes = 0;
    s_have = 0;
    sapp_auth_password(b, sizeof(b));
    CHECK(!strcmp(a, b));
    CHECK(!s_have);
    CHECK(sapp_auth_check(a));

    /* A saved password wins over the one made this boot. */
    s_have = 1;
    strcpy(s_val, "savedpass9");
    sapp_auth_password(b, sizeof(b));
    CHECK(!strcmp(b, "savedpass9"));
    CHECK(sapp_auth_check("savedpass9"));
    CHECK(!sapp_auth_check(a));
    return DONE();
}
