/* USB keyboard reports to keys, characters and lines: see kbdrep.h. */
#include <string.h>
#include "kbdrep.h"

void kr_reset(kr_state_t *s)
{
    memset(s, 0, sizeof(*s));
}

static bool has_key(const uint8_t k[6], uint8_t u)
{
    for (int i = 0; i < 6; i++) {
        if (k[i] == u) {
            return true;
        }
    }
    return false;
}

int kr_feed(kr_state_t *s, const uint8_t *rep, size_t len, bool has_id, kr_event_t *ev, int max)
{
    if (has_id) {
        if (len < 1) {
            return -1;
        }
        rep++;
        len--;
    }
    if (len < 8) {
        return -1;
    }
    uint8_t mods = rep[0];
    const uint8_t *keys = rep + 2;
    bool phantom = true;
    for (int i = 0; i < 6; i++) {
        if (keys[i] != 0x01) {
            phantom = false;
        }
    }
    if (phantom) {
        return 0;
    }
    int n = 0;
    /* Releases first: a scanner typing "aa" sends a, none, a; one typing "ab" may send a, b. */
    for (int i = 0; i < 6; i++) {
        uint8_t u = s->keys[i];
        if (u >= 0x04 && !has_key(keys, u) && n < max) {
            ev[n++] = (kr_event_t){.usage = u, .mods = mods, .down = false};
        }
    }
    for (int i = 0; i < 6; i++) {
        uint8_t u = keys[i];
        if (u >= 0x04 && !has_key(s->keys, u)) {
            if (u == 0x39) {
                s->caps = !s->caps;
            }
            if (n < max) {
                ev[n++] = (kr_event_t){.usage = u, .mods = mods, .down = true};
            }
        }
    }
    memcpy(s->keys, keys, 6);
    s->mods = mods;
    return n;
}

/* US layout, usages 0x1E..0x38: unshifted and shifted. */
static const char NUM_ROW[] = "1234567890";
static const char NUM_ROW_SH[] = "!@#$%^&*()";
static const char PUNCT[] = "-=[]\\#;'`,./";      /* 0x2D..0x38; 0x32 is the non-US '#' */
static const char PUNCT_SH[] = "_+{}|~:\"~<>?";

char kr_char(uint8_t u, uint8_t mods, bool caps)
{
    if (mods & (KR_MOD_CTRL | KR_MOD_ALT | KR_MOD_GUI)) {
        return 0;
    }
    bool shift = (mods & KR_MOD_SHIFT) != 0;
    if (u >= 0x04 && u <= 0x1D) {
        char c = (char)('a' + (u - 0x04));
        return (shift != caps) ? (char)(c - 'a' + 'A') : c;
    }
    if (u >= 0x1E && u <= 0x27) {
        return shift ? NUM_ROW_SH[u - 0x1E] : NUM_ROW[u - 0x1E];
    }
    switch (u) {
    case 0x28:
    case 0x58:
        return '\n';
    case 0x29:
        return 0x1B;
    case 0x2A:
        return '\b';
    case 0x2B:
        return '\t';
    case 0x2C:
        return ' ';
    case 0x54:
        return '/';
    case 0x55:
        return '*';
    case 0x56:
        return '-';
    case 0x57:
        return '+';
    case 0x62:
        return '0';
    case 0x63:
        return '.';
    default:
        break;
    }
    if (u >= 0x2D && u <= 0x38) {
        return shift ? PUNCT_SH[u - 0x2D] : PUNCT[u - 0x2D];
    }
    if (u >= 0x59 && u <= 0x61) {
        return (char)('1' + (u - 0x59));
    }
    return 0;
}

bool kr_desc_keyboard(const uint8_t *d, size_t len, bool *has_id)
{
    /* Walk the short items (long items, tag 0xFE, are skipped by their size byte). */
    bool page_gd = false, keyboard = false, id = false;
    size_t i = 0;
    while (i < len) {
        uint8_t b = d[i];
        if (b == 0xFE) {
            if (i + 1 >= len) {
                break;
            }
            i += 3 + d[i + 1];
            continue;
        }
        size_t n = (b & 3) == 3 ? 4 : (b & 3);
        if (i + 1 + n > len) {
            break;
        }
        uint32_t v = 0;
        for (size_t k = 0; k < n; k++) {
            v |= (uint32_t)d[i + 1 + k] << (8 * k);
        }
        switch (b & 0xFC) {
        case 0x04:                  /* Usage Page */
            page_gd = v == 0x01;
            break;
        case 0x08:                  /* Usage */
            if ((page_gd && v == 0x06) || v == 0x00010006) {
                keyboard = true;
            }
            break;
        case 0x84:                  /* Report ID */
            id = true;
            break;
        default:
            break;
        }
        i += 1 + n;
    }
    if (has_id) {
        *has_id = id;
    }
    return keyboard;
}

void kr_line_reset(kr_line_t *l)
{
    memset(l, 0, sizeof(*l));
}

static void note_gap(kr_line_t *l, int64_t t_us)
{
    int64_t gap = t_us - l->last_us;
    if (gap > 0) {
        uint32_t g = gap > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)gap;
        if (g > l->gaps_us_max) {
            l->gaps_us_max = g;
        }
    }
}

bool kr_line_char(kr_line_t *l, char ch, int64_t t_us)
{
    if (l->done) {
        kr_line_reset(l);
    }
    if (ch == '\n' || ch == '\t') {
        if (l->len == 0) {
            return false;
        }
        note_gap(l, t_us);
        l->last_us = t_us;
        l->done = true;
        return true;
    }
    if (ch == '\b') {
        if (l->len) {
            l->text[--l->len] = 0;
        }
        return false;
    }
    if (ch == 0x1B) {
        kr_line_reset(l);
        return false;
    }
    if ((unsigned char)ch < 0x20 || ch == 0x7F) {
        return false;
    }
    if (l->len == 0 && !l->overflow) {
        l->first_us = t_us;
        l->gaps_us_max = 0;
    } else {
        note_gap(l, t_us);
    }
    l->last_us = t_us;
    if (l->len < KR_LINE_MAX - 1) {
        l->text[l->len++] = ch;
        l->text[l->len] = 0;
    } else {
        l->overflow = true;
    }
    return false;
}

bool kr_line_fast(const kr_line_t *l, uint32_t max_gap_us)
{
    return l->len >= 4 && l->gaps_us_max <= max_gap_us;
}
