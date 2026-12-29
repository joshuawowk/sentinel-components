/*
 * Whether a remote return or start may go on: the app's no (sapp_remote_set_refuse()), whether it needs a yes first, as
 * the app says that it would interrupt something (sapp_remote_set_busy()), and the answers for both. Plain C, host-tested
 * (tests/host/test_remote_ask.c).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define RA_TEXT_MAX 160             /* bytes, without the NUL */
#define RA_JSON_MAX (32 + 6 * RA_TEXT_MAX)

/* `answer` is what the app's refusal callback returned: 0 for "may leave", 1 for no, anything else for "cannot tell", which is a
 * no with `refuse_unknown`. True: refused, with a sentence in `text` (what the callback wrote there, or a general one). */
bool ra_refused(int answer, bool refuse_unknown, char text[RA_TEXT_MAX + 1]);
/* {"error": <text>}, without "confirm": no client offers to go on. */
void ra_refusal_json(const char *text, char json[RA_JSON_MAX]);

/* `busy` as in sapp_remote.h, NULL for none; body[0..len) the request's, len <= 0 for none or a bad one. True: refuse with
 * `json` ({"error": <the app's text>, "confirm": true}). False: go on, as the app has nothing to say or the body has
 * "confirm": true (the app is not asked then). */
bool ra_ask(bool (*busy)(char *text, size_t cap), const char *body, int len, char json[RA_JSON_MAX]);
