/* What a remote return or start is answered while the app has something to lose (remote_ask.c). */
#include <stdio.h>
#include <string.h>
#include "json_flat.h"
#include "remote_ask.h"
#include "t.h"

static int s_calls;
static const char *s_text;
static bool busy(char *text, size_t cap)
{
    s_calls++;
    snprintf(text, cap, "%s", s_text ? s_text : "");
    return s_text != NULL;
}
static char j[RA_JSON_MAX];
static bool ask(const char *body) { return ra_ask(busy, body, body ? (int)strlen(body) : -1, j); }
static char t[RA_TEXT_MAX + 8];

int main(void)
{
    /* No callback, or nothing to say: as before v0.37.0. */
    CHECK(!ra_ask(NULL, "{}", 2, j) && !ra_ask(NULL, NULL, -1, j));
    CHECK(!ask("{}") && !ask(NULL) && s_calls == 2);

    /* The text, for old clients as the error, for new ones with "confirm". */
    s_text = "A series is running, 120 of 400 pictures.";
    CHECK(ask(NULL) && !strcmp(j, "{\"error\":\"A series is running, 120 of 400 pictures.\",\"confirm\":true}"));
    char e[200];
    CHECK(jf_string(j, strlen(j), "error", e, sizeof(e)) && !strcmp(e, s_text) && jf_bool(j, strlen(j), "confirm") == 1);
    CHECK(ask("{}") && ask("{\"name\":\"x\"}"));
    /* Only a real true is a yes. */
    CHECK(ask("{\"confirm\":false}") && ask("{\"confirm\":\"true\"}") && ask("{\"confirm\":1}") && ask("{\"confirm\":true"));
    s_calls = 0;
    CHECK(!ask("{\"confirm\":true}") && !ask("{\"name\":\"x\",\"confirm\":true}") && s_calls == 0);

    s_text = "";
    CHECK(ask("{}") && strstr(j, "\"error\":\"The app is in the middle of something.\""));
    /* Every byte escaped still fits. */
    memset(t, 1, RA_TEXT_MAX);
    s_text = t;
    CHECK(ask("{}") && strlen(j) == 6 * RA_TEXT_MAX + strlen("{\"error\":\"\",\"confirm\":true}") && j[strlen(j) - 1] == '}');
    /* A character cut in two by the app's snprintf() goes; a whole one at the end stays. */
    memset(t, 'a', RA_TEXT_MAX - 2);
    strcpy(t + RA_TEXT_MAX - 2, "\xe2\x82\xac");
    CHECK(ask("{}") && strlen(j) == RA_TEXT_MAX - 2 + strlen("{\"error\":\"\",\"confirm\":true}") && !strchr(j, '\xe2'));
    strcpy(t + RA_TEXT_MAX - 3, "\xe2\x82\xac");
    CHECK(ask("{}") && strstr(j, "\xe2\x82\xac\""));

    /* A refusal: 0 may leave, 1 no, anything else cannot tell. Never "confirm". */
    char x[RA_TEXT_MAX + 1] = "";
    CHECK(!ra_refused(0, false, x) && !ra_refused(0, true, x) && !ra_refused(2, false, x) && !ra_refused(-1, false, x));
    CHECK(ra_refused(2, true, x) && strstr(x, "cannot tell"));
    x[0] = 0;
    CHECK(ra_refused(1, false, x) && !strcmp(x, "The app does not allow this now."));
    strcpy(x, "Armed.");
    CHECK(ra_refused(-1, true, x) && !strcmp(x, "Armed."));
    ra_refusal_json(x, j);
    CHECK(!strcmp(j, "{\"error\":\"Armed.\"}"));
    memset(x, 1, sizeof(x));                /* no NUL, and every byte escaped */
    CHECK(ra_refused(1, true, x) && strlen(x) == RA_TEXT_MAX);
    ra_refusal_json(x, j);
    CHECK(strlen(j) == 6 * RA_TEXT_MAX + strlen("{\"error\":\"\"}") && j[strlen(j) - 1] == '}');
    return DONE();
}
