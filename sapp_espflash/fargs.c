/* flasher_args.json reader, see fargs.h. */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "fargs.h"
#include "imgrules.h"

#define MAX_DEPTH 12

typedef struct {
    const char *p, *end;
    int depth;
    bool bad;
} rd_t;

static void ws(rd_t *r)
{
    while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r')) {
        r->p++;
    }
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* A string at r->p (which is at the opening quote) into out (cut to cap-1; *trunc set when cut). */
static bool read_string(rd_t *r, char *out, size_t cap, bool *trunc)
{
    size_t n = 0;
    if (trunc) {
        *trunc = false;
    }
    if (r->p >= r->end || *r->p != '"') {
        r->bad = true;
        return false;
    }
    r->p++;
    while (r->p < r->end && *r->p != '"') {
        unsigned char c = (unsigned char)*r->p++;
        if (c < 0x20) {
            r->bad = true;
            return false;
        }
        if (c == '\\') {
            if (r->p >= r->end) {
                r->bad = true;
                return false;
            }
            char e = *r->p++;
            switch (e) {
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case '"': case '\\': case '/': c = (unsigned char)e; break;
            case 'u': {
                unsigned v = 0;
                for (int i = 0; i < 4; i++) {
                    int h = r->p < r->end ? hexv(*r->p) : -1;
                    if (h < 0) {
                        r->bad = true;
                        return false;
                    }
                    v = v * 16 + (unsigned)h;
                    r->p++;
                }
                c = v < 0x80 ? (unsigned char)v : '?';      /* file names here are ASCII; anything else is not matched later */
                break;
            }
            default:
                r->bad = true;
                return false;
            }
        }
        if (out && n + 1 < cap) {
            out[n++] = (char)c;
        } else if (trunc) {
            *trunc = true;
        }
    }
    if (r->p >= r->end) {
        r->bad = true;
        return false;
    }
    r->p++;
    if (out) {
        out[n] = 0;
    }
    return true;
}

static bool skip_value(rd_t *r);

static bool skip_container(rd_t *r, char close)
{
    if (++r->depth > MAX_DEPTH) {
        r->bad = true;
        return false;
    }
    r->p++;                             /* the opening bracket */
    ws(r);
    if (r->p < r->end && *r->p == close) {
        r->p++;
        r->depth--;
        return true;
    }
    for (;;) {
        ws(r);
        if (close == '}') {
            if (!read_string(r, NULL, 0, NULL)) {
                return false;
            }
            ws(r);
            if (r->p >= r->end || *r->p++ != ':') {
                r->bad = true;
                return false;
            }
        }
        if (!skip_value(r)) {
            return false;
        }
        ws(r);
        if (r->p >= r->end) {
            r->bad = true;
            return false;
        }
        if (*r->p == ',') {
            r->p++;
            continue;
        }
        if (*r->p == close) {
            r->p++;
            r->depth--;
            return true;
        }
        r->bad = true;
        return false;
    }
}

static bool skip_value(rd_t *r)
{
    ws(r);
    if (r->p >= r->end) {
        r->bad = true;
        return false;
    }
    char c = *r->p;
    if (c == '"') {
        return read_string(r, NULL, 0, NULL);
    }
    if (c == '{') {
        return skip_container(r, '}');
    }
    if (c == '[') {
        return skip_container(r, ']');
    }
    /* number, true, false, null: run to the next delimiter */
    const char *s = r->p;
    while (r->p < r->end && !strchr(",]} \t\r\n", *r->p)) {
        r->p++;
    }
    if (r->p == s) {
        r->bad = true;
        return false;
    }
    return true;
}

typedef bool (*member_fn)(rd_t *r, const char *key, void *ctx);

/* Walk the members of the object at r->p, calling fn with the cursor at each value; fn must consume it. */
static bool each_member(rd_t *r, member_fn fn, void *ctx)
{
    char key[FARGS_PATH_MAX];
    ws(r);
    if (r->p >= r->end || *r->p != '{') {
        r->bad = true;
        return false;
    }
    if (++r->depth > MAX_DEPTH) {
        r->bad = true;
        return false;
    }
    r->p++;
    ws(r);
    if (r->p < r->end && *r->p == '}') {
        r->p++;
        r->depth--;
        return true;
    }
    for (;;) {
        ws(r);
        bool trunc;
        if (!read_string(r, key, sizeof(key), &trunc)) {
            return false;
        }
        if (trunc) {
            key[0] = 0;                 /* a key this long is not one we look for */
        }
        ws(r);
        if (r->p >= r->end || *r->p++ != ':') {
            r->bad = true;
            return false;
        }
        ws(r);
        if (!fn(r, key, ctx) || r->bad) {
            r->bad = true;
            return false;
        }
        ws(r);
        if (r->p >= r->end) {
            r->bad = true;
            return false;
        }
        if (*r->p == ',') {
            r->p++;
            continue;
        }
        if (*r->p == '}') {
            r->p++;
            r->depth--;
            return true;
        }
        r->bad = true;
        return false;
    }
}

/* ---- the members we want ---- */

typedef struct {
    fargs_t *out;
    fargs_err_t err;
} ctx_t;

