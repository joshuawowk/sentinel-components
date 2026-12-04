/* sapp_usbkbd's report, character and line logic (kbdrep.c). */
#include <string.h>
#include "kbdrep.h"
#include "t.h"

static kr_event_t ev[16];

static int feed8(kr_state_t *s, uint8_t mods, uint8_t k0, uint8_t k1)
{
    uint8_t r[8] = {mods, 0, k0, k1, 0, 0, 0, 0};
    return kr_feed(s, r, sizeof(r), false, ev, 16);
}

static void test_feed(void)
{
    kr_state_t s;
    kr_reset(&s);
    CHECK(feed8(&s, 0, 0x04, 0) == 1 && ev[0].usage == 0x04 && ev[0].down);
    CHECK(feed8(&s, 0, 0x04, 0) == 0);                      /* held: nothing new */
    CHECK(feed8(&s, 0, 0x04, 0x05) == 1 && ev[0].usage == 0x05 && ev[0].down);
    /* a goes up and c goes down in one report: the release comes first */
    CHECK(feed8(&s, 0, 0x05, 0x06) == 2 && ev[0].usage == 0x04 && !ev[0].down && ev[1].usage == 0x06 && ev[1].down);
    CHECK(feed8(&s, 0, 0, 0) == 2 && !ev[0].down && !ev[1].down);
    /* Shift alone is no event; with a key it rides along in mods */
    CHECK(feed8(&s, 0x02, 0, 0) == 0);
    CHECK(feed8(&s, 0x02, 0x04, 0) == 1 && ev[0].mods == 0x02);
    feed8(&s, 0, 0, 0);

    /* phantom state (rollover error) changes nothing */
    uint8_t ph[8] = {0, 0, 1, 1, 1, 1, 1, 1};
    feed8(&s, 0, 0x07, 0);
    CHECK(kr_feed(&s, ph, 8, false, ev, 16) == 0);
    CHECK(feed8(&s, 0, 0x07, 0) == 0);                      /* still held, no repeat */
    feed8(&s, 0, 0, 0);

    /* report ID first, then the boot layout */
    uint8_t rid[9] = {1, 0, 0, 0x1E, 0, 0, 0, 0, 0};
    CHECK(kr_feed(&s, rid, 9, true, ev, 16) == 1 && ev[0].usage == 0x1E);
    CHECK(kr_feed(&s, rid, 7, false, ev, 16) == -1);
    CHECK(kr_feed(&s, rid, 8, true, ev, 16) == -1);
    CHECK(kr_feed(&s, rid, 0, true, ev, 16) == -1);

    /* max limits the events written */
    kr_reset(&s);
    uint8_t six[8] = {0, 0, 4, 5, 6, 7, 8, 9};
    CHECK(kr_feed(&s, six, 8, false, ev, 3) == 3);

    /* Caps Lock toggles on its key-down only */
    kr_reset(&s);
    feed8(&s, 0, 0x39, 0);
    CHECK(s.caps);
    feed8(&s, 0, 0x39, 0);
    CHECK(s.caps);
    feed8(&s, 0, 0, 0);
    feed8(&s, 0, 0x39, 0);
    CHECK(!s.caps);
}

