/*
 * sapp_radio: the transmit log (sapp_radio.h, "Transmit log"). Transmits the C5 accepted, merged
 * into bursts: the same module, frequency, power and region, each within QUIET_MS of the last, for
 * at most LONGEST_MS. The last RING bursts stay in RAM for the console; each closed burst is also
 * appended to <CONFIG_SAPP_RADIO_TXLOG_DIR>/<app id>.csv when the card is there.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sdkconfig.h"
#include "srp_msg.h"
#include "radio_txlog.h"

static const char *TAG = "radio";

#define RING        32
#define QUIET_MS    1000u
#define LONGEST_MS  60000u
#define WRITE_EVERY 500u
#define RETRY_MS    10000u          /* the card was not there: try again after this */

typedef struct {
    uint32_t seq;
    int64_t unix_s;             /* the first transmit; 0 when the clock was not set */
    uint32_t first_ms, last_ms; /* uptime */
    char module[8];
    uint32_t freq_hz;
    int16_t chip_dbm;
    uint8_t region;
    uint32_t sends, packets, bytes;
} rec_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static rec_t s_ring[RING];
static int s_head, s_count;
static rec_t s_open;                /* the burst being merged; sends 0: none */
static uint32_t s_seq, s_written;   /* the last burst closed, and the last one written */
static uint32_t s_next_write, s_next_try;
static bool s_waiting;               /* the last write could not open the file */
static bool s_warned;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static const char *region_name(uint8_t r)
{
    return r == SRP_REGION_LAB ? "lab" : r == SRP_REGION_US_CA ? "us_ca" : "none";
}

/* With s_mux held. */
static void close_open(void)
{
    s_open.seq = ++s_seq;
    s_ring[s_head] = s_open;
    s_head = (s_head + 1) % RING;
    if (s_count < RING) {
        s_count++;
    }
    s_open.sends = 0;
}

void txlog_note(const char *module, uint32_t freq_hz, int16_t chip_dbm, uint8_t region, uint32_t packets,
                uint32_t bytes)
{
    uint32_t now = now_ms();
    time_t t = time(NULL);
    portENTER_CRITICAL(&s_mux);
    rec_t *o = &s_open;
    if (o->sends && !strcmp(o->module, module) && o->freq_hz == freq_hz && o->chip_dbm == chip_dbm &&
        o->region == region && now - o->last_ms < QUIET_MS && now - o->first_ms < LONGEST_MS) {
        o->sends++;
        o->packets += packets;
        o->bytes += bytes;
        o->last_ms = now;
    } else {
        if (o->sends) {
            close_open();
        }
        memset(o, 0, sizeof(*o));
        strlcpy(o->module, module, sizeof(o->module));
        o->unix_s = t > 1700000000 ? (int64_t)t : 0;      /* before 2023: the clock was never set */
        o->first_ms = o->last_ms = now;
        o->freq_hz = freq_hz;
        o->chip_dbm = chip_dbm;
        o->region = region;
        o->sends = 1;
        o->packets = packets;
        o->bytes = bytes;
    }
    portEXIT_CRITICAL(&s_mux);
}

static int line(char *out, size_t cap, const rec_t *r)
{
    char when[24] = "-", dbm[8] = "-";
    if (r->unix_s) {
        time_t t = (time_t)r->unix_s;
        struct tm tm;
        gmtime_r(&t, &tm);
        strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &tm);
    }
    if (r->chip_dbm == TXLOG_DBM_MIN) {
        strlcpy(dbm, "min", sizeof(dbm));
    } else if (r->chip_dbm != TXLOG_DBM_UNKNOWN) {
        snprintf(dbm, sizeof(dbm), "%d", r->chip_dbm);
    }
    uint32_t span = (r->last_ms - r->first_ms) / 100;     /* tenths of a second */
    return snprintf(out, cap, "%s,%u,%s,%u,%s,%s,%u,%u,%u,%u.%u", when, (unsigned)(r->first_ms / 1000), r->module,
                    (unsigned)r->freq_hz, dbm, region_name(r->region), (unsigned)r->sends, (unsigned)r->packets,
                    (unsigned)r->bytes, (unsigned)(span / 10), (unsigned)(span % 10));
}