static bool string_into(rd_t *r, char *dst, size_t cap)
{
    ws(r);
    if (r->p < r->end && *r->p == '"') {
        return read_string(r, dst, cap, NULL);
    }
    return skip_value(r);               /* not a string (null, say): leave it empty */
}

static bool settings_member(rd_t *r, const char *key, void *vc)
{
    fargs_t *o = ((ctx_t *)vc)->out;
    if (!strcmp(key, "flash_mode")) {
        return string_into(r, o->mode, sizeof(o->mode));
    }
    if (!strcmp(key, "flash_freq")) {
        return string_into(r, o->freq, sizeof(o->freq));
    }
    if (!strcmp(key, "flash_size")) {
        return string_into(r, o->size, sizeof(o->size));
    }
    return skip_value(r);
}

static bool extra_member(rd_t *r, const char *key, void *vc)
{
    fargs_t *o = ((ctx_t *)vc)->out;
    if (!strcmp(key, "chip")) {
        return string_into(r, o->chip, sizeof(o->chip));
    }
    return skip_value(r);
}

int fargs_path_ok(const char *path)
{
    if (!path || !path[0] || strlen(path) >= FARGS_PATH_MAX) {
        return 0;
    }
    if (path[0] == '/' || path[0] == '\\' || strchr(path, ':')) {
        return 0;
    }
    const char *s = path;
    while (*s) {
        const char *e = s;
        while (*e && *e != '/' && *e != '\\') {
            e++;
        }
        size_t n = (size_t)(e - s);
        if (n == 0 || (n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.')) {
            return 0;
        }
        s = *e ? e + 1 : e;
    }
    return 1;
}

static bool files_member(rd_t *r, const char *key, void *vc)
{
    ctx_t *c = vc;
    fargs_t *o = c->out;
    char path[FARGS_PATH_MAX];
    bool trunc = false;
    uint32_t off;
    if (!key[0] || !off_parse(key, &off)) {
        c->err = FARGS_BAD_OFFSET;
        return skip_value(r);
    }
    ws(r);
    if (r->p >= r->end || *r->p != '"') {
        c->err = FARGS_BAD_PATH;
        return skip_value(r);
    }
    if (!read_string(r, path, sizeof(path), &trunc)) {
        return false;
    }
    if (trunc || !fargs_path_ok(path)) {
        c->err = FARGS_BAD_PATH;
        return true;
    }
    if (o->nfiles >= FARGS_MAX_FILES) {
        c->err = FARGS_TOO_MANY;
        return true;
    }
    for (int i = 0; i < o->nfiles; i++) {
        if (o->files[i].offset == off) {
            c->err = FARGS_DUP_OFFSET;
            return true;
        }
    }
    fargs_file_t *f = &o->files[o->nfiles++];
    f->offset = off;
    for (size_t i = 0; path[i]; i++) {
        if (path[i] == '\\') {
            path[i] = '/';
        }
    }
    memcpy(f->path, path, strlen(path) + 1);
    return true;
}

static bool top_member(rd_t *r, const char *key, void *vc)
{
    ctx_t *c = vc;
    ws(r);
    bool obj = r->p < r->end && *r->p == '{';
    if (!strcmp(key, "flash_settings") && obj) {
        return each_member(r, settings_member, c);
    }
    if (!strcmp(key, "flash_files") && obj) {
        c->out->nfiles = 0;
        return each_member(r, files_member, c);
    }
    if (!strcmp(key, "extra_esptool_args") && obj) {
        return each_member(r, extra_member, c);
    }
    return skip_value(r);
}

fargs_err_t fargs_parse(const char *json, size_t len, fargs_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!json || len == 0 || len > FARGS_MAX_JSON) {
        return FARGS_SYNTAX;
    }
    rd_t r = {.p = json, .end = json + len};
    ctx_t c = {.out = out, .err = FARGS_OK};
    if (!each_member(&r, top_member, &c)) {
        return FARGS_SYNTAX;
    }
    ws(&r);
    if (r.p != r.end) {
        return FARGS_SYNTAX;
    }
    if (c.err != FARGS_OK) {
        return c.err;
    }
    if (out->nfiles == 0) {
        return FARGS_NO_FILES;
    }
    for (int i = 1; i < out->nfiles; i++) {         /* insertion sort by offset */
        fargs_file_t t = out->files[i];
        int k = i - 1;
        while (k >= 0 && out->files[k].offset > t.offset) {
            out->files[k + 1] = out->files[k];
            k--;
        }
        out->files[k + 1] = t;
    }
    return FARGS_OK;
}

const char *fargs_err_text(fargs_err_t e)
{
    switch (e) {
    case FARGS_OK: return "ok";
    case FARGS_SYNTAX: return "flasher_args.json is not valid";
    case FARGS_NO_FILES: return "flasher_args.json lists no files to flash";
    case FARGS_BAD_OFFSET: return "flasher_args.json has an offset that is not a number";
    case FARGS_DUP_OFFSET: return "flasher_args.json puts two files at one offset";
    case FARGS_BAD_PATH: return "flasher_args.json names a file path this app will not use";
    case FARGS_TOO_MANY: return "flasher_args.json lists more files than this app handles (16)";
    }
    return "?";
}
