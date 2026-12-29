/*
 * The plain-C parts of the screen mirror: no ESP-IDF includes, so tests/host builds them on a
 * PC. Input lines from the page, the password in an HTTP Basic header, the login decision and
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

/*
 * The login decision for one request. The lockout itself is sapp_auth's, per source (the peer's
 * address; one shared source when it is unknown): 5 wrong passwords in 60 s block that source
 * for 60 s. Peers that gave the right password are trusted (mi_peers below), which only spares
 * a viewer already watching:
 *   - not blocked: the password is checked. Right: allowed; from a peer not yet trusted it is a
 *     new viewer, which clears the source's strikes. Each frame of a trusted viewer does not, so
 *     another client behind the same address (NAT) still reaches the block. Wrong: a strike.
 *   - blocked: refused unchecked, except for a trusted peer. Its right password is allowed; its
 *     first wrong one ends the trust, so a guesser behind that address gets one guess per block.
 * An unknown address (getpeername failed) is never trusted.
 */
#define MI_LOGIN_DELAY_MS 1000  /* the caller makes each wrong password wait this long */

typedef struct {
    bool known;                         /* the peer's address is known (not all zero) */
    bool trusted;                       /* in mi_peers */
    bool blocked;                       /* its source is locked out now */
} mi_login_t;

/* False: refuse (429) without looking at the password. */
bool mi_login_check(const mi_login_t *l);

#define MI_LOGIN_ALLOW 1u               /* serve the request */
#define MI_LOGIN_STRIKE 2u              /* count a wrong password for the source */
#define MI_LOGIN_CLEAR 4u               /* a new viewer: forget the source's wrong passwords */
#define MI_LOGIN_TRUST 8u               /* add or refresh the peer in mi_peers */
#define MI_LOGIN_UNTRUST 16u            /* drop the peer from mi_peers */
#define MI_LOGIN_BLOCKED 32u            /* answer 429, not 401 */
/* After the password was checked (good: it was right). */
unsigned mi_login_result(const mi_login_t *l, bool good);

/*
 * Peers that gave the right password (see above). The oldest one makes room for a new one.
 * Addresses are 16 bytes (an IPv4 address in the first 4, the rest zero); the all-zero address
 * (unknown) is never added and never found. The caller serialises calls.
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