static void test_chars(void)
{
    CHECK(kr_char(0x04, 0, false) == 'a' && kr_char(0x1D, 0, false) == 'z');
    CHECK(kr_char(0x04, 0x02, false) == 'A' && kr_char(0x04, 0x20, false) == 'A');
    CHECK(kr_char(0x04, 0, true) == 'A' && kr_char(0x04, 0x02, true) == 'a');
    CHECK(kr_char(0x1E, 0, true) == '1');                   /* Caps Lock leaves digits */
    CHECK(kr_char(0x1E, 0x02, false) == '!' && kr_char(0x27, 0, false) == '0' && kr_char(0x27, 0x02, false) == ')');
    CHECK(kr_char(0x2D, 0, false) == '-' && kr_char(0x2D, 0x02, false) == '_');
    CHECK(kr_char(0x31, 0, false) == '\\' && kr_char(0x31, 0x02, false) == '|');
    CHECK(kr_char(0x33, 0x02, false) == ':' && kr_char(0x34, 0x02, false) == '"' && kr_char(0x38, 0x02, false) == '?');
    CHECK(kr_char(0x35, 0, false) == '`' && kr_char(0x35, 0x02, false) == '~');
    CHECK(kr_char(0x28, 0, false) == '\n' && kr_char(0x58, 0, false) == '\n');
    CHECK(kr_char(0x2B, 0, false) == '\t' && kr_char(0x2A, 0, false) == '\b' && kr_char(0x29, 0, false) == 0x1B);
    CHECK(kr_char(0x2C, 0, false) == ' ');
    CHECK(kr_char(0x59, 0, false) == '1' && kr_char(0x61, 0, false) == '9' && kr_char(0x62, 0, false) == '0');
    CHECK(kr_char(0x63, 0, false) == '.' && kr_char(0x56, 0, false) == '-');
    CHECK(kr_char(0x04, 0x01, false) == 0 && kr_char(0x04, 0x40, false) == 0 && kr_char(0x04, 0x08, false) == 0);
    CHECK(kr_char(0x3A, 0, false) == 0 && kr_char(0x4F, 0, false) == 0);   /* F1, Right */
    for (int u = 0; u < 256; u++) {
        char c = kr_char((uint8_t)u, 0, false);
        CHECK(c == 0 || c == '\n' || c == '\t' || c == '\b' || c == 0x1B || (c >= 0x20 && c < 0x7F));
    }
}

/* Type a string as reports (press, release) through kr_feed + kr_char + kr_line_char, `gap_us`
 * apart, as a scanner or a person would. Returns the number of lines finished. */
static int type(kr_state_t *s, kr_line_t *l, const char *keys, int64_t *t, int64_t gap_us, char *last)
{
    static const struct { char c; uint8_t u, m; } map[] = {
        {'a', 0x04, 0}, {'b', 0x05, 0}, {'A', 0x04, 2}, {'B', 0x05, 2}, {'1', 0x1E, 0}, {'2', 0x1F, 0},
        {'0', 0x27, 0}, {'-', 0x2D, 0}, {'\n', 0x28, 0}, {'\t', 0x2B, 0}, {'\b', 0x2A, 0}, {0x1B, 0x29, 0},
    };
    int lines = 0;
    for (const char *p = keys; *p; p++) {
        int k = 0;
        while (map[k].c != *p) {
            k++;
        }
        uint8_t r[8] = {map[k].m, 0, map[k].u, 0, 0, 0, 0, 0};
        int n = kr_feed(s, r, 8, false, ev, 16);
        for (int i = 0; i < n; i++) {
            char c = ev[i].down ? kr_char(ev[i].usage, ev[i].mods, s->caps) : 0;
            if (c && kr_line_char(l, c, *t)) {
                lines++;
                strcpy(last, l->text);
            }
        }
        uint8_t up[8] = {0};
        kr_feed(s, up, 8, false, ev, 16);
        *t += gap_us;
    }
    return lines;
}

