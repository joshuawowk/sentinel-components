/*
 * The app-password lockout, per source: plain C with no ESP-IDF includes, so tests/host builds it
 * on a PC. sapp_auth wraps it with the clock and a lock; see sapp_auth.h.
 *
 * Each source (a peer IP address, a console transport) has its own count: 5 wrong passwords
 * within 60 s block that source for 60 s, and while it is blocked even the right password from it
 * is refused. A block on one source never refuses another. The table is small and bounded: a new
 * source takes a free slot, else the oldest slot that is not blocked, else the oldest slot.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAPP_AL_FAILS 5
#define SAPP_AL_WINDOW_US (60 * 1000000LL)
#define SAPP_AL_BLOCK_US (60 * 1000000LL)
#define SAPP_AL_SOURCES 8

typedef enum {
    SAPP_AUTH_SRC_UNKNOWN = 0,      /* no address known: one shared source */
    SAPP_AUTH_SRC_IP,               /* id: the peer's address, IPv4 in the first 4 bytes */
    SAPP_AUTH_SRC_TRANSPORT,        /* id: which transport (a console port) */
    SAPP_AUTH_SRC_APP,              /* the calls without a source (an app's own login) */
} sapp_auth_src_kind_t;

typedef struct {
    uint8_t kind;                   /* sapp_auth_src_kind_t */
    uint8_t id[16];
} sapp_auth_src_t;

typedef struct {
    sapp_auth_src_t src;
    int64_t fail_us[SAPP_AL_FAILS]; /* times of the last wrong passwords, 0 = none */
    int next;
    int64_t blocked_until_us;
    int64_t seen_us;                /* last wrong password; 0 = free slot */
} sapp_al_slot_t;

typedef struct {
    sapp_al_slot_t s[SAPP_AL_SOURCES];
} sapp_authlock_t;

/* The caller passes the time (microseconds, > 0) and serialises calls. */
void sapp_al_init(sapp_authlock_t *l);
/* Whole seconds left of this source's block, rounded up; 0 when not blocked. */
int sapp_al_retry_s(const sapp_authlock_t *l, const sapp_auth_src_t *src, int64_t now_us);
/* A wrong password from src. True when this one started a block. */
bool sapp_al_fail(sapp_authlock_t *l, const sapp_auth_src_t *src, int64_t now_us);
/* A right password from src: its wrong ones are forgotten (a running block stays). */
void sapp_al_ok(sapp_authlock_t *l, const sapp_auth_src_t *src);

#ifdef __cplusplus
}
#endif
