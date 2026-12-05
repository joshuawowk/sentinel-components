#include "mirror_core.h"
#include <ctype.h>
#include <string.h>

/* ---- input from the page ---- */

/* A decimal number at *p, without sign or leading zero (a lone "0" is fine), at most 6 digits,
 * followed by a space or the end. Moves *p past it. */
static bool number(const char **p, long *out)
{
    const char *s = *p;
    if (!isdigit((unsigned char)*s) || (s[0] == '0' && isdigit((unsigned char)s[1]))) {
        return false;
    }
    long v = 0;
    int n = 0;
    while (isdigit((unsigned char)*s)) {
        if (++n > 6) {
            return false;
        }
        v = v * 10 + (*s++ - '0');
    }
    if (*s != ' ' && *s != 0) {
        return false;
    }
    *out = v;
    *p = s;
    return true;
}

/* Read n numbers, each after one space; then only the end of the line may follow. */
static bool numbers(const char *s, long *v, int n)
{
    for (int i = 0; i < n; i++) {
        if (*s++ != ' ' || !number(&s, &v[i])) {
            return false;
        }
    }
    return *s == 0;
}

static int clamp_ms(long ms)
{
    return ms < MI_MS_MIN ? MI_MS_MIN : ms > MI_MS_MAX ? MI_MS_MAX : (int)ms;
}

static bool on_screen(long x, long y, int w, int h)
{
    return x >= 0 && y >= 0 && x < w && y < h;
}

bool mi_parse(const char *line, int w, int h, mi_input_t *out)
{
    if (!line || !out) {
        return false;
    }
    size_t len = strlen(line);
    if (len > 0 && line[len - 1] == '\n') {
        len--;
    }
    if (len == 0 || len > MI_LINE_MAX) {
        return false;
    }
    char s[MI_LINE_MAX + 1];
    memcpy(s, line, len);
    s[len] = 0;
    if (memchr(s, '\n', len) || memchr(s, '\r', len)) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    long v[5];
    if (!strncmp(s, "tap", 3) && numbers(s + 3, v, 3)) {
        if (!on_screen(v[0], v[1], w, h)) {
            return false;
        }
        out->kind = MI_TAP;
        out->x0 = out->x1 = (int)v[0];
        out->y0 = out->y1 = (int)v[1];
        out->ms = clamp_ms(v[2]);
        return true;
    }
    if (!strncmp(s, "drag", 4) && numbers(s + 4, v, 5)) {
        if (!on_screen(v[0], v[1], w, h) || !on_screen(v[2], v[3], w, h)) {
            return false;
        }
        out->kind = MI_DRAG;
        out->x0 = (int)v[0];
        out->y0 = (int)v[1];
        out->x1 = (int)v[2];
        out->y1 = (int)v[3];
        out->ms = clamp_ms(v[4]);
        return true;
    }
    if (!strncmp(s, "key", 3) && numbers(s + 3, v, 2)) {
        if (v[0] < 0x04 || v[0] > 0xE7 || v[1] > 0xFF) {
            return false;
        }
        out->kind = MI_KEY;
        out->usage = (uint8_t)v[0];
        out->mods = (uint8_t)v[1];
        return true;
    }
    return false;
}

int mi_parse_body(const char *body, int w, int h, mi_input_t *out, int max)
{
    if (!body || !out || max < 1) {
        return -1;
    }
    size_t len = strlen(body);
    if (len == 0 || len > MI_BODY_MAX) {
        return -1;
    }
    int n = 0, gestures = 0;
    const char *p = body;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t l = nl ? (size_t)(nl - p) : strlen(p);
        if (l == 0 || l > MI_LINE_MAX || n >= max || n >= MI_BATCH_MAX) {
            return -1;
        }
        char line[MI_LINE_MAX + 1];
        memcpy(line, p, l);
        line[l] = 0;
        if (!mi_parse(line, w, h, &out[n])) {
            return -1;
        }
        if (out[n].kind != MI_KEY && ++gestures > 1) {
            return -1;
        }
        n++;
        p = nl ? nl + 1 : p + l;
    }
    return n;
}

/* ---- login ---- */

static int b64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* Standard base64 with optional padding; -1 on a bad character or when out is too small. */
static int b64_decode(const char *in, size_t n, uint8_t *out, size_t cap)
{
    while (n > 0 && in[n - 1] == '=') {
        n--;
    }
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        int v = b64_value(in[i]);
        if (v < 0) {
            return -1;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o >= cap) {
                return -1;
            }
            out[o++] = (uint8_t)(acc >> bits);
            acc &= (1u << bits) - 1;
        }
    }
    return (int)o;
}