static void test_lines(void)
{
    kr_state_t s;
    kr_line_t l;
    char last[KR_LINE_MAX];
    int64_t t = 1000000;
    kr_reset(&s);
    kr_line_reset(&l);

    /* a scanner: 8 ms per key */
    CHECK(type(&s, &l, "AB-0012\n", &t, 8000, last) == 1);
    CHECK(!strcmp(last, "AB-0012") && kr_line_fast(&l, 30000));
    CHECK(l.gaps_us_max == 8000);
    /* a person: 150 ms per key; Backspace edits */
    CHECK(type(&s, &l, "ab1\b2\t", &t, 150000, last) == 1);
    CHECK(!strcmp(last, "ab2") && !kr_line_fast(&l, 30000));
    /* fast but short: not a scan */
    CHECK(type(&s, &l, "a1\n", &t, 5000, last) == 1 && !kr_line_fast(&l, 30000));
    /* Enter alone ends nothing; Escape drops the line */
    CHECK(type(&s, &l, "\n\n", &t, 5000, last) == 0);
    CHECK(type(&s, &l, "ab\x1b" "12\n", &t, 5000, last) == 1 && !strcmp(last, "12"));
    /* one slow pause in the middle marks the line as typed by a person */
    CHECK(type(&s, &l, "ab", &t, 5000, last) == 0);
    t += 400000;
    CHECK(type(&s, &l, "12\n", &t, 5000, last) == 1 && !strcmp(last, "ab12") && !kr_line_fast(&l, 30000));
    /* the same key twice in a row ("aa") comes through as two presses */
    CHECK(type(&s, &l, "aab\n", &t, 5000, last) == 1 && !strcmp(last, "aab"));

    /* overflow: the line keeps its first KR_LINE_MAX - 1 characters */
    kr_line_reset(&l);
    for (int i = 0; i < KR_LINE_MAX + 20; i++) {
        CHECK(!kr_line_char(&l, (char)('a' + i % 26), t + i));
    }
    CHECK(kr_line_char(&l, '\n', t + 1000));
    CHECK(l.overflow && l.len == KR_LINE_MAX - 1 && strlen(l.text) == KR_LINE_MAX - 1 && l.text[0] == 'a');
    /* the next character starts afresh */
    CHECK(!kr_line_char(&l, 'x', t + 2000) && l.len == 1 && !l.overflow && !strcmp(l.text, "x"));
    /* control characters other than the editing ones are ignored */
    CHECK(!kr_line_char(&l, 0x01, t + 3000) && l.len == 1);
}

static void test_desc(void)
{
    /* the boot keyboard descriptor of the HID spec (appendix E.6), cut after the key array */
    static const uint8_t kb[] = {0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00,
                                 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
                                 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65,
                                 0x81, 0x00, 0xC0};
    bool id = true;
    CHECK(kr_desc_keyboard(kb, sizeof(kb), &id) && !id);
    /* a keyboard collection with report ID 1, after a consumer-control collection */
    static const uint8_t kb_id[] = {0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02, 0x09, 0xE9, 0xC0,
                                    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0xC0};
    CHECK(kr_desc_keyboard(kb_id, sizeof(kb_id), &id) && id);
    /* a mouse */
    static const uint8_t mouse[] = {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0xC0, 0xC0};
    CHECK(!kr_desc_keyboard(mouse, sizeof(mouse), &id));
    /* usage 0x06 on the consumer page is not a keyboard */
    static const uint8_t cons[] = {0x05, 0x0C, 0x09, 0x06, 0xA1, 0x01, 0xC0};
    CHECK(!kr_desc_keyboard(cons, sizeof(cons), NULL));
    /* a 4-byte (extended) usage naming the keyboard directly */
    static const uint8_t ext[] = {0x0B, 0x06, 0x00, 0x01, 0x00, 0xA1, 0x01, 0xC0};
    CHECK(kr_desc_keyboard(ext, sizeof(ext), NULL));
    /* truncated items and a long item do not read past the end */
    static const uint8_t cut[] = {0x05, 0x01, 0x0B, 0x06};
    CHECK(!kr_desc_keyboard(cut, sizeof(cut), NULL));
    static const uint8_t lng[] = {0xFE, 0x02, 0x10, 0xAA, 0xBB, 0x05, 0x01, 0x09, 0x06};
    CHECK(kr_desc_keyboard(lng, sizeof(lng), NULL));
    static const uint8_t lng_cut[] = {0xFE};
    CHECK(!kr_desc_keyboard(lng_cut, sizeof(lng_cut), NULL));
    CHECK(!kr_desc_keyboard(kb, 0, NULL));
}

int main(void)
{
    test_desc();
    test_feed();
    test_chars();
    test_lines();
    return DONE();
}
