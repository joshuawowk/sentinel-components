/*
 * The plain-C parts of the screen mirror: no ESP-IDF includes, so tests/host builds them on a
 * PC. Input lines from the page, the password in an HTTP Basic header, the login lockout and
 * the frame hash.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- input from the page ---- */

typedef enum { MI_NONE = 0, MI_TAP, MI_DRAG, MI_KEY } mi_kind_t;

typedef struct {
    mi_kind_t kind;
    int x0, y0, x1, y1;     /* logical screen coordinates; a tap uses x0, y0 */
    int ms;                 /* tap: how long the finger rests; drag: how long it moves */
    uint8_t usage;          /* key: HID keyboard usage */
    uint8_t mods;           /* key: HID modifier bits */
} mi_input_t;

#define MI_MS_MIN 20
#define MI_MS_MAX 5000
#define MI_LINE_MAX 63      /* longest input line accepted */

/*
 * One line from the page, decimal numbers separated by single spaces, an optional "\n" at the end:
 *   tap X Y MS
 *   drag X0 Y0 X1 Y1 MS
 *   key USAGE MODS          USAGE 4..231 (0x04..0xE7), MODS 0..255
 * Points must lie on a w x h screen. MS is clamped to MI_MS_MIN..MI_MS_MAX. Anything else
 * (another word, a sign, a leading zero, a number too long, extra text) is refused.
 */
bool mi_parse(const char *line, int w, int h, mi_input_t *out);

#define MI_BATCH_MAX 16     /* lines in one request */
#define MI_BODY_MAX 512     /* bytes in one request */

/*
 * A request body: up to MI_BATCH_MAX lines as above, "\n" between them and optionally at the
 * end, at most MI_BODY_MAX bytes; at most one tap or drag (a second would cut the first short),
 * any number of keys. Returns how many inputs went into out (in order), or -1 when anything is
 * wrong, and then none of them is to be used.
 */
int mi_parse_body(const char *body, int w, int h, mi_input_t *out, int max);

/* ---- login ---- */

/* The password from "Basic <base64 of user:password>" (scheme in any case; the user name is
 * ignored; the password may contain ':'). False if the header is not that or the password
 * does not fit in plen - 1 bytes. */
bool mi_basic_password(const char *header, char *pass, size_t plen);

/* After 5 wrong passwords within 60 s every attempt is refused for 60 s without being
 * checked. The caller passes the time and serialises calls. */
#define MI_LOCK_FAILS 5
#define MI_LOCK_WINDOW_US (60 * 1000000LL)
#define MI_LOCK_BLOCK_US (60 * 1000000LL)
#define MI_LOGIN_DELAY_MS 1000  /* the caller makes each wrong password wait this long */

typedef struct {
    int64_t fail_us[MI_LOCK_FAILS];     /* times of the last wrong passwords, 0 = none */
    int next;
    int64_t blocked_until_us;
} mi_lockout_t;

void mi_lockout_init(mi_lockout_t *l);
bool mi_lockout_blocked(const mi_lockout_t *l, int64_t now_us);
/* Whole seconds left of a block, rounded up; 0 when not blocked. */
int mi_lockout_retry_s(const mi_lockout_t *l, int64_t now_us);
/* A wrong password. True when this one started a block. */
bool mi_lockout_fail(mi_lockout_t *l, int64_t now_us);
/* A right password: the wrong ones before it are forgotten (a running block stays). */
void mi_lockout_ok(mi_lockout_t *l);

/*
 * Peers that gave the right password: the lockout does not refuse them, so a host that sends
 * wrong passwords cannot cut off a viewer who is already watching. A peer leaves the table on
 * its first wrong password, and the oldest one makes room for a new one. Addresses are 16
 * bytes (an IPv4 address in the first 4, the rest zero). The caller serialises calls.
 */
#define MI_PEERS 4

typedef struct {
    uint8_t addr[MI_PEERS][16];
    int64_t seen_us[MI_PEERS];          /* 0 = free slot */
} mi_peers_t;

void mi_peers_clear(mi_peers_t *p);
bool mi_peers_has(const mi_peers_t *p, const uint8_t addr[16]);
void mi_peers_add(mi_peers_t *p, const uint8_t addr[16], int64_t now_us);
void mi_peers_drop(mi_peers_t *p, const uint8_t addr[16]);

/* ---- frames ---- */

/* FNV-1a over 32-bit words; never 0, so 0 can mean "no frame yet". */
uint32_t mi_hash(const uint32_t *words, size_t n);
