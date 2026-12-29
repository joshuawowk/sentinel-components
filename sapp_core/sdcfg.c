#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "sapp.h"
#include "sapp_settings.h"

/*
 * Settings from the SD card: /sdcard/sentinel/<app id>.ini, KEY=VALUE per line, the same
 * format as Sentinel's config.ini (blank lines and lines starting with # or ; are ignored,
 * a value may be "quoted"). Read once: afterwards the file is renamed to <id>.ini.done and
 * every secret value in it (keys ending in _pass, _pw, _token, _key, in any case) is
 * overwritten with spaces, so a password does not stay on the card. That holds whether or not
 * the line was imported (a bad key name, NVS unavailable). Values are never logged.
 */
static const char *TAG = "sdcfg";

static bool valid_key(const char *k)
{
    size_t n = strlen(k);
    if (n == 0 || n > 15) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!(islower((unsigned char)k[i]) || isdigit((unsigned char)k[i]) || k[i] == '_')) {
            return false;
        }
    }
    return true;
}

/* For blanking only: a setting's secret suffix, or a line that merely looks like one (a bad
 * key name such as "wifi-pass" is not imported, but its value is still a password). */
static bool looks_secret(const char *k)
{
    if (cfg_is_secret(k)) {
        return true;
    }
    static const char *const sfx[] = {"pass", "pw", "password", "passwd", "token", "key", "secret", "psk"};
    size_t n = strlen(k);
    for (size_t i = 0; i < sizeof(sfx) / sizeof(sfx[0]); i++) {
        size_t m = strlen(sfx[i]);
        if (n >= m && strcmp(k + n - m, sfx[i]) == 0) {
            return true;
        }
    }
    return false;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) {
        s++;
    }
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) {
        *--e = 0;
    }
    return s;
}

/* Longest logical line read whole (the buffer holds one less, for the NUL). A longer line is
 * never stored: its key is read from the first part, the rest is discarded to the line break. */
#define SDCFG_LINE_MAX 1024

/* Reads one logical line of any length into line (at most cap-1 chars, NUL-terminated).
 * *overflow: the line was longer and the rest was discarded. *eol: the length of the line
 * break that ended the line (0 at the end of the file). False at the end of the file. */
static bool read_line(FILE *f, char *line, size_t cap, bool *overflow, size_t *eol)
{
    *overflow = false;
    *eol = 0;
    if (!fgets(line, (int)cap, f)) {
        return false;
    }
    size_t raw = strlen(line);
    if (raw > 0 && line[raw - 1] == '\n') {
        while (*eol < raw && (line[raw - 1 - *eol] == '\n' || line[raw - 1 - *eol] == '\r')) {
            (*eol)++;
        }
        return true;
    }
    /* No line break: the end of the file, or the buffer is full. */
    int c = raw > 0 ? fgetc(f) : EOF;
    if (c == EOF) {
        while (*eol < raw && line[raw - 1 - *eol] == '\r') {
            (*eol)++;
        }
    } else if (c == '\n') {
        /* The line fills the buffer exactly: not an overflow. */
        *eol = 1;
        for (size_t i = raw; i > 0 && line[i - 1] == '\r'; i--) {
            (*eol)++;
        }
    } else {
        *overflow = true;
        int prev = line[raw - 1];
        while (c != EOF && c != '\n') {
            prev = c;
            c = fgetc(f);
        }
        if (c == '\n') {
            *eol = prev == '\r' ? 2 : 1;
        }
    }
    return true;
}

/* Overwrite [from, to) of the file with spaces, then go back to where reading continues. */
static void blank_range(FILE *f, long from, long to, long resume)
{
    fseek(f, from, SEEK_SET);
    for (long i = from; i < to; i++) {
        fputc(' ', f);
    }
    fflush(f);
    fseek(f, resume, SEEK_SET);
}

int sapp_sdcfg_import(const char *mount)
{
    char path[96], done[104];
    const sapp_info_t *i = sapp_info();
    if (!i || !i->id[0]) {
        ESP_LOGW(TAG, "no app id (sapp_init() or sapp_set_info()): no settings file to look for");
        return 0;
    }
    snprintf(path, sizeof(path), "%s/sentinel/%s.ini", mount, i->id);
    FILE *f = fopen(path, "r+");
    if (!f) {
        return 0;
    }
    int imported = 0, lineno = 0;
    char line[SDCFG_LINE_MAX];
    long pos = 0;
    bool overflow;
    size_t eol;
    while (read_line(f, line, sizeof(line), &overflow, &eol)) {
        lineno++;
        long next = ftell(f);
        char *p = trim(line);
        char *eq = strchr(p, '=');
        if (*p && *p != '#' && *p != ';' && !eq && overflow) {
            /* A long line whose key we cannot see: it may hold a secret, blank all of it. */
            ESP_LOGW(TAG, "%s line %d: too long, not imported", path, lineno);
            blank_range(f, pos, next - (long)eol, next);
        } else if (*p && *p != '#' && *p != ';' && eq) {
            *eq = 0;
            char *key = trim(p), *val = trim(eq + 1);
            for (char *k = key; *k; k++) {
                *k = (char)tolower((unsigned char)*k);
            }
            size_t vl = strlen(val);
            if (!overflow && vl >= 2 && val[0] == '"' && val[vl - 1] == '"') {
                val[vl - 1] = 0;
                val++;
            }
            if (!valid_key(key)) {
                ESP_LOGW(TAG, "%s line %d: not a setting name, skipped", path, lineno);
            } else if (overflow) {
                /* Never store a truncated value. */
                ESP_LOGW(TAG, "%s: value too long, not imported", key);
            } else if (cfg_set_str(key, val) == ESP_OK) {
                imported++;
                ESP_LOGI(TAG, "imported %s", key);
            } else {
                ESP_LOGW(TAG, "%s line %d: %s not stored", path, lineno, key);
            }
            if (looks_secret(key)) {
                /* Blank the value in place, imported or not: from after '=' to the end of
                 * the line (the whole of a long one), keeping the line break (a last line
                 * may have none). */
                blank_range(f, pos + (long)(eq + 1 - line), next - (long)eol, next);
            }
        }
        pos = next;
    }
    fclose(f);
    snprintf(done, sizeof(done), "%s.done", path);
    remove(done);
    rename(path, done);
    ESP_LOGI(TAG, "%d settings from %s", imported, path);
    return imported;
}
