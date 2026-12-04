/*
 * The little JSON sapp_remote needs: values read from a flat request object, and strings escaped
 * for answers. Plain C, host-tested (tests/host/test_json_flat.c).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

/* In the JSON object s[0..len): the string value of top-level `key`, unescaped, into out (cap
 * bytes, NUL-terminated). False when s is not a well-formed object, the key is absent or not a
 * string, the value holds a character outside ASCII or a NUL, or it does not fit. */
bool jf_string(const char *s, size_t len, const char *key, char *out, size_t cap);

/* The value of top-level `key`: 1 for true, 0 for false, -1 when absent, not a boolean, or s is
 * not a well-formed object. */
int jf_bool(const char *s, size_t len, const char *key);

/* The number value of top-level `key` into *out. False when absent, not a JSON number (a string
 * holding digits is not one), longer than 39 characters, or s is not a well-formed object. */
bool jf_number(const char *s, size_t len, const char *key, double *out);

/* True when s is a well-formed object in which top-level `key` is absent or null. */
bool jf_absent(const char *s, size_t len, const char *key);

/* `in` as the inside of a JSON string (no quotes) into out (cap bytes, NUL-terminated): " and \
 * escaped, control characters as \u00XX. Returns false (out cut short) when it does not fit. */
bool jf_escape(const char *in, char *out, size_t cap);
