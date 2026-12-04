/* The little JSON sapp_remote needs. See json_flat.h. */
#include "json_flat.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *s;
    size_t n, i;
} rd_t;

static void ws(rd_t *r)
{
    while (r->i < r->n && (r->s[r->i] == ' ' || r->s[r->i] == '\t' || r->s[r->i] == '\n' || r->s[r->i] == '\r')) {
        r->i++;
    }
}

static int hexv(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/*
 * A string at r->i (the opening quote). With out, its unescaped text goes there (cap bytes);
 * `ascii` is cleared if it holds anything outside printable-or-control ASCII. False when it is
 * malformed or does not fit.
 */
static bool str(rd_t *r, char *out, size_t cap, bool *ascii)
{
    if (r->i >= r->n || r->s[r->i] != '"') {
        return false;
    }
    r->i++;
    size_t o = 0;
    while (r->i < r->n) {
        unsigned char c = (unsigned char)r->s[r->i++];
        if (c == '"') {
            if (out) {
                if (o >= cap) {
                    return false;
                }
                out[o] = 0;
            }
            return true;
        }
        if (c < 0x20) {
            return false;               /* raw control characters are not JSON */
        }
        uint32_t ch = c;
        if (c == '\\') {
            if (r->i >= r->n) {
                return false;
            }
            char e = r->s[r->i++];
            switch (e) {
            case '"': ch = '"'; break;
            case '\\': ch = '\\'; break;
            case '/': ch = '/'; break;
            case 'b': ch = '\b'; break;
            case 'f': ch = '\f'; break;
            case 'n': ch = '\n'; break;
            case 'r': ch = '\r'; break;
            case 't': ch = '\t'; break;
            case 'u': {
                if (r->i + 4 > r->n) {
                    return false;
                }
                ch = 0;
                for (int k = 0; k < 4; k++) {
                    int h = hexv(r->s[r->i++]);
                    if (h < 0) {
                        return false;
                    }
                    ch = ch << 4 | (uint32_t)h;
                }
                break;
            }
            default:
                return false;
            }
        }
        if (ch == 0 || ch >= 0x80) {
            *ascii = false;
        }
        if (out) {
            if (o + 1 >= cap) {
                return false;
            }
            out[o++] = (char)ch;
        }
    }
    return false;
}

/* Skip one value of any kind; false when it is malformed. */
static bool skip(rd_t *r, int depth)
{
    ws(r);
    if (r->i >= r->n || depth > 16) {
        return false;
    }
    char c = r->s[r->i];
    bool ascii = true;
    if (c == '"') {
        return str(r, NULL, 0, &ascii);
    }
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        r->i++;
        ws(r);
        if (r->i < r->n && r->s[r->i] == close) {
            r->i++;
            return true;
        }
        for (;;) {
            if (c == '{') {
                ws(r);
                if (!str(r, NULL, 0, &ascii)) {
                    return false;
                }
                ws(r);
                if (r->i >= r->n || r->s[r->i++] != ':') {
                    return false;
                }
            }
            if (!skip(r, depth + 1)) {
                return false;
            }
            ws(r);
            if (r->i >= r->n) {
                return false;
            }
            char d = r->s[r->i++];
            if (d == close) {
                return true;
            }
            if (d != ',') {
                return false;
            }
        }
    }
    /* A number, true, false or null: its characters up to the next delimiter. */
    size_t start = r->i;
    while (r->i < r->n && strchr("0123456789+-.eEtruefalsn", r->s[r->i])) {
        r->i++;
    }
    size_t l = r->i - start;
    const char *t = r->s + start;
    if ((l == 4 && !memcmp(t, "true", 4)) || (l == 5 && !memcmp(t, "false", 5)) || (l == 4 && !memcmp(t, "null", 4))) {
        return true;
    }
    return l > 0 && (hexv(t[0]) >= 0 ? t[0] <= '9' : t[0] == '-');
}