bool mi_basic_password(const char *header, char *pass, size_t plen)
{
    if (!header || !pass || plen == 0) {
        return false;
    }
    static const char scheme[] = "basic ";
    for (size_t i = 0; i < sizeof(scheme) - 1; i++) {
        if (tolower((unsigned char)header[i]) != scheme[i]) {
            return false;
        }
    }
    const char *b = header + sizeof(scheme) - 1;
    while (*b == ' ') {
        b++;
    }
    size_t n = strlen(b);
    while (n > 0 && b[n - 1] == ' ') {
        n--;
    }
    uint8_t raw[192];
    int len = b64_decode(b, n, raw, sizeof(raw));
    if (len < 0) {
        return false;
    }
    const uint8_t *colon = memchr(raw, ':', (size_t)len);
    if (!colon || memchr(raw, 0, (size_t)len)) {
        memset(raw, 0, sizeof(raw));
        return false;
    }
    size_t pl = (size_t)len - (size_t)(colon - raw) - 1;
    bool ok = pl + 1 <= plen;
    if (ok) {
        memcpy(pass, colon + 1, pl);
        pass[pl] = 0;
    }
    memset(raw, 0, sizeof(raw));
    return ok;
}

void mi_lockout_init(mi_lockout_t *l)
{
    memset(l, 0, sizeof(*l));
}

bool mi_lockout_blocked(const mi_lockout_t *l, int64_t now_us)
{
    return now_us < l->blocked_until_us;
}

int mi_lockout_retry_s(const mi_lockout_t *l, int64_t now_us)
{
    if (now_us >= l->blocked_until_us) {
        return 0;
    }
    return (int)((l->blocked_until_us - now_us + 999999) / 1000000);
}

bool mi_lockout_fail(mi_lockout_t *l, int64_t now_us)
{
    if (now_us < 1) {
        now_us = 1;                     /* 0 means "no entry" */
    }
    l->fail_us[l->next] = now_us;
    l->next = (l->next + 1) % MI_LOCK_FAILS;
    int recent = 0;
    for (int i = 0; i < MI_LOCK_FAILS; i++) {
        recent += l->fail_us[i] && now_us - l->fail_us[i] < MI_LOCK_WINDOW_US;
    }
    if (recent >= MI_LOCK_FAILS) {
        l->blocked_until_us = now_us + MI_LOCK_BLOCK_US;
        memset(l->fail_us, 0, sizeof(l->fail_us));
        l->next = 0;
        return true;
    }
    return false;
}

void mi_lockout_ok(mi_lockout_t *l)
{
    memset(l->fail_us, 0, sizeof(l->fail_us));
    l->next = 0;
}

void mi_peers_clear(mi_peers_t *p)
{
    memset(p, 0, sizeof(*p));
}

static int peer_find(const mi_peers_t *p, const uint8_t addr[16])
{
    for (int i = 0; i < MI_PEERS; i++) {
        if (p->seen_us[i] && memcmp(p->addr[i], addr, 16) == 0) {
            return i;
        }
    }
    return -1;
}

bool mi_peers_has(const mi_peers_t *p, const uint8_t addr[16])
{
    return peer_find(p, addr) >= 0;
}

void mi_peers_add(mi_peers_t *p, const uint8_t addr[16], int64_t now_us)
{
    if (now_us < 1) {
        now_us = 1;
    }
    int i = peer_find(p, addr);
    if (i < 0) {
        i = 0;
        for (int k = 1; k < MI_PEERS; k++) {        /* a free slot, else the oldest */
            if (p->seen_us[k] < p->seen_us[i]) {
                i = k;
            }
        }
        memcpy(p->addr[i], addr, 16);
    }
    p->seen_us[i] = now_us;
}

void mi_peers_drop(mi_peers_t *p, const uint8_t addr[16])
{
    int i = peer_find(p, addr);
    if (i >= 0) {
        p->seen_us[i] = 0;
        memset(p->addr[i], 0, 16);
    }
}

/* ---- frames ---- */

uint32_t mi_hash(const uint32_t *words, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) {
        h ^= words[i];
        h *= 16777619u;
    }
    return h ? h : 1;
}
