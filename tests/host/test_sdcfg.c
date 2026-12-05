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
const sapp_info_t *sapp_info(void) { return &s_info; }

static bool s_nvs_ok;
static int s_stored;
esp_err_t cfg_set_str(const char *key, const char *val)
{
    (void)key;
    (void)val;
    if (!s_nvs_ok) {
        return ESP_FAIL;
    }
    s_stored++;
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
    static char buf[1024];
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

    snprintf(cmd, sizeof(cmd), "rm -rf %s", s_dir);
    CHECK(system(cmd) == 0);
    return DONE();
}
