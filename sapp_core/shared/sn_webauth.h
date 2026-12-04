/*
 * Web control's sign-in, in pure C: the password record, session tokens, the CSRF token and
 * the sign-in lockout (sentinel-bootloader docs/web-control.md; the launcher and sapp_remote
 * both use this file). Nothing here reads a clock, the flash or the radio: the caller passes
 * the time and the random bytes, so the host tests can check every rule.
 *
 * Password record: "p1$<iterations>$<salt, 32 hex>$<PBKDF2-HMAC-SHA256, 64 hex>", at most
 * SN_PW_REC_MAX characters, so it also fits a shared-settings value (127 bytes) for the apps.
 *
 * Session token: "s1.<16 hex: random id>.<8 hex: expiry, Unix seconds>.<64 hex: HMAC>", where the
 * HMAC-SHA256 under the device's session key covers "s1.<id>.<expiry>". A new session key ends
 * every session. The CSRF token is HMAC-SHA256(key, "csrf." + token), as 64 hex.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SN_PW_MIN           8u          /* characters */
#define SN_PW_MAX           64u
#define SN_PW_ITERATIONS    20000u
#define SN_PW_REC_MAX       112u        /* the record's length, without the NUL */
#define SN_TOKEN_LEN        93u         /* "s1." + 16 + "." + 8 + "." + 64 */
#define SN_CSRF_LEN         64u
#define SN_SESSION_KEY_LEN  32u

/* SHA-256 and HMAC-SHA256 (plain C; the host tests check them against the published vectors). */
void sn_wa_sha256(const void *data, size_t len, uint8_t out[32]);
void sn_wa_hmac(const uint8_t *key, size_t key_len, const void *msg, size_t msg_len, uint8_t out[32]);
/* PBKDF2-HMAC-SHA256 with a 32-byte result (RFC 8018). */
void sn_wa_pbkdf2(const char *pw, size_t pw_len, const uint8_t *salt, size_t salt_len, uint32_t iterations,
                  uint8_t out[32]);

/* Do a and b hold the same n bytes? Takes the same time wherever they differ. */
bool sn_wa_equal(const void *a, const void *b, size_t n);
/* Zeroes n bytes in a way the compiler keeps: for secrets on the stack. */
void sn_wa_wipe(void *p, size_t n);

/* A password the rules accept: SN_PW_MIN to SN_PW_MAX printable ASCII characters (space included). */
bool sn_pw_acceptable(const char *pw);
/* The record for pw with this salt. False when the password is not acceptable or out is too small. */
bool sn_pw_make(const char *pw, const uint8_t salt[16], uint32_t iterations, char *out, size_t out_len);
/* Does pw match the record? False for a malformed record too. */
bool sn_pw_check(const char *pw, const char *rec);

/* A token for a session that ends at `expires` (Unix seconds), from 8 random bytes. out needs
 * SN_TOKEN_LEN + 1 bytes. */
void sn_token_make(const uint8_t key[SN_SESSION_KEY_LEN], const uint8_t id[8], uint32_t expires, char *out);
/* Is the token well formed, signed with this key and not expired at `now`? */
bool sn_token_valid(const uint8_t key[SN_SESSION_KEY_LEN], const char *token, uint32_t now);
/* The CSRF token for a session token. out needs SN_CSRF_LEN + 1 bytes. */
void sn_csrf_make(const uint8_t key[SN_SESSION_KEY_LEN], const char *token, char *out);
bool sn_csrf_valid(const uint8_t key[SN_SESSION_KEY_LEN], const char *token, const char *csrf);

/*
 * Sign-in lockout: after SN_LOCK_FREE failures in a row, each further failure locks sign-in
 * for a time that doubles from SN_LOCK_FIRST_S up to SN_LOCK_MAX_S. A success resets it. One
 * counter for the whole device: a guesser gets no more tries by changing address.
 */
#define SN_LOCK_FREE    5
#define SN_LOCK_FIRST_S 30u
#define SN_LOCK_MAX_S   900u

typedef struct {
    uint32_t fails;         /* in a row */
    uint32_t until;         /* sign-in refused before this time (seconds, the caller's clock) */
} sn_lock_t;

/* Seconds until a sign-in may be tried at `now`; 0 when it may. */
uint32_t sn_lock_wait(const sn_lock_t *l, uint32_t now);
void sn_lock_failed(sn_lock_t *l, uint32_t now);
void sn_lock_succeeded(sn_lock_t *l);

/* Lower-case hex of n bytes into out (2n + 1 bytes). */
void sn_wa_hex(const uint8_t *in, size_t n, char *out);
/* Exactly 2n hex digits (either case) into n bytes. */
bool sn_wa_unhex(const char *in, uint8_t *out, size_t n);

#ifdef __cplusplus
}
#endif