#define HEADER "time,uptime_s,module,freq_hz,chip_dbm,region,sends,packets,bytes,span_s"

/* Make each directory of path that is missing (errors are left to fopen). */
static void make_dirs(const char *dir)
{
    char p[160];
    strlcpy(p, dir, sizeof(p));
    for (char *s = strchr(p + 1, '/'); ; s = strchr(s + 1, '/')) {
        if (s) {
            *s = 0;
        }
        mkdir(p, 0775);
        if (!s) {
            break;
        }
        *s = '/';
    }
}

/* False when the file could not be opened: nothing was written, and the caller tries again. */
static bool append(const rec_t *recs, int n)
{
    const char *dir = CONFIG_SAPP_RADIO_TXLOG_DIR;
    const sapp_info_t *app = sapp_info();
    if (!dir[0]) {
        return true;                    /* RAM only */
    }
    char path[192];
    snprintf(path, sizeof(path), "%s/%s.csv", dir, app && app->id ? app->id : "app");
    struct stat st;
    bool fresh = stat(path, &st) != 0 || st.st_size == 0;
    FILE *f = fopen(path, "a");
    if (!f) {
        make_dirs(dir);
        f = fopen(path, "a");
    }
    if (!f) {
        if (!s_warned) {
            ESP_LOGW(TAG, "transmit log: %s: %s (kept in RAM, tried again)", path, strerror(errno));
            s_warned = true;
        }
        return false;
    }
    s_warned = false;
    bool ok = true;
    if (fresh) {
        ok = fprintf(f, HEADER "\n") > 0;
    }
    char buf[160];
    for (int i = 0; i < n && ok; i++) {
        line(buf, sizeof(buf), &recs[i]);
        ok = fprintf(f, "%s\n", buf) > 0;
    }
    if (fclose(f) != 0 || !ok) {
        ESP_LOGW(TAG, "transmit log: %s: write failed", path);     /* not tried again: no duplicates */
    }
    return true;
}

void txlog_tick(void)
{
    uint32_t now = now_ms();
    if ((int32_t)(now - s_next_write) < 0) {
        return;
    }
    s_next_write = now + WRITE_EVERY;
    static rec_t out[RING];
    int n = 0;
    portENTER_CRITICAL(&s_mux);
    if (s_open.sends && (now - s_open.last_ms >= QUIET_MS || now - s_open.first_ms >= LONGEST_MS)) {
        close_open();
    }
    for (int i = 0; i < s_count; i++) {
        const rec_t *r = &s_ring[(s_head - s_count + i + RING) % RING];
        if (r->seq > s_written) {
            out[n++] = *r;
        }
    }
    uint32_t last = s_seq;
    portEXIT_CRITICAL(&s_mux);
    if (n && (!s_waiting || (int32_t)(now - s_next_try) >= 0)) {
        s_waiting = !append(out, n);    /* no card: kept while among the last RING, tried again */
        if (s_waiting) {
            s_next_try = now + RETRY_MS;
        } else {
            s_written = last;
        }
    }
}

void txlog_print(void)
{
    static rec_t recs[RING + 1];
    int n = 0;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < s_count; i++) {
        recs[n++] = s_ring[(s_head - s_count + i + RING) % RING];
    }
    if (s_open.sends) {
        recs[n++] = s_open;
    }
    portEXIT_CRITICAL(&s_mux);
    console_line(HEADER);
    char buf[160];
    for (int i = 0; i < n; i++) {
        line(buf, sizeof(buf), &recs[i]);
        console_line("%s", buf);
    }
    console_ok("radio txlog: %d bursts", n);
}
