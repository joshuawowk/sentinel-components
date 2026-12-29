/* sapp_core/sdcfg.c: SD card settings import. Secrets are blanked in the .done file whether
 * or not they were imported, up to the real end of the value. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "t.h"
#include "sapp.h"
#include "sapp_settings.h"

int sapp_sdcfg_import(const char *mount);

static const sapp_info_t s_info = {.name = "Test", .id = "test"};
static const sapp_info_t *s_app = &s_info;
const sapp_info_t *sapp_info(void) { return s_app; }

static bool s_nvs_ok;
static int s_stored;
static char s_last_key[32];
static size_t s_last_len;
static char s_stored_keys[512];     /* every key stored, comma-separated */
esp_err_t cfg_set_str(const char *key, const char *val)
{
    if (!s_nvs_ok) {
        return ESP_FAIL;
    }
    s_stored++;
    snprintf(s_last_key, sizeof(s_last_key), "%s", key);
    s_last_len = strlen(val);
    strncat(s_stored_keys, key, sizeof(s_stored_keys) - strlen(s_stored_keys) - 2);
    strcat(s_stored_keys, ",");
    return ESP_OK;
}

bool cfg_is_secret(const char *key)
{
    static const char *const sfx[] = {"_pass", "_pw", "_token", "_key"};
    size_t n = strlen(key);
    for (int i = 0; i < 4; i++) {
        size_t m = strlen(sfx[i]);
        if (n >= m && strcmp(key + n - m, sfx[i]) == 0) {
            return true;
        }
    }
    return false;
}

static char s_dir[64];

static void write_ini(const char *text)
{
    char p[128];
    snprintf(p, sizeof(p), "%s/sentinel/test.ini", s_dir);
    FILE *f = fopen(p, "w");
    fputs(text, f);
    fclose(f);
}

static char *read_done(void)
{
    static char buf[8192];
    char p[128];
    snprintf(p, sizeof(p), "%s/sentinel/test.ini.done", s_dir);
    FILE *f = fopen(p, "r");
    if (!f) {
        return NULL;
    }
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = 0;
    fclose(f);
    return buf;
}

/* Run the import with the log (stderr) captured; the text is left in log, NUL-terminated. */
static char s_log[4096];
static int run_import(void)
{
    char p[128];
    snprintf(p, sizeof(p), "%s/log.txt", s_dir);
    fflush(stderr);
    int saved = dup(2);
    FILE *lf = fopen(p, "w");
    dup2(fileno(lf), 2);
    fclose(lf);
    s_stored = 0;
    s_stored_keys[0] = 0;
    int n = sapp_sdcfg_import(s_dir);
    fflush(stderr);
    dup2(saved, 2);
    close(saved);
    lf = fopen(p, "r");
    size_t got = fread(s_log, 1, sizeof(s_log) - 1, lf);
    s_log[got] = 0;
    fclose(lf);
    return n;
}

/* "<key>=" followed by len chars of 'v', with an 'M' marker string "MARKER" at offset at. */
static char *long_value(char *out, const char *key, size_t len, size_t at)
{
    size_t k = strlen(key);
    memcpy(out, key, k);
    out[k++] = '=';
    memset(out + k, 'v', len);
    if (at) {
        memcpy(out + k + at, "MARKER", 6);
    }
    out[k + len] = 0;
    return out;
}