/* Find top-level `key` in the object; leaves r->i at its value. */
static bool find(rd_t *r, const char *key)
{
    rd_t w = *r;
    w.i = 0;
    ws(&w);
    if (w.i >= w.n || w.s[w.i++] != '{') {
        return false;
    }
    bool found = false;
    size_t at = 0;
    ws(&w);
    if (w.i < w.n && w.s[w.i] == '}') {
        w.i++;
    } else {
        for (;;) {
            char k[32];
            bool ascii = true;
            ws(&w);
            size_t ks = w.i;
            bool fits = str(&w, k, sizeof(k), &ascii);
            if (!fits) {
                w.i = ks;
                if (!str(&w, NULL, 0, &ascii)) {
                    return false;           /* not a string at all */
                }
            }
            ws(&w);
            if (w.i >= w.n || w.s[w.i++] != ':') {
                return false;
            }
            ws(&w);
            if (fits && !strcmp(k, key)) {
                if (found) {
                    return false;           /* the same key twice: refused rather than guessed */
                }
                found = true;
                at = w.i;
            }
            if (!skip(&w, 1)) {
                return false;
            }
            ws(&w);
            if (w.i >= w.n) {
                return false;
            }
            char d = w.s[w.i++];
            if (d == '}') {
                break;
            }
            if (d != ',') {
                return false;
            }
        }
    }
    ws(&w);
    if (w.i != w.n || !found) {
        return false;                       /* nothing may follow the object */
    }
    r->i = at;
    return true;
}

bool jf_string(const char *s, size_t len, const char *key, char *out, size_t cap)
{
    if (cap) {
        out[0] = 0;
    }
    rd_t r = {s, len, 0};
    bool ascii = true;
    if (!cap || !find(&r, key) || !str(&r, out, cap, &ascii) || !ascii) {
        if (cap) {
            memset(out, 0, cap);
        }
        return false;
    }
    return true;
}

int jf_bool(const char *s, size_t len, const char *key)
{
    rd_t r = {s, len, 0};
    if (!find(&r, key)) {
        return -1;
    }
    if (r.i + 4 <= r.n && !memcmp(r.s + r.i, "true", 4)) {
        return 1;
    }
    if (r.i + 5 <= r.n && !memcmp(r.s + r.i, "false", 5)) {
        return 0;
    }
    return -1;
}

bool jf_number(const char *s, size_t len, const char *key, double *out)
{
    rd_t r = {s, len, 0};
    if (!find(&r, key)) {
        return false;
    }
    /* JSON's grammar: -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)? */
    size_t i = r.i, n = r.n;
    const char *t = r.s;
    if (i < n && t[i] == '-') {
        i++;
    }
    if (i < n && t[i] == '0') {
        i++;
    } else if (i < n && t[i] >= '1' && t[i] <= '9') {
        while (i < n && t[i] >= '0' && t[i] <= '9') {
            i++;
        }
    } else {
        return false;
    }
    if (i < n && t[i] == '.') {
        size_t d = ++i;
        while (i < n && t[i] >= '0' && t[i] <= '9') {
            i++;
        }
        if (i == d) {
            return false;
        }
    }
    if (i < n && (t[i] == 'e' || t[i] == 'E')) {
        i++;
        if (i < n && (t[i] == '+' || t[i] == '-')) {
            i++;
        }
        size_t d = i;
        while (i < n && t[i] >= '0' && t[i] <= '9') {
            i++;
        }
        if (i == d) {
            return false;
        }
    }
    if (i < n && strchr("0123456789+-.eE", t[i])) {
        return false;                       /* such as 01 or 1.2.3 */
    }
    char buf[40];
    size_t l = i - r.i;
    if (l >= sizeof(buf)) {
        return false;
    }
    memcpy(buf, t + r.i, l);
    buf[l] = 0;
    *out = strtod(buf, NULL);
    return true;
}

bool jf_absent(const char *s, size_t len, const char *key)
{
    rd_t r = {s, len, 0};
    if (find(&r, key)) {
        return r.i + 4 <= r.n && !memcmp(r.s + r.i, "null", 4);
    }
    /* Not found: absent only when s is a well-formed object. */
    rd_t w = {s, len, 0};
    ws(&w);
    if (w.i >= w.n || w.s[w.i] != '{' || !skip(&w, 0)) {
        return false;
    }
    ws(&w);
    return w.i == w.n;
}

bool jf_escape(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    if (!cap) {
        return false;
    }
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        char e[8];
        size_t n;
        if (c == '"' || c == '\\') {
            e[0] = '\\', e[1] = (char)c, n = 2;
        } else if (c < 0x20 || c == 0x7f) {
            n = (size_t)snprintf(e, sizeof(e), "\\u%04x", c);
        } else {
            e[0] = (char)c, n = 1;
        }
        if (o + n >= cap) {
            out[o] = 0;
            return false;
        }
        memcpy(out + o, e, n);
        o += n;
    }
    out[o] = 0;
    return true;
}
