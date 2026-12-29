/*
 * sapp_wg: keys, addresses, routes and wg-quick files. Plain C (see wg_core.h).
 */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include "wg_core.h"
#include "crypto.h"

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64v(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

bool wgc_key_decode(const char *b64, uint8_t out[WGC_KEY_LEN])
{
    if (!b64 || strlen(b64) != WGC_KEY_B64 - 1 || b64[WGC_KEY_B64 - 2] != '=') {
        return false;
    }
    uint8_t tmp[WGC_KEY_LEN];
    uint32_t acc = 0;
    int bits = 0;
    size_t n = 0;
    for (int i = 0; i < WGC_KEY_B64 - 2; i++) {
        int v = b64v(b64[i]);
        if (v < 0) {
            return false;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            tmp[n++] = (uint8_t)(acc >> bits);
        }
    }
    /* 43 characters carry 258 bits: 32 bytes and 2 bits that must be zero */
    if (n != WGC_KEY_LEN || (acc & ((1u << bits) - 1)) != 0) {
        return false;
    }
    memcpy(out, tmp, WGC_KEY_LEN);
    return true;
}

void wgc_key_encode(const uint8_t k[WGC_KEY_LEN], char out[WGC_KEY_B64])
{
    size_t o = 0;
    int i = 0;
    for (; i + 3 <= WGC_KEY_LEN; i += 3) {
        uint32_t v = (uint32_t)k[i] << 16 | (uint32_t)k[i + 1] << 8 | k[i + 2];
        out[o++] = B64[v >> 18 & 63];
        out[o++] = B64[v >> 12 & 63];
        out[o++] = B64[v >> 6 & 63];
        out[o++] = B64[v & 63];
    }
    uint32_t v = (uint32_t)k[i] << 16 | (uint32_t)k[i + 1] << 8;    /* the last two bytes */
    out[o++] = B64[v >> 18 & 63];
    out[o++] = B64[v >> 12 & 63];
    out[o++] = B64[v >> 6 & 63];
    out[o++] = '=';
    out[o] = 0;
}

bool wgc_key_valid(const char *b64)
{
    uint8_t k[WGC_KEY_LEN];
    return wgc_key_decode(b64, k);
}

void wgc_key_clamp(uint8_t key[WGC_KEY_LEN])
{
    key[0] &= 248;
    key[31] &= 127;
    key[31] |= 64;
}

bool wgc_key_public(const uint8_t priv[WGC_KEY_LEN], uint8_t pub[WGC_KEY_LEN])
{
    static const uint8_t base[WGC_KEY_LEN] = {9};
    return wireguard_x25519(pub, priv, base) == 0;
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

/* Decimal 0..max with no sign and no leading zero; *end after it. */
static bool number(const char *s, unsigned max, unsigned *out, const char **end)
{
    if (!digit(*s) || (*s == '0' && digit(s[1]))) {
        return false;
    }
    unsigned v = 0;
    int n = 0;
    while (digit(*s)) {
        if (++n > 5) {
            return false;
        }
        v = v * 10 + (unsigned)(*s++ - '0');
    }
    if (v > max) {
        return false;
    }
    *out = v;
    *end = s;
    return true;
}

static bool ip4_at(const char *s, uint32_t *out, const char **end)
{
    uint32_t ip = 0;
    for (int part = 0; part < 4; part++) {
        unsigned v;
        if (!number(s, 255, &v, &s)) {
            return false;
        }
        ip = ip << 8 | v;
        if (part < 3) {
            if (*s != '.') {
                return false;
            }
            s++;
        }
    }
    *out = ip;
    *end = s;
    return true;
}

bool wgc_ip4(const char *s, uint32_t *out)
{
    const char *e;
    uint32_t ip;
    if (!s || !ip4_at(s, &ip, &e) || *e) {
        return false;
    }
    *out = ip;
    return true;
}

void wgc_ip4_str(uint32_t ip, char out[16])
{
    snprintf(out, 16, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)(ip >> 16 & 255),
             (unsigned)(ip >> 8 & 255), (unsigned)(ip & 255));
}

uint32_t wgc_mask(uint8_t prefix)
{
    return prefix == 0 ? 0 : prefix >= 32 ? 0xFFFFFFFFu : ~((1u << (32 - prefix)) - 1);
}

bool wgc_cidr(const char *s, uint32_t *ip, uint8_t *prefix)
{
    const char *e;
    uint32_t a;
    unsigned p = 32;
    if (!s || !ip4_at(s, &a, &e)) {
        return false;
    }
    if (*e == '/') {
        if (!number(e + 1, 32, &p, &e)) {
            return false;
        }
    }
    if (*e) {
        return false;
    }
    *ip = a;
    *prefix = (uint8_t)p;
    return true;
}

bool wgc_endpoint(const char *s, char *host, size_t cap, uint16_t *port)
{
    if (!s || !*s || *s == '[') {
        return false;
    }
    const char *colon = strchr(s, ':');
    if (colon && strchr(colon + 1, ':')) {
        return false;                       /* a bare IPv6 address */
    }
    size_t n = colon ? (size_t)(colon - s) : strlen(s);
    if (n == 0 || n >= cap) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_')) {
            return false;
        }
    }
    unsigned p = WGC_PORT;
    if (colon) {
        const char *e;
        if (!number(colon + 1, 65535, &p, &e) || *e || p == 0) {
            return false;
        }
    }
    memcpy(host, s, n);
    host[n] = 0;
    *port = (uint16_t)p;
    return true;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) {
        s++;
    }
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) {
        *--e = 0;
    }
    return s;
}

