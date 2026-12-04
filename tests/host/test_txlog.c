/* sapp_radio/txlog.c: bursts merged and split, the CSV on the card, the RAM copy for the console. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "radio_txlog.h"
#include "sapp.h"
#include "srp_msg.h"
#include "t.h"

static int64_t s_now_us;
int64_t esp_timer_get_time(void) { return s_now_us; }
static const sapp_info_t s_info = {"Test", "tst"};
const sapp_info_t *sapp_info(void) { return &s_info; }
static char s_out[4096];
static void out(const char *f, va_list a)
{
    size_t n = strlen(s_out);
    vsnprintf(s_out + n, sizeof(s_out) - n, f, a);
    strncat(s_out, "\n", sizeof(s_out) - strlen(s_out) - 1);
}
void console_line(const char *f, ...) { va_list a; va_start(a, f); out(f, a); va_end(a); }
void console_ok(const char *f, ...) { va_list a; va_start(a, f); out(f, a); va_end(a); }

static void at(uint32_t ms) { s_now_us = (int64_t)ms * 1000; }

static int read_csv(char lines[][160], int max)
{
    FILE *f = fopen(CONFIG_SAPP_RADIO_TXLOG_DIR "/tst.csv", "r");
    int n = 0;
    while (f && n < max && fgets(lines[n], 160, f)) {
        lines[n][strcspn(lines[n], "\n")] = 0;
        n++;
    }
    if (f) {
        fclose(f);
    }
    return n;
}

/* The fields after the time and uptime: "module,freq,dbm,region,sends,packets,bytes,span". */
static const char *tail(const char *line)
{
    const char *p = strchr(line, ',');
    return p ? strchr(p + 1, ',') + 1 : "";
}

int main(void)
{
    remove(CONFIG_SAPP_RADIO_TXLOG_DIR "/tst.csv");
    at(1000);
    txlog_note("cc1101", 433920000, -30, SRP_REGION_US_CA, 3, 30);
    at(1500);
    txlog_note("cc1101", 433920000, -30, SRP_REGION_US_CA, 1, 10);         /* within 1 s: merged */
    at(1700);
    txlog_tick();                                                           /* still open: nothing written */
    char l[80][160];
    CHECK(read_csv(l, 80) == 0);
    at(2400);
    txlog_note("nrf24", 2440000000u, -18, SRP_REGION_US_CA, 1, 32);        /* another module: a new burst */
    at(2600);
    txlog_note("nrf24", 2440000000u, -18, SRP_REGION_LAB, 1, 32);          /* another region: a new burst */
    at(3700);
    txlog_tick();
    int n = read_csv(l, 80);
    CHECK(n == 4);
    CHECK(!strcmp(l[0], "time,uptime_s,module,freq_hz,chip_dbm,region,sends,packets,bytes,span_s"));
    CHECK(!strcmp(tail(l[1]), "cc1101,433920000,-30,us_ca,2,4,40,0.5"));
    CHECK(!strcmp(tail(l[2]), "nrf24,2440000000,-18,us_ca,1,1,32,0.0"));
    CHECK(!strcmp(tail(l[3]), "nrf24,2440000000,-18,lab,1,1,32,0.0"));
    CHECK(l[1][0] == '-' || l[1][4] == '-');                                /* "-" without a clock, or a date */

    /* A transmit every 0.9 s for 70 s: one line a minute at most. The power is not known. */
    unsigned sent = 0;
    for (uint32_t t = 4000; t <= 74000; t += 900, sent++) {
        at(t);
        txlog_note("cc1101", 433920000, TXLOG_DBM_UNKNOWN, SRP_REGION_LAB, 1, 5);
    }
    at(80000);
    txlog_tick();
    n = read_csv(l, 80);
    CHECK(n == 6);
    CHECK(!strncmp(tail(l[4]), "cc1101,433920000,-,lab,", 23));
    CHECK(strstr(l[4], ",59.") != NULL || strstr(l[4], ",60.") != NULL);
    unsigned s4 = 0, s5 = 0;
    sscanf(tail(l[4]), "%*[^,],%*[^,],%*[^,],%*[^,],%u", &s4);
    sscanf(tail(l[5]), "%*[^,],%*[^,],%*[^,],%*[^,],%u", &s5);
    CHECK(s4 + s5 == sent);                                                 /* every transmit counted once */

    /* Written once: another tick adds nothing. */
    at(90000);
    txlog_tick();
    CHECK(read_csv(l, 80) == 6);

    /* The console's copy: the header, the five bursts, the count. */
    s_out[0] = 0;
    txlog_print();
    CHECK(strstr(s_out, "radio txlog: 5 bursts") != NULL);

    /* No card (a file where the folder goes): kept, and written once the card is back. The
     * CC1101's minimum power reads "min". */
    remove(CONFIG_SAPP_RADIO_TXLOG_DIR "/tst.csv");
    remove(CONFIG_SAPP_RADIO_TXLOG_DIR);
    FILE *blk = fopen(CONFIG_SAPP_RADIO_TXLOG_DIR, "w");
    CHECK(blk != NULL);
    if (blk) {
        fclose(blk);
    }
    at(100000);
    txlog_note("cc1101", 433920000, TXLOG_DBM_MIN, SRP_REGION_US_CA, 1, 5);
    at(101500);
    txlog_tick();                                                           /* closed, not written */
    remove(CONFIG_SAPP_RADIO_TXLOG_DIR);                                   /* the card is back */
    at(105000);
    txlog_tick();                                                           /* tried again after 10 s */
    CHECK(read_csv(l, 80) == 0);
    at(112000);
    txlog_tick();
    n = read_csv(l, 80);
    CHECK(n == 2);
    CHECK(n == 2 && !strcmp(tail(l[1]), "cc1101,433920000,min,us_ca,1,1,5,0.0"));
    at(130000);
    txlog_tick();
    CHECK(read_csv(l, 80) == 2);                                            /* once */
    return DONE();
}
