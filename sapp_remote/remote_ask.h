/*
 * Whether a remote return or start needs a yes first: what the app says it would interrupt (sapp_remote_set_busy()), and
 * the answer for it. Plain C, host-tested (tests/host/test_remote_ask.c).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define RA_TEXT_MAX 160             /* bytes, without the NUL */
#define RA_JSON_MAX (32 + 6 * RA_TEXT_MAX)

/* `busy` as in sapp_remote.h, NULL for none; body[0..len) the request's, len <= 0 for none or a bad one. True: refuse with
 * `json` ({"error": <the app's text>, "confirm": true}). False: go on, as the app has nothing to say or the body has
 * "confirm": true (the app is not asked then). */
bool ra_ask(bool (*busy)(char *text, size_t cap), const char *body, int len, char json[RA_JSON_MAX]);