/* Add the routes in list to r[0..*n). Same returns as wgc_routes(), but counts all of r. */
static int add_routes(const char *list, wgc_route_t *r, int *n, int max, int *skipped)
{
    char buf[512];
    if (strlen(list) >= sizeof(buf)) {
        return -1;
    }
    strcpy(buf, list);
    char *save = NULL;
    for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        char *t = trim(tok);
        if (!*t) {
            continue;
        }
        if (strchr(t, ':')) {
            if (skipped) {
                (*skipped)++;
            }
            continue;
        }
        uint32_t ip;
        uint8_t p;
        if (!wgc_cidr(t, &ip, &p)) {
            return -1;
        }
        wgc_route_t nr = {.net = ip & wgc_mask(p), .prefix = p};
        bool dup = false;
        for (int i = 0; i < *n; i++) {
            if (r[i].net == nr.net && r[i].prefix == nr.prefix) {
                dup = true;
            }
        }
        if (dup) {
            continue;
        }
        if (*n >= max) {
            return -2;
        }
        r[(*n)++] = nr;
    }
    return *n;
}

int wgc_routes(const char *list, wgc_route_t *out, int max, int *skipped)
{
    int n = 0;
    if (!list) {
        return -1;
    }
    return add_routes(list, out, &n, max, skipped);
}

bool wgc_route_match(const wgc_route_t *r, int n, uint32_t ip)
{
    for (int i = 0; i < n; i++) {
        if ((ip & wgc_mask(r[i].prefix)) == r[i].net) {
            return true;
        }
    }
    return false;
}

bool wgc_routes_str(const wgc_route_t *r, int n, char *out, size_t cap)
{
    size_t o = 0;
    if (cap == 0) {
        return false;
    }
    out[0] = 0;
    for (int i = 0; i < n; i++) {
        char ip[16];
        wgc_ip4_str(r[i].net, ip);
        int w = snprintf(out + o, cap - o, "%s%s/%u", i ? "," : "", ip, r[i].prefix);
        if (w < 0 || (size_t)w >= cap - o) {
            out[0] = 0;
            return false;
        }
        o += (size_t)w;
    }
    return true;
}

static bool is(const char *a, const char *b)
{
    return strcasecmp(a, b) == 0;
}

#define FAIL(...) do { snprintf(err, errcap, __VA_ARGS__); return false; } while (0)