int main(void)
{
    snprintf(s_dir, sizeof(s_dir), "/tmp/test_sdcfg_%d", (int)getpid());
    char cmd[160];
    snprintf(cmd, sizeof(cmd), "mkdir -p %s/sentinel", s_dir);
    CHECK(system(cmd) == 0);

    /* Imported: a secret blanked, the line break kept; a plain value left. */
    s_nvs_ok = true;
    s_stored = 0;
    write_ini("host=tab5\nwifi_pass=hunter2\n");
    CHECK(sapp_sdcfg_import(s_dir) == 2);
    char *d = read_done();
    CHECK(d && strcmp(d, "host=tab5\nwifi_pass=       \n") == 0);

    /* The last line without a line break: blanked whole. CRLF lines keep their CRLF. */
    write_ini("a_key=xy\r\nwifi_pass=hunter2X");
    CHECK(sapp_sdcfg_import(s_dir) == 2);
    d = read_done();
    CHECK(d && strcmp(d, "a_key=  \r\nwifi_pass=        ") == 0);

    /* A key that is not a setting name (too long, or a bad character): not imported, but
     * its secret value is still blanked. */
    s_stored = 0;
    write_ini("mqtt_broker_pass=s3cret\nWiFi-Pass=abc\n");
    CHECK(sapp_sdcfg_import(s_dir) == 0);
    CHECK(s_stored == 0);
    d = read_done();
    CHECK(d && strcmp(d, "mqtt_broker_pass=      \nWiFi-Pass=   \n") == 0);

    /* NVS unavailable: nothing stored, the secret blanked anyway. */
    s_nvs_ok = false;
    write_ini("host=x\napi_token=\"tok\"\n");
    CHECK(sapp_sdcfg_import(s_dir) == 0);
    d = read_done();
    CHECK(d && strcmp(d, "host=x\napi_token=     \n") == 0);

    static char big[8192], doc[9000];
    /* A secret over the old 256-byte buffer but within the new one (300 chars, marker at 270):
     * stored whole, and blanked to its end in .ini.done (it used to leak past byte 255). */
    s_nvs_ok = true;
    long_value(big, "s1_url_key", 300, 270);
    snprintf(doc, sizeof(doc), "a=1\n%s\nb=2\n", big);
    write_ini(doc);
    CHECK(run_import() == 3);
    CHECK(strcmp(s_stored_keys, "a,s1_url_key,b,") == 0);
    d = read_done();
    CHECK(d && strstr(d, "MARKER") == NULL && strchr(d, 'v') == NULL);

    /* A line longer than the read buffer: a 1500-char secret with a marker past 1023, and a
     * 5000-char one: nothing of the value reaches .ini.done, nothing is stored, the key
     * stays, the next line is read. */
    const size_t lens[] = {1500, 5000};
    const size_t marks[] = {1100, 4500};
    for (int i = 0; i < 2; i++) {
        s_nvs_ok = true;
        long_value(big, "s1_url_key", lens[i], marks[i]);
        snprintf(doc, sizeof(doc), "a=1\n%s\nb=2\n", big);
        write_ini(doc);
        CHECK(run_import() == 2);
        CHECK(strcmp(s_stored_keys, "a,b,") == 0);
        CHECK(strstr(s_log, "s1_url_key: value too long, not imported") != NULL);
        CHECK(strstr(s_log, "vvv") == NULL && strstr(s_log, "MARKER") == NULL);
        d = read_done();
        CHECK(d && strstr(d, "MARKER") == NULL && strchr(d, 'v') == NULL);
        char want[9000];
        snprintf(want, sizeof(want), "a=1\ns1_url_key=%*s\nb=2\n", (int)lens[i], "");
        CHECK(d && strcmp(d, want) == 0);
    }

    /* Same with CRLF breaks, a break split from its CR at the buffer end, and no break at the
     * end of the file. */
    long_value(big, "api_token", 2000, 1500);
    snprintf(doc, sizeof(doc), "%s\r\nb=2\r\n", big);
    write_ini(doc);
    CHECK(run_import() == 1);
    d = read_done();
    CHECK(d && strstr(d, "MARKER") == NULL && strstr(d, "\r\nb=2\r\n") != NULL);
    CHECK(d && strlen(d) == strlen(doc));
    long_value(big, "api_token", 2000, 1500);
    write_ini(big);
    CHECK(run_import() == 0);
    d = read_done();
    CHECK(d && strlen(d) == strlen(big) && strstr(d, "MARKER") == NULL && strchr(d, 'v') == NULL);
    for (size_t vl = 1000; vl <= 1030; vl++) {       /* around the 1023-char buffer edge */
        long_value(big, "x_key", vl - 6, 0);         /* line = "x_key=" + value = vl chars */
        snprintf(doc, sizeof(doc), "%s\r\nb=2\n", big);
        write_ini(doc);
        CHECK(run_import() == (vl <= 1022 ? 2 : 1));
        d = read_done();
        CHECK(d && strchr(d, 'v') == NULL && strstr(d, "\r\nb=2\n") != NULL);
        CHECK(d && strlen(d) == strlen(doc));
    }

    /* A long value of a plain (not secret) key: not stored, not truncated into the store,
     * logged without the value; the line after it is imported. */
    long_value(big, "s1_url", 1500, 1200);
    snprintf(doc, sizeof(doc), "%s\nnext=ok\n", big);
    write_ini(doc);
    CHECK(run_import() == 1);
    CHECK(strcmp(s_stored_keys, "next,") == 0);
    CHECK(strstr(s_log, "s1_url: value too long, not imported") != NULL);
    CHECK(strstr(s_log, "vvv") == NULL);
    d = read_done();
    CHECK(d && strcmp(d, doc) == 0);

    /* A long line with no "=" in its first part: it might hold a secret, so all of it is
     * blanked and nothing is imported. */
    memset(big, 'z', 3000);
    big[3000] = 0;
    memcpy(big + 2500, "MARKER", 6);
    snprintf(doc, sizeof(doc), "%s\nnext=ok\n", big);
    write_ini(doc);
    CHECK(run_import() == 1);
    d = read_done();
    CHECK(d && strstr(d, "MARKER") == NULL && strchr(d, 'z') == NULL && strstr(d, "\nnext=ok\n"));

    /* A value just under the limit is still imported whole. */
    long_value(big, "note", 1000, 0);
    snprintf(doc, sizeof(doc), "%s\n", big);
    write_ini(doc);
    CHECK(run_import() == 1);
    CHECK(s_last_len == 1000 && strcmp(s_last_key, "note") == 0);

    /* An app without an id has no file, and its sapp_info() may be NULL. */
    write_ini("a=1\n");
    s_app = NULL;
    CHECK(sapp_sdcfg_import(s_dir) == 0);
    s_app = &(sapp_info_t){.name = "", .id = ""};
    CHECK(sapp_sdcfg_import(s_dir) == 0);
    s_app = &s_info;
    CHECK(sapp_sdcfg_import(s_dir) == 1);

    snprintf(cmd, sizeof(cmd), "rm -rf %s", s_dir);
    CHECK(system(cmd) == 0);
    return DONE();
}
