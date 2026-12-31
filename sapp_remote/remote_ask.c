#include <stdio.h>
#include <string.h>
#include "json_flat.h"
#include "remote_ask.h"

/* The app's snprintf() may have cut a character of several bytes in two: drop what is left of it. */
static void trim(char *s)
{
    size_t n = strlen(s), i = n;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) {
        i--;
    }
    if (i > 0 && (unsigned char)s[i - 1] >= 0xC0) {
        unsigned char c = (unsigned char)s[i - 1];
        size_t want = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        if (n - (i - 1) < want) {
            s[i - 1] = 0;
        }
    }
}

bool ra_ask(bool (*busy)(char *text, size_t cap), const char *body, int len, char json[RA_JSON_MAX])
{
    char text[RA_TEXT_MAX + 1] = "", esc[6 * RA_TEXT_MAX + 1];
    if (!busy || (len > 0 && jf_bool(body, (size_t)len, "confirm") == 1) || !busy(text, sizeof(text))) {
        return false;
    }
    text[RA_TEXT_MAX] = 0;
    trim(text);
    jf_escape(text[0] ? text : "The app is in the middle of something.", esc, sizeof(esc));
    snprintf(json, RA_JSON_MAX, "{\"error\":\"%s\",\"confirm\":true}", esc);
    return true;
}

bool ra_refused(int answer, bool refuse_unknown, char text[RA_TEXT_MAX + 1])
{
    if (answer == 0 || (answer != 1 && !refuse_unknown)) {
        return false;
    }
    text[RA_TEXT_MAX] = 0;
    trim(text);
    if (!text[0]) {
        snprintf(text, RA_TEXT_MAX + 1, "%s", answer == 1 ? "The app does not allow this now." :
                                                            "The app cannot tell now whether it may be left. Try again.");
    }
    return true;
}

void ra_refusal_json(const char *text, char json[RA_JSON_MAX])
{
    char esc[6 * RA_TEXT_MAX + 1];
    jf_escape(text, esc, sizeof(esc));
    snprintf(json, RA_JSON_MAX, "{\"error\":\"%s\"}", esc);
}
