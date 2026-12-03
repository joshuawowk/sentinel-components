/*
 * Progress, speed and time left of a flash job, and how they are written. Plain integer maths
 * with no ESP-IDF dependency (tests/host/test_progress.c).
 *
 * Progress counts the bytes of the images as they are on the card ("raw"); a compressed write sends
 * fewer ("wire"), so the speed is of the wire and the percentage follows the raw bytes the wire
 * bytes stand for (prog_scale).
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t total, done;           /* raw bytes */
    uint32_t t0_ms;
    uint32_t rate_t_ms;
    uint64_t rate_wire;
    uint32_t rate_bps;              /* smoothed wire bytes per second */
    uint32_t now_ms;
} prog_t;

void prog_init(prog_t *p, uint64_t total_raw, uint32_t now_ms);
/* done_raw: raw bytes finished so far; wire_total: bytes actually sent so far, over the whole job. */
void prog_set(prog_t *p, uint64_t done_raw, uint64_t wire_total, uint32_t now_ms);
/* 0..100; 100 only when everything is done. */
int prog_percent(const prog_t *p);
uint32_t prog_rate(const prog_t *p);
/* Seconds left, or -1 when it is too early to say. */
int32_t prog_eta_s(const prog_t *p);
/* The raw bytes that `wire_done` of `wire_total` bytes stand for in a region of `raw_total` bytes. */
uint64_t prog_scale(uint64_t wire_done, uint64_t wire_total, uint64_t raw_total);

void fmt_rate(char *out, size_t cap, uint32_t bytes_per_s);    /* "86.4 KB/s" */
void fmt_size(char *out, size_t cap, uint64_t bytes);          /* "1.9 MB", "512 KB", "300 B" */
void fmt_eta(char *out, size_t cap, int32_t seconds);          /* "1:05", "--" when unknown */

#ifdef __cplusplus
}
#endif
