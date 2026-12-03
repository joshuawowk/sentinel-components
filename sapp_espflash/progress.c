/* Progress maths, see progress.h. */
#include <stdio.h>
#include "progress.h"

#define RATE_WINDOW_MS 500

void prog_init(prog_t *p, uint64_t total_raw, uint32_t now_ms)
{
    *p = (prog_t){.total = total_raw, .t0_ms = now_ms, .rate_t_ms = now_ms, .now_ms = now_ms};
}

void prog_set(prog_t *p, uint64_t done_raw, uint64_t wire_total, uint32_t now_ms)
{
    if (done_raw > p->total) {
        done_raw = p->total;
    }
    if (done_raw > p->done) {           /* never goes back */
        p->done = done_raw;
    }
    p->now_ms = now_ms;
    uint32_t dt = now_ms - p->rate_t_ms;
    if (dt >= RATE_WINDOW_MS && wire_total >= p->rate_wire) {
        uint32_t inst = (uint32_t)((wire_total - p->rate_wire) * 1000u / dt);
        p->rate_bps = p->rate_bps ? (p->rate_bps * 3u + inst) / 4u : inst;
        p->rate_t_ms = now_ms;
        p->rate_wire = wire_total;
    }
}

int prog_percent(const prog_t *p)
{
    if (p->total == 0) {
        return 0;
    }
    if (p->done >= p->total) {
        return 100;
    }
    int v = (int)(p->done * 100u / p->total);
    return v > 99 ? 99 : v;
}

uint32_t prog_rate(const prog_t *p)
{
    return p->rate_bps;
}

int32_t prog_eta_s(const prog_t *p)
{
    uint32_t el = p->now_ms - p->t0_ms;
    if (p->total && p->done >= p->total) {
        return 0;
    }
    if (p->done == 0 || el < 1000) {
        return -1;
    }
    uint64_t left_ms = (p->total - p->done) * el / p->done;
    return (int32_t)((left_ms + 999) / 1000);
}

uint64_t prog_scale(uint64_t wire_done, uint64_t wire_total, uint64_t raw_total)
{
    if (wire_total == 0 || wire_done >= wire_total) {
        return raw_total;
    }
    return raw_total * wire_done / wire_total;
}

void fmt_rate(char *out, size_t cap, uint32_t bps)
{
    if (bps >= 1024 * 1024) {
        snprintf(out, cap, "%u.%u MB/s", (unsigned)(bps / (1024 * 1024)), (unsigned)(bps % (1024 * 1024) * 10 / (1024 * 1024)));
    } else if (bps >= 1024) {
        snprintf(out, cap, "%u.%u KB/s", (unsigned)(bps / 1024), (unsigned)(bps % 1024 * 10 / 1024));
    } else {
        snprintf(out, cap, "%u B/s", (unsigned)bps);
    }
}

void fmt_size(char *out, size_t cap, uint64_t b)
{
    if (b >= 1024ull * 1024) {
        snprintf(out, cap, "%u.%u MB", (unsigned)(b / (1024 * 1024)), (unsigned)(b % (1024 * 1024) * 10 / (1024 * 1024)));
    } else if (b >= 1024) {
        snprintf(out, cap, "%u KB", (unsigned)((b + 512) / 1024));
    } else {
        snprintf(out, cap, "%u B", (unsigned)b);
    }
}

void fmt_eta(char *out, size_t cap, int32_t s)
{
    if (s < 0) {
        snprintf(out, cap, "--");
    } else if (s >= 3600) {
        snprintf(out, cap, "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
    } else {
        snprintf(out, cap, "%d:%02d", (int)(s / 60), (int)(s % 60));
    }
}