bool wgc_parse_conf(const char *text, wgc_t *out, char *err, size_t errcap)
{
    enum { NONE, IFACE, PEER } sec = NONE;
    int peers = 0, line_no = 0;
    bool have_addr = false, have_allowed = false;
    char line[512];
    memset(out, 0, sizeof(*out));
    out->port = WGC_PORT;
    if (!text) {
        FAIL("no text");
    }
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        line_no++;
        if (n >= sizeof(line)) {
            FAIL("line %d: too long", line_no);
        }
        memcpy(line, p, n);
        line[n] = 0;
        p += n + (nl ? 1 : 0);
        char *hash = strchr(line, '#');
        if (hash) {
            *hash = 0;
        }
        char *l = trim(line);
        if (!*l) {
            continue;
        }
        if (*l == '[') {
            if (is(l, "[Interface]")) {
                sec = IFACE;
            } else if (is(l, "[Peer]")) {
                sec = PEER;
                if (++peers > 1) {
                    FAIL("line %d: only one [Peer] is supported", line_no);
                }
            } else {
                FAIL("line %d: unknown section %.40s", line_no, l);
            }
            continue;
        }
        char *eq = strchr(l, '=');
        if (!eq) {
            FAIL("line %d: no '='", line_no);
        }
        *eq = 0;
        char *key = trim(l), *val = trim(eq + 1);
        if (sec == NONE) {
            FAIL("line %d: %.40s outside a section", line_no, key);
        }
        if (sec == IFACE && is(key, "PrivateKey")) {
            if (!wgc_key_valid(val)) {
                FAIL("line %d: PrivateKey is not a WireGuard key", line_no);
            }
            strcpy(out->priv, val);
        } else if (sec == IFACE && is(key, "Address")) {
            char buf[256];
            if (strlen(val) >= sizeof(buf)) {
                FAIL("line %d: Address too long", line_no);
            }
            strcpy(buf, val);
            char *save = NULL;
            for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
                char *t = trim(tok);
                if (!*t) {
                    continue;
                }
                if (strchr(t, ':')) {
                    out->skipped++;
                    continue;
                }
                uint32_t ip;
                uint8_t pre;
                if (!wgc_cidr(t, &ip, &pre)) {
                    FAIL("line %d: Address %.40s", line_no, t);
                }
                if (!have_addr) {
                    out->addr = ip;
                    out->prefix = pre;
                    have_addr = true;
                } else {
                    out->skipped++;
                }
            }
        } else if (sec == IFACE && is(key, "DNS")) {
            out->dns = true;
        } else if (sec == IFACE && (is(key, "ListenPort") || is(key, "MTU") || is(key, "Table") ||
                                    is(key, "PreUp") || is(key, "PostUp") || is(key, "PreDown") ||
                                    is(key, "PostDown") || is(key, "SaveConfig") || is(key, "FwMark"))) {
            /* wg-quick's own settings; nothing to do here */
        } else if (sec == PEER && is(key, "PublicKey")) {
            if (!wgc_key_valid(val)) {
                FAIL("line %d: PublicKey is not a WireGuard key", line_no);
            }
            strcpy(out->peer, val);
        } else if (sec == PEER && is(key, "PresharedKey")) {
            if (!wgc_key_valid(val)) {
                FAIL("line %d: PresharedKey is not a WireGuard key", line_no);
            }
            strcpy(out->psk, val);
        } else if (sec == PEER && is(key, "Endpoint")) {
            if (!wgc_endpoint(val, out->host, sizeof(out->host), &out->port)) {
                FAIL("line %d: Endpoint must be host:port (IPv4 or a name)", line_no);
            }
        } else if (sec == PEER && is(key, "AllowedIPs")) {
            have_allowed = true;
            int r = add_routes(val, out->routes, &out->nroutes, WGC_ROUTES_MAX, &out->skipped);
            if (r == -2) {
                FAIL("line %d: more than %d allowed IPs", line_no, WGC_ROUTES_MAX);
            }
            if (r < 0) {
                FAIL("line %d: AllowedIPs", line_no);
            }
        } else if (sec == PEER && is(key, "PersistentKeepalive")) {
            unsigned k = 0;
            const char *e;
            if (is(val, "off")) {
                k = 0;
            } else if (!number(val, 65535, &k, &e) || *e) {
                FAIL("line %d: PersistentKeepalive", line_no);
            }
            out->keepalive = (uint16_t)k;
            out->keepalive_set = true;
        } else {
            FAIL("line %d: unknown setting %.40s", line_no, key);
        }
    }
    if (!out->priv[0]) {
        FAIL("no PrivateKey");
    }
    if (!have_addr) {
        FAIL("no IPv4 Address");
    }
    if (!peers || !out->peer[0]) {
        FAIL("no [Peer] with a PublicKey");
    }
    if (!out->host[0]) {
        FAIL("no Endpoint");
    }
    if (!have_allowed) {
        FAIL("no AllowedIPs");
    }
    if (out->nroutes == 0) {
        FAIL("AllowedIPs has no IPv4 route");
    }
    if (err && errcap) {
        err[0] = 0;
    }
    return true;
}

