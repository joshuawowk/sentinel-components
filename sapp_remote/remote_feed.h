/*
 * What sapp_remote keeps for the companion app: the phone's last position and the app's alerts.
 * Plain C (no locking: the caller holds its own), host-tested (tests/host/test_remote_feed.c).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RF_TITLE_MAX 48             /* bytes, without the NUL */
#define RF_TEXT_MAX  200
#define RF_ALERTS    16

typedef struct {
    double lat, lon;                /* degrees */
    float acc_m;                    /* horizontal accuracy */
    float alt_m, speed_mps, course_deg;     /* NAN when not sent */
    uint32_t time;                  /* Unix seconds of the fix, by the phone's clock */
} rf_fix_t;

/* The body of POST /api/v1/location: {"lat", "lon", "acc_m", "time", "alt_m"?, "speed_mps"?,
 * "course_deg"?}. False when a required value is missing or any value is out of range: lat
 * -90..90, lon -180..180, acc_m 0..100000, time 1700000000..4000000000, alt_m -1000..100000,
 * speed_mps 0..1000, course_deg 0..360. */
bool rf_fix_parse(const char *body, size_t len, rf_fix_t *out);

typedef struct {
    uint32_t seq;                   /* 0: empty */
    uint32_t time;                  /* Unix seconds, 0 while the clock is unset */
    char title[RF_TITLE_MAX + 1];
    char text[RF_TEXT_MAX + 1];
} rf_alert_t;

typedef struct {
    rf_alert_t a[RF_ALERTS];
    uint32_t seq;                   /* the newest one's; 0: none yet */
} rf_ring_t;

/* Add one; the oldest goes when the ring is full. Title and text are cut to their maximum at a
 * UTF-8 character boundary; control characters become spaces. Returns its seq. */
uint32_t rf_alert_add(rf_ring_t *r, uint32_t time, const char *title, const char *text);

/* The answer to GET /api/v1/alerts?after=<after>: {"run", "seq", "alerts": [{"seq", "time",
 * "title", "text"}]}, the kept alerts newer than `after`, oldest first. The length written, or 0
 * when it does not fit in cap (RF_JSON_MAX always does). */
#define RF_JSON_MAX (64 + RF_ALERTS * (64 + 6 * (RF_TITLE_MAX + RF_TEXT_MAX)))
size_t rf_alerts_json(const rf_ring_t *r, const char *run, uint32_t after, char *out, size_t cap);