int wgc_blank_secrets(char *text)
{
    int count = 0;
    char *p = text;
    while (p && *p) {
        char *nl = strchr(p, '\n');
        char *end = nl ? nl : p + strlen(p);
        char *s = p;
        while (s < end && (isspace((unsigned char)*s) || *s == '#' || *s == ';')) {
            s++;                        /* a line that is commented out may hold a key, too */
        }
        char *eq = memchr(s, '=', (size_t)(end - s));
        if (eq) {
            char *k = eq;
            while (k > s && isspace((unsigned char)k[-1])) {
                k--;
            }
            size_t kl = (size_t)(k - s);
            if ((kl == 10 && !strncasecmp(s, "PrivateKey", 10)) ||
                (kl == 12 && !strncasecmp(s, "PresharedKey", 12))) {
                for (char *v = eq + 1; v < end && *v != '#'; v++) {
                    if (*v != '\r') {
                        *v = ' ';
                    }
                }
                count++;
            }
        }
        p = nl ? nl + 1 : NULL;
    }
    return count;
}

bool wgc_overwrite(const char *path, const char *text, size_t n)
{
    FILE *f = fopen(path, "r+b");
    if (!f) {
        return false;
    }
    bool ok = fwrite(text, 1, n, f) == n && fflush(f) == 0 && fsync(fileno(f)) == 0;
    return fclose(f) == 0 && ok;
}

size_t wgc_dns_query(const char *host, uint16_t id, uint8_t *out, size_t cap)
{
    size_t hl = strlen(host), at = 12;
    if (!hl || cap < 12 + hl + 2 + 4) {
        return 0;
    }
    memset(out, 0, 12);
    out[0] = (uint8_t)(id >> 8);
    out[1] = (uint8_t)id;
    out[2] = 1;                         /* recursion desired */
    out[5] = 1;                         /* one question */
    for (const char *p = host; *p;) {
        size_t l = strcspn(p, ".");
        if (!l || l > 63) {
            return 0;
        }
        out[at++] = (uint8_t)l;
        memcpy(out + at, p, l);
        at += l;
        p += l;
        p += *p == '.';
    }
    const uint8_t end[5] = {0, 0, 1, 0, 1};     /* the root, A, IN */
    memcpy(out + at, end, 5);
    return at + 5;
}

/* Behind the name at at; 0 when it runs out of the message. */
static size_t dns_skip(const uint8_t *r, size_t n, size_t at)
{
    while (at < n && r[at]) {
        if (r[at] >= 0xc0) {
            return at + 2 <= n ? at + 2 : 0;
        }
        at += r[at] + 1u;
    }
    return at < n ? at + 1 : 0;
}

bool wgc_dns_answer(const uint8_t *r, size_t n, const uint8_t *q, size_t qn, uint32_t *ip)
{
    if (n < qn || qn < 17 || r[0] != q[0] || r[1] != q[1] || !(r[2] & 0x80) || (r[3] & 15) || r[4] || r[5] != 1) {
        return false;
    }
    for (size_t i = 12; i < qn; i++) {
        if (tolower(r[i]) != tolower(q[i])) {
            return false;
        }
    }
    size_t at = qn;
    for (int left = r[6] << 8 | r[7]; left > 0; left--) {
        at = dns_skip(r, n, at);
        if (!at || at + 10 > n) {
            return false;
        }
        size_t len = (size_t)(r[at + 8] << 8 | r[at + 9]);
        bool a = !r[at] && r[at + 1] == 1 && !r[at + 2] && r[at + 3] == 1 && len == 4;
        at += 10;
        if (at + len > n) {
            return false;
        }
        if (a) {
            *ip = (uint32_t)r[at] << 24 | (uint32_t)r[at + 1] << 16 | (uint32_t)r[at + 2] << 8 | r[at + 3];
            return true;
        }
        at += len;                      /* an alias: the address follows */
    }
    return false;
}
