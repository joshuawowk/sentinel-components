/* Web control while an app runs. See sapp_remote.h. */
#include "sapp_remote.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "gfx.h"
#include "body_read.h"
#include "json_flat.h"
#include "leave_wait.h"
#include "remote_ask.h"
#include "remote_badge.h"
#include "remote_feed.h"
#include "sapp.h"
#include "sapp_auth.h"
#include "sapp_handoff.h"
#include "sn_remote.h"
#include "sn_shared.h"
#include "sn_webauth.h"

static const char *TAG = "remote";

#define SESSION_S   (12u * 3600u)           /* as the launcher's */
#define ACTIVE_US   (30LL * 1000000)
#define BODY_MAX    1024
#define SEEN_MAX    8
#define OUT_MAX     8
#define MIN_CLOCK   1700000000u
#define AUDIT_DIR   "/sdcard/sentinel"
#define AUDIT_FILE  AUDIT_DIR "/remote-control.log"
#define AUDIT_MAX   (256 * 1024)

extern const uint8_t index_gz_start[] asm("_binary_remote_index_html_gz_start");
extern const uint8_t index_gz_end[] asm("_binary_remote_index_html_gz_end");
extern const uint8_t js_gz_start[] asm("_binary_remote_app_js_gz_start");
extern const uint8_t js_gz_end[] asm("_binary_remote_app_js_gz_end");
extern const uint8_t css_gz_start[] asm("_binary_remote_app_css_gz_start");
extern const uint8_t css_gz_end[] asm("_binary_remote_app_css_gz_end");

static SemaphoreHandle_t s_mtx;             /* everything below */
static sn_remote_t *s_rec;                  /* the launcher's record (PSRAM); NULL: not running */
static httpd_handle_t s_srv;
static sapp_remote_handler_t s_handler;
static sapp_remote_busy_t s_busy;
static sapp_remote_refuse_t s_refuse;
static bool s_refuse_unknown;
static sn_lock_t s_lockout;                 /* uptime seconds */
static uint32_t s_floor;                    /* see the launcher's clock_now() */
static uint32_t s_cut;                      /* sessions ending before this were ended here */
static bool s_stopping;                     /* sapp_remote_stop() is waiting for the server */
static bool s_leaving;                      /* a return or another app's start is under way */
static uint16_t s_here, s_peer;             /* the ports of the connection its answer went out on; whoever claimed leaving has them */
static struct {
    uint8_t id[8];
    int64_t last_us;
} s_seen[SEEN_MAX];
static struct {
    uint8_t id[8];
    uint32_t until;
} s_out[OUT_MAX];                           /* signed out here */
static int s_n_out;

/* The phone's position and the app's alerts: kept before and after the server runs. */
#define FIX_FRESH_US (60LL * 1000000)
static portMUX_TYPE s_feed = portMUX_INITIALIZER_UNLOCKED;  /* everything below */
static bool s_loc_on;
static rf_fix_t s_fix;
static int64_t s_fix_us;                    /* uptime it arrived; 0: none */
static rf_ring_t *s_ring;                   /* PSRAM, from the first alert on */
static char s_run[9];                       /* new each start of the app */

static void lock(void)
{
    xSemaphoreTakeRecursive(s_mtx, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGiveRecursive(s_mtx);
}

static uint32_t up_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

/* The wall clock, or 0 while it is unset or behind the latest sign-in or sign-out. */
static uint32_t clock_now(void)
{
    time_t t = time(NULL);
    uint32_t now = t >= (time_t)MIN_CLOCK ? (uint32_t)t : 0;
    lock();
    bool behind = now && (uint64_t)now + 300 < s_floor;
    unlock();
    return behind ? 0 : now;
}

/* One line per sign-in and action, as the launcher writes them, when an SD card is mounted. */
static void audit(const char *ip, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void audit(const char *ip, const char *fmt, ...)
{
    char what[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(what, sizeof(what), fmt, ap);
    va_end(ap);
    for (char *c = what; *c; c++) {
        if ((unsigned char)*c < 0x20 || *c == 0x7f) {
            *c = '?';
        }
    }
    ESP_LOGI(TAG, "%s: %s", ip ? ip : "tab5", what);
    struct stat st;
    if (stat(AUDIT_DIR, &st) != 0) {
        return;                             /* no card, or not mounted by this app */
    }
    char when[24] = "-";
    time_t now = (time_t)clock_now();
    if (now) {
        struct tm tm;
        gmtime_r(&now, &tm);
        strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &tm);
    }
    if (stat(AUDIT_FILE, &st) == 0 && st.st_size > AUDIT_MAX) {
        remove(AUDIT_FILE ".1");
        rename(AUDIT_FILE, AUDIT_FILE ".1");
    }
    FILE *f = fopen(AUDIT_FILE, "a");
    if (f) {
        fprintf(f, "%s %s %s (in %s)\n", when, ip ? ip : "tab5", what, sapp_info() ? sapp_info()->id : "app");
        fclose(f);
    }
}

/* ------------------------------------------------------------------ answers */

static const char *const HEADERS[][2] = {
    {"Content-Security-Policy", "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'; "
                                "form-action 'self'"},
    {"X-Frame-Options", "DENY"},
    {"X-Content-Type-Options", "nosniff"},
    {"Referrer-Policy", "no-referrer"},
};
#define N_HEADERS (sizeof(HEADERS) / sizeof(HEADERS[0]))

static void headers_c(httpd_req_t *req, const char *cache)
{
    for (size_t i = 0; i < N_HEADERS; i++) {
        httpd_resp_set_hdr(req, HEADERS[i][0], HEADERS[i][1]);
    }
    httpd_resp_set_hdr(req, "Cache-Control", cache);
}

void sapp_remote_headers(httpd_req_t *req)
{
    headers_c(req, "no-store");
}

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *json)
{
    sapp_remote_headers(req);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static uint16_t port_of(const struct sockaddr_storage *a)
{
    return a->ss_family == AF_INET ? ntohs(((const struct sockaddr_in *)a)->sin_port) :
#if LWIP_IPV6
           a->ss_family == AF_INET6 ? ntohs(((const struct sockaddr_in6 *)a)->sin6_port) :
#endif
                                      0;
}

/*
 * The 202 to a return or a start, the last thing the app sends. httpd_resp_send() hands it over in some twenty pieces, and TCP holds all but
 * the first back until the client has confirmed that one: with a slow confirmation the app was gone first. So it goes out in one
 * piece that waits for nothing (TCP_NODELAY: not for the confirmation of anything sent before it either). Leaving is claimed.
 */
static esp_err_t send_leaving(httpd_req_t *req, const char *json)
{
    int fd = httpd_req_to_sockfd(req);
    struct sockaddr_storage a;
    socklen_t al = sizeof(a);
    s_here = getsockname(fd, (struct sockaddr *)&a, &al) == 0 ? port_of(&a) : 0;
    al = sizeof(a);
    s_peer = getpeername(fd, (struct sockaddr *)&a, &al) == 0 ? port_of(&a) : 0;

    size_t cap = 640 + strlen(json);
    char *b = malloc(cap);
    int n = b ? snprintf(b, cap, "HTTP/1.1 202 Accepted\r\nContent-Type: application/json\r\nContent-Length: %u\r\nCache-Control: no-store\r\n",
                         (unsigned)strlen(json)) : -1;
    for (size_t i = 0; i < N_HEADERS && n > 0 && (size_t)n < cap; i++) {
        n += snprintf(b + n, cap - (size_t)n, "%s: %s\r\n", HEADERS[i][0], HEADERS[i][1]);
    }
    if (n > 0 && (size_t)n < cap) {
        n += snprintf(b + n, cap - (size_t)n, "\r\n%s", json);
    }
    if (n < 0 || (size_t)n >= cap) {
        free(b);
        return send_json(req, "202 Accepted", json);
    }
    int now = 1, later = 0;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &now, sizeof(now));
    esp_err_t e = ESP_OK;
    for (int at = 0, k; at < n; at += k) {
        k = httpd_send(req, b + at, (size_t)(n - at));
        if (k <= 0) {
            e = ESP_FAIL;
            break;
        }
    }
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &later, sizeof(later));    /* the app may stay after all */
    free(b);
    return e;
}

static esp_err_t send_err(httpd_req_t *req, const char *status, const char *msg)
{
    char e[200], j[240];
    jf_escape(msg, e, sizeof(e));
    snprintf(j, sizeof(j), "{\"error\":\"%s\"}", e);
    return send_json(req, status, j);
}

static esp_err_t send_err_wait(httpd_req_t *req, const char *status, const char *msg, uint32_t wait)
{
    char j[200];
    snprintf(j, sizeof(j), "{\"error\":\"%s\",\"wait_s\":%lu}", msg, (unsigned long)wait);
    return send_json(req, status, j);
}

typedef struct {
    httpd_req_t *req;
} body_ctx_t;

static int body_recv(void *ctx, char *buf, size_t max)
{
    int n = httpd_req_recv(((body_ctx_t *)ctx)->req, buf, max);
    return n == HTTPD_SOCK_ERR_TIMEOUT ? BR_RECV_TIMEOUT : n;
}

static int64_t body_clock(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time();
}

/* read_body() returns this when it has already answered 408: send nothing more. */
#define READ_BODY_ANSWERED (-2)

/* The request's JSON body (at most BODY_MAX bytes, as application/json) into buf; its length,
 * -1 for a bad or failed body (the caller answers), or READ_BODY_ANSWERED. Another site's page cannot send application/json without asking first. */
static int read_body(httpd_req_t *req, char *buf, size_t cap)
{
    size_t len = req->content_len;
    char type[40];
    if (len == 0 || len >= cap || httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        strncasecmp(type, "application/json", 16) != 0 || (type[16] && type[16] != ';' && type[16] != ' ')) {
        return -1;
    }
    body_ctx_t c = {.req = req};
    br_result_t r = br_read(body_recv, body_clock, &c, buf, len);
    if (r != BR_OK) {
        sn_wa_wipe(buf, cap);
        if (r == BR_STALLED) {
            /* The body stopped coming (BR_STALL_US): drop the request instead of holding the
             * server's one task. The reply is sent, so callers must not send another. */
            httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "The request body did not arrive.");
            return READ_BODY_ANSWERED;
        }
        return -1;
    }
    buf[len] = 0;
    return (int)len;
}

static void peer_ip(httpd_req_t *req, char *out, size_t len)
{
    strlcpy(out, "?", len);
    struct sockaddr_storage a;
    socklen_t al = sizeof(a);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &al) != 0) {
        return;
    }
    if (a.ss_family == AF_INET) {
        inet_ntop(AF_INET, &((struct sockaddr_in *)&a)->sin_addr, out, len);
    }
#if LWIP_IPV6
    else if (a.ss_family == AF_INET6) {
        const uint8_t *b = (const uint8_t *)&((struct sockaddr_in6 *)&a)->sin6_addr;
        static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (!memcmp(b, mapped, sizeof(mapped))) {
            snprintf(out, len, "%u.%u.%u.%u", b[12], b[13], b[14], b[15]);
        } else {
            inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&a)->sin6_addr, out, len);
        }
    }
#endif
}

/* ------------------------------------------------------------------- sign-in */

typedef struct {
    bool cookie;
    char token[SN_TOKEN_LEN + 1];
    uint8_t id[8];
    uint32_t expires;
    char ip[48];
} auth_t;

static bool revoked(const uint8_t id[8], uint32_t now)
{
    for (uint32_t i = 0; i < s_rec->n_out; i++) {
        if (s_rec->out[i].until > now && !memcmp(s_rec->out[i].id, id, 8)) {
            return true;
        }
    }
    for (int i = 0; i < s_n_out; i++) {
        if (s_out[i].until > now && !memcmp(s_out[i].id, id, 8)) {
            return true;
        }
    }
    return false;
}

static bool authorize(httpd_req_t *req, auth_t *a)
{
    char hdr[SN_TOKEN_LEN + 16];
    a->cookie = false;
    a->token[0] = 0;
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr)) == ESP_OK && !strncmp(hdr, "Bearer ", 7)) {
        strlcpy(a->token, hdr + 7, sizeof(a->token));
        sn_wa_wipe(hdr, sizeof(hdr));
    } else {
        size_t len = sizeof(a->token);
        if (httpd_req_get_cookie_val(req, "sn_session", a->token, &len) != ESP_OK) {
            return false;
        }
        a->cookie = true;
    }
    uint32_t now = clock_now();
    if (!now || strlen(a->token) != SN_TOKEN_LEN) {
        return false;
    }
    lock();
    bool ok = s_rec && sn_token_valid(s_rec->key, a->token, now);
    if (ok) {
        char exp[9];
        memcpy(exp, a->token + 20, 8);
        exp[8] = 0;
        a->expires = (uint32_t)strtoul(exp, NULL, 16);
        ok = a->expires > s_cut && sn_wa_unhex(a->token + 3, a->id, 8) && !revoked(a->id, now);
    }
    if (ok) {
        int slot = 0;
        for (int i = 0; i < SEEN_MAX; i++) {
            if (!memcmp(s_seen[i].id, a->id, 8)) {
                slot = i;
                break;
            }
            if (s_seen[i].last_us < s_seen[slot].last_us) {
                slot = i;
            }
        }
        memcpy(s_seen[slot].id, a->id, 8);
        s_seen[slot].last_us = esp_timer_get_time();
    }
    unlock();
    return ok;
}

static bool csrf_ok(httpd_req_t *req, const auth_t *a)
{
    char v[SN_CSRF_LEN + 8];
    if (httpd_req_get_hdr_value_str(req, "X-CSRF-Token", v, sizeof(v)) != ESP_OK) {
        return false;
    }
    lock();
    bool ok = s_rec && sn_csrf_valid(s_rec->key, a->token, v);
    unlock();
    return ok;
}

/* The app's name for people; its project name when it has not said one (neither sapp_init() nor sapp_set_info()). */
static const char *app_name(void)
{
    const sapp_info_t *i = sapp_info();
    return i && i->name[0] ? i->name : esp_app_get_description()->project_name;
}

static esp_err_t api_info(httpd_req_t *req)
{
    char name[96], proj[72], j[220];
    jf_escape(app_name(), name, sizeof(name));
    jf_escape(esp_app_get_description()->project_name, proj, sizeof(proj));
    lock();
    uint32_t wait = sn_lock_wait(&s_lockout, up_s());
    unlock();
    snprintf(j, sizeof(j), "{\"api\":1,\"app\":\"%s\",\"name\":\"%s\",\"wait_s\":%lu}", proj, name,
             (unsigned long)wait);
    return send_json(req, "200 OK", j);
}

static esp_err_t api_login(httpd_req_t *req, const char *ip)
{
    lock();
    uint32_t wait = sn_lock_wait(&s_lockout, up_s());
    unlock();
    if (wait) {
        return send_err_wait(req, "429 Too Many Requests", "Too many wrong passwords. Wait, then try again.", wait);
    }
    uint32_t now = clock_now();
    if (!now) {
        return send_err(req, "503 Service Unavailable",
                        "The Tab5's clock is not set yet, or is behind the last sign-in. It sets itself on Wi-Fi.");
    }
    char body[BODY_MAX], pw[SN_PW_MAX + 2];
    int n = read_body(req, body, sizeof(body));
    if (n == READ_BODY_ANSWERED) {
        return ESP_FAIL;
    }
    if (n < 0) {
        return send_err(req, "400 Bad Request", "Send the password as JSON (Content-Type: application/json).");
    }
    bool have = jf_string(body, (size_t)n, "password", pw, sizeof(pw));
    bool want_token = jf_bool(body, (size_t)n, "token") == 1;
    sn_wa_wipe(body, sizeof(body));
    /* Not under the lock: the check takes a good part of a second, and the indicator asks for the lock
     * twice a second on the LVGL task. */
    char rec[SN_REMOTE_PW_MAX] = "";
    lock();
    if (s_rec) {
        strlcpy(rec, s_rec->pw, sizeof(rec));
    }
    unlock();
    bool good = have && rec[0] && sn_pw_check(pw, rec);
    sn_wa_wipe(rec, sizeof(rec));
    sn_wa_wipe(pw, sizeof(pw));
    if (!good) {
        lock();
        sn_lock_failed(&s_lockout, up_s());
        wait = sn_lock_wait(&s_lockout, up_s());
        unlock();
        audit(ip, "sign-in refused: wrong password%s", wait ? " (sign-in locked)" : "");
        return send_err_wait(req, "401 Unauthorized", "Wrong password.", wait);
    }
    uint8_t id[8];
    sapp_random(id, sizeof(id));
    uint32_t expires = now + SESSION_S;
    char token[SN_TOKEN_LEN + 1], csrf[SN_CSRF_LEN + 1];
    lock();
    sn_lock_succeeded(&s_lockout);
    if (now > s_floor) {
        s_floor = now;
    }
    sn_token_make(s_rec->key, id, expires, token);
    sn_csrf_make(s_rec->key, token, csrf);
    unlock();
    audit(ip, "signed in");
    char cookie[SN_TOKEN_LEN + 96], j[SN_TOKEN_LEN + SN_CSRF_LEN + 80];
    snprintf(cookie, sizeof(cookie), "sn_session=%s; Path=/; Max-Age=%u; HttpOnly; Secure; SameSite=Strict", token,
             (unsigned)SESSION_S);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    if (want_token) {
        snprintf(j, sizeof(j), "{\"csrf\":\"%s\",\"expires\":%lu,\"token\":\"%s\"}", csrf, (unsigned long)expires, token);
    } else {
        snprintf(j, sizeof(j), "{\"csrf\":\"%s\",\"expires\":%lu}", csrf, (unsigned long)expires);
    }
    esp_err_t e = send_json(req, "200 OK", j);
    sn_wa_wipe(token, sizeof(token));
    sn_wa_wipe(cookie, sizeof(cookie));
    sn_wa_wipe(j, sizeof(j));
    return e;
}

static esp_err_t api_logout(httpd_req_t *req, const auth_t *a)
{
    uint32_t now = clock_now();
    lock();
    if (now > s_floor) {
        s_floor = now;
    }
    int w = 0;
    for (int i = 0; i < s_n_out; i++) {
        if (s_out[i].until > now) {
            s_out[w++] = s_out[i];
        }
    }
    s_n_out = w;
    if (s_n_out < OUT_MAX) {
        memcpy(s_out[s_n_out].id, a->id, 8);
        s_out[s_n_out].until = a->expires;
        s_n_out++;
    } else if (a->expires > s_cut) {
        s_cut = a->expires;                 /* full: end every session up to this one */
    }
    for (int i = 0; i < SEEN_MAX; i++) {
        if (!memcmp(s_seen[i].id, a->id, 8)) {
            s_seen[i].last_us = 0;
        }
    }
    unlock();
    audit(a->ip, "signed out");
    httpd_resp_set_hdr(req, "Set-Cookie", "sn_session=; Path=/; Max-Age=0; HttpOnly; Secure; SameSite=Strict");
    return send_json(req, "200 OK", "{}");
}

static esp_err_t api_session(httpd_req_t *req, const auth_t *a)
{
    char csrf[SN_CSRF_LEN + 1], ip[96], j[220];
    lock();
    sn_csrf_make(s_rec->key, a->token, csrf);
    unlock();
    jf_escape(a->ip, ip, sizeof(ip));
    snprintf(j, sizeof(j), "{\"csrf\":\"%s\",\"expires\":%lu,\"ip\":\"%s\"}", csrf, (unsigned long)a->expires, ip);
    return send_json(req, "200 OK", j);
}

static int sessions_locked(void)
{
    int n = 0;
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < SEEN_MAX; i++) {
        if (s_seen[i].last_us && now - s_seen[i].last_us < ACTIVE_US) {
            n++;
        }
    }
    return n;
}

static esp_err_t api_status(httpd_req_t *req)
{
    const esp_app_desc_t *d = esp_app_get_description();
    char name[96], proj[72], ver[72], ip[16] = "", j[520];
    jf_escape(app_name(), name, sizeof(name));
    jf_escape(d->project_name, proj, sizeof(proj));
    jf_escape(d->version, ver, sizeof(ver));
    esp_netif_t *nif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ii;
    if (nif && esp_netif_get_ip_info(nif, &ii) == ESP_OK && ii.ip.addr) {
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&ii.ip));
    }
    lock();
    int sessions = sessions_locked();
    bool pages = s_handler != NULL;
    unlock();
    portENTER_CRITICAL(&s_feed);
    bool loc = s_loc_on;
    uint32_t alert_seq = s_ring ? s_ring->seq : 0;
    portEXIT_CRITICAL(&s_feed);
    time_t t = time(NULL);
    snprintf(j, sizeof(j),
             "{\"app\":{\"project\":\"%s\",\"name\":\"%s\",\"version\":\"%s\",\"uptime_s\":%lu,\"time\":%lu,"
             "\"pages\":%s,\"location\":%s,\"alert_seq\":%lu},\"wifi\":{\"ip\":\"%s\"},\"remote\":{\"sessions\":%d}}",
             proj, name, ver, (unsigned long)up_s(), (unsigned long)(t >= (time_t)MIN_CLOCK ? t : 0),
             pages ? "true" : "false", loc ? "true" : "false", (unsigned long)alert_seq, ip, sessions);
    return send_json(req, "200 OK", j);
}

/* The app's exit functions run on these tasks (sapp_on_exit), so they get a roomy stack. */
#define LEAVE_STACK 6144

/* Only the first return or start leaves: the rest are refused until a start fails. */
static bool leave_claim(void)
{
    lock();
    bool ok = !s_leaving;
    s_leaving = true;
    unlock();
    return ok;
}

static void leave_release(void)
{
    lock();
    s_leaving = false;
    unlock();
}

_Static_assert(SAPP_REMOTE_MAY_LEAVE == 0 && SAPP_REMOTE_REFUSED == 1, "ra_refused() takes them as numbers");

/* The app says no, with a sentence in `text`. `last`: a yes is the end of it, see sapp_remote_set_refuse(). Leaving is claimed. */
static bool refused(char *text, size_t cap, bool last)
{
    lock();
    sapp_remote_refuse_t fn = s_refuse;
    bool unknown = s_refuse_unknown;
    unlock();
    char t[RA_TEXT_MAX + 1] = "";
    if (!fn || !ra_refused(fn(t, sizeof(t), last), unknown, t)) {
        return false;
    }
    strlcpy(text, t, cap);
    return true;
}

/* The last look said yes, but the app did not leave: it is told so by a question that is not the last. */
static void not_leaving(void)
{
    char text[RA_TEXT_MAX + 1];
    refused(text, sizeof(text), false);
    leave_release();
}

/* Once the answer has arrived (or cannot any more) and nothing has stopped yet: the last look, as the app may have changed its mind
 * meanwhile. True: it stays, and leaving is no longer claimed. Waits, so on the leaving task only. */
static bool stays(void)
{
    char text[RA_TEXT_MAX + 1];
    if (!lw_wait(s_here, s_peer)) {
        ESP_LOGW(TAG, "leaving, though the client has not confirmed the answer");
    }
    if (!refused(text, sizeof(text), true)) {
        return false;
    }
    leave_release();
    audit(NULL, "stayed: the app refused after all");
    return true;
}

/* The network console, before a command that ends the app (`leaving`), and after one that did not. */
static bool console_gate(char *text, size_t cap, bool leaving)
{
    if (!leaving) {
        not_leaving();
        return false;
    }
    if (!leave_claim()) {
        strlcpy(text, "The app is already leaving.", cap);
        return true;
    }
    if (refused(text, cap, true)) {
        leave_release();
        return true;
    }
    return false;
}

static void return_task(void *arg)
{
    (void)arg;
    if (!stays()) {
        sapp_return_to_launcher();
    }
    vTaskDelete(NULL);
}

/* Leaving has been claimed; the app may refuse, whatever the body says, or want a yes first. True: answered with what it
 * says, and no longer claimed. */
static bool held_back(httpd_req_t *req, const auth_t *a, const char *body, int len, esp_err_t *answered)
{
    lock();
    sapp_remote_busy_t fn = s_busy;
    unlock();
    char j[RA_JSON_MAX], text[RA_TEXT_MAX + 1];
    if (refused(text, sizeof(text), false)) {
        audit(a->ip, "return or start refused by the app");
        ra_refusal_json(text, j);
    } else if (!ra_ask(fn, body, len, j)) {
        return false;
    }
    leave_release();
    *answered = send_json(req, "409 Conflict", j);
    return true;
}

static esp_err_t api_return(httpd_req_t *req, const auth_t *a)
{
    char body[BODY_MAX];
    int n = read_body(req, body, sizeof(body));     /* none, or one that cannot be read: not confirmed */
    if (n == READ_BODY_ANSWERED) {
        return ESP_FAIL;
    }
    if (!leave_claim()) {
        return send_err(req, "409 Conflict", "The app is already leaving.");
    }
    esp_err_t asked;
    if (held_back(req, a, body, n, &asked)) {
        return asked;
    }
    audit(a->ip, "returned to Sentinel");
    esp_err_t e = send_leaving(req, "{}");
    if (xTaskCreate(return_task, "remote_ret", LEAVE_STACK, NULL, 5, NULL) != pdPASS) {
        leave_release();
    }
    return e;
}

typedef struct {
    char name[SAPP_HANDOFF_MAX + 1];
} start_t;

static void start_task(void *arg)
{
    start_t *s = arg;
    if (!stays()) {
        esp_err_t e = sapp_handoff(s->name, NULL);  /* returns only when it failed */
        ESP_LOGE(TAG, "handoff to %s: %s", s->name, esp_err_to_name(e));
        not_leaving();
    }
    free(s);
    vTaskDelete(NULL);
}

static esp_err_t api_start(httpd_req_t *req, const auth_t *a)
{
    char body[BODY_MAX];
    int n = read_body(req, body, sizeof(body));
    if (n == READ_BODY_ANSWERED) {
        return ESP_FAIL;
    }
    start_t *s = calloc(1, sizeof(*s));
    if (!s) {
        return send_err(req, "500 Internal Server Error", "No memory.");
    }
    if (n < 0 || !jf_string(body, (size_t)n, "name", s->name, sizeof(s->name)) || !s->name[0]) {
        free(s);
        return send_err(req, "400 Bad Request", "Say which app: {\"name\": <its project or shown name>}.");
    }
    if (!sapp_handoff_available()) {
        free(s);
        return send_err(req, "501 Not Implemented", "The launcher that started this app cannot start another one.");
    }
    if (!leave_claim()) {
        free(s);
        return send_err(req, "409 Conflict", "The app is already leaving.");
    }
    esp_err_t asked;
    if (held_back(req, a, body, n, &asked)) {
        free(s);
        return asked;
    }
    audit(a->ip, "started %s", s->name);
    char e1[160], j[200];
    jf_escape(s->name, e1, sizeof(e1));
    snprintf(j, sizeof(j), "{\"starting\":\"%s\"}", e1);
    esp_err_t e = send_leaving(req, j);
    if (xTaskCreate(start_task, "remote_start", LEAVE_STACK, s, 5, NULL) != pdPASS) {
        free(s);
        leave_release();
    }
    return e;
}

/* POST /api/v1/location: the phone's position, once the app turned it on. */
static esp_err_t api_location(httpd_req_t *req)
{
    portENTER_CRITICAL(&s_feed);
    bool on = s_loc_on;
    portEXIT_CRITICAL(&s_feed);
    if (!on) {
        return send_err(req, "404 Not Found", "This app does not use the phone's location.");
    }
    char body[BODY_MAX];
    int n = read_body(req, body, sizeof(body));
    if (n == READ_BODY_ANSWERED) {
        return ESP_FAIL;
    }
    rf_fix_t f;
    if (n < 0 || !rf_fix_parse(body, (size_t)n, &f)) {
        return send_err(req, "400 Bad Request",
                        "Send {\"lat\", \"lon\", \"acc_m\", \"time\"} (and \"alt_m\", \"speed_mps\", \"course_deg\") in range.");
    }
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_feed);
    on = s_loc_on;                          /* turned off while the body came in: then it is not kept */
    if (on) {
        s_fix = f;
        s_fix_us = now ? now : 1;
    }
    portEXIT_CRITICAL(&s_feed);
    if (!on) {
        return send_err(req, "404 Not Found", "This app does not use the phone's location.");
    }
    sapp_remote_headers(req);
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static void run_id_locked(void)
{
    if (!s_run[0]) {
        snprintf(s_run, sizeof(s_run), "%08lx", (unsigned long)esp_random());
    }
}

/* GET /api/v1/alerts?after=<seq>: the app's alerts newer than seq. */
static esp_err_t api_alerts(httpd_req_t *req)
{
    char q[64], v[16];
    uint32_t after = 0;
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "after", v, sizeof(v)) == ESP_OK) {
        after = (uint32_t)strtoul(v, NULL, 10);
    }
    rf_ring_t *r = heap_caps_calloc(1, sizeof(*r), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *j = heap_caps_malloc(RF_JSON_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!r || !j) {
        heap_caps_free(r);
        heap_caps_free(j);
        return send_err(req, "500 Internal Server Error", "No memory.");
    }
    char run[sizeof(s_run)];
    portENTER_CRITICAL(&s_feed);
    run_id_locked();
    if (s_ring) {
        memcpy(r, s_ring, sizeof(*r));
    }
    memcpy(run, s_run, sizeof(run));
    portEXIT_CRITICAL(&s_feed);
    size_t n = rf_alerts_json(r, run, after, j, RF_JSON_MAX);
    esp_err_t e = send_json(req, "200 OK", n ? j : "{}");
    heap_caps_free(r);
    heap_caps_free(j);
    return e;
}

static esp_err_t route(httpd_req_t *req, const char *path, auth_t *a)
{
    peer_ip(req, a->ip, sizeof(a->ip));
    bool get = req->method == HTTP_GET, post = req->method == HTTP_POST;
    if (!strcmp(path, "/api/v1/info")) {
        return get ? api_info(req) : send_err(req, "405 Method Not Allowed", "Use GET.");
    }
    if (!strcmp(path, "/api/v1/login")) {
        return post ? api_login(req, a->ip) : send_err(req, "405 Method Not Allowed", "Use POST.");
    }
    if (!authorize(req, a)) {
        return send_err(req, "401 Unauthorized", "Sign in first.");
    }
    if (!get && a->cookie && !csrf_ok(req, a)) {
        return send_err(req, "403 Forbidden", "The page's security token is missing or old. Reload the page.");
    }
    if (!strncmp(path, "/app/", 5)) {
        lock();
        sapp_remote_handler_t fn = s_handler;
        unlock();
        return fn ? fn(req, path) : send_err(req, "404 Not Found", "This app has no pages of its own.");
    }
    if (!strcmp(path, "/api/v1/session")) {
        return get ? api_session(req, a) : send_err(req, "405 Method Not Allowed", "Use GET.");
    }
    if (!strcmp(path, "/api/v1/logout")) {
        return post ? api_logout(req, a) : send_err(req, "405 Method Not Allowed", "Use POST.");
    }
    if (!strcmp(path, "/api/v1/status")) {
        return get ? api_status(req) : send_err(req, "405 Method Not Allowed", "Use GET.");
    }
    if (!strcmp(path, "/api/v1/return")) {
        return post ? api_return(req, a) : send_err(req, "405 Method Not Allowed", "Use POST.");
    }
    if (!strcmp(path, "/api/v1/apps/start")) {
        return post ? api_start(req, a) : send_err(req, "405 Method Not Allowed", "Use POST.");
    }
    if (!strcmp(path, "/api/v1/location")) {
        return post ? api_location(req) : send_err(req, "405 Method Not Allowed", "Use POST.");
    }
    if (!strcmp(path, "/api/v1/alerts")) {
        return get ? api_alerts(req) : send_err(req, "405 Method Not Allowed", "Use GET.");
    }
    return send_err(req, "404 Not Found", "Not while an app runs. Return to Sentinel for that.");
}

static esp_err_t send_file(httpd_req_t *req, const char *type, const uint8_t *start, const uint8_t *end)
{
    headers_c(req, "no-cache");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_type(req, type);
    return httpd_resp_send(req, (const char *)start, end - start);
}

static esp_err_t on_request(httpd_req_t *req)
{
    char path[128];
    size_t n = strcspn(req->uri, "?#");
    if (n >= sizeof(path)) {
        return send_err(req, "414 URI Too Long", "No such page.");
    }
    memcpy(path, req->uri, n);
    path[n] = 0;
    if (!strncmp(path, "/api/", 5) || !strncmp(path, "/app/", 5)) {
        auth_t a;
        esp_err_t e = route(req, path, &a);
        sn_wa_wipe(&a, sizeof(a));
        return e;
    }
    if (req->method != HTTP_GET) {
        return send_err(req, "405 Method Not Allowed", "Use GET.");
    }
    if (!strcmp(path, "/") || !strcmp(path, "/index.html")) {
        return send_file(req, "text/html; charset=utf-8", index_gz_start, index_gz_end);
    }
    if (!strcmp(path, "/app.js")) {
        return send_file(req, "text/javascript; charset=utf-8", js_gz_start, js_gz_end);
    }
    if (!strcmp(path, "/app.css")) {
        return send_file(req, "text/css; charset=utf-8", css_gz_start, css_gz_end);
    }
    sapp_remote_headers(req);
    httpd_resp_set_status(req, "404 Not Found");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_send(req, "Not found", HTTPD_RESP_USE_STRLEN);
}

/* --------------------------------------------------------- the indicator */

void sapp_remote_end_sessions(void)
{
    if (!sapp_remote_running()) {
        return;
    }
    uint32_t now = clock_now();
    uint32_t t = now ? now : (uint32_t)time(NULL);
    lock();
    /* Every token issued until now: it expires a session after its sign-in, which was at the
     * latest at s_floor, and the clock may be behind that. */
    s_cut = (t > s_floor ? t : s_floor) + SESSION_S;
    memset(s_seen, 0, sizeof(s_seen));
    unlock();
    audit(NULL, "every session ended on the Tab5 (for this app's run)");
}

static void badge_make(void *arg)
{
    esp_timer_handle_t *self = arg;
    if (!gfx_ready()) {
        return;                             /* try again in a second */
    }
    gfx_lock();
    rb_make(sapp_remote_active);
    gfx_unlock();
    esp_timer_stop(*self);
}

/* ------------------------------------------------------------------ public */

static bool record_load(sn_remote_t *r)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY,
                                                        SN_SHARED_LABEL);
    uint8_t hdr[SN_REMOTE_HDR];
    if (!p || p->size < SN_REMOTE_AT + SN_REMOTE_SIZE || esp_partition_read(p, SN_REMOTE_AT, hdr, sizeof(hdr)) != ESP_OK) {
        return false;
    }
    size_t len = sn_remote_len(hdr, sizeof(hdr));
    uint8_t *b = len ? malloc(len) : NULL;
    bool ok = b && esp_partition_read(p, SN_REMOTE_AT, b, len) == ESP_OK && sn_remote_decode(b, len, r);
    if (b) {
        sn_wa_wipe(b, len);
        free(b);
    }
    return ok;
}

esp_err_t sapp_remote_start(void)
{
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateRecursiveMutex();
    }
    lock();
    if (s_srv) {
        unlock();
        return ESP_OK;
    }
    if (s_stopping) {
        unlock();
        return ESP_ERR_INVALID_STATE;       /* another task is stopping it */
    }
    sn_remote_t *r = heap_caps_calloc(1, sizeof(*r), MALLOC_CAP_SPIRAM);
    if (!r || !record_load(r)) {
        heap_caps_free(r);
        unlock();
        ESP_LOGI(TAG, "web control is off in the launcher: not serving");
        return ESP_ERR_NOT_FOUND;
    }
    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.httpd.uri_match_fn = httpd_uri_match_wildcard;
    cfg.httpd.max_uri_handlers = 1;
    cfg.httpd.max_open_sockets = 4;
    cfg.httpd.lru_purge_enable = true;
    cfg.httpd.max_resp_headers = 12;
    cfg.httpd.stack_size = 10240;           /* PBKDF2 and the TLS handshake run on it */
    cfg.httpd.recv_wait_timeout = 10;
    cfg.httpd.send_wait_timeout = 10;
    cfg.httpd.ctrl_port = 32771;            /* sapp_mirror has 32770 */
    cfg.servercert = (const uint8_t *)r->cert;
    cfg.servercert_len = strlen(r->cert) + 1;
    cfg.prvtkey_pem = (const uint8_t *)r->pkey;
    cfg.prvtkey_len = strlen(r->pkey) + 1;
    cfg.port_secure = 443;
    httpd_handle_t srv = NULL;
    esp_err_t e = httpd_ssl_start(&srv, &cfg);
    const httpd_uri_t uri = {.uri = "/*", .method = HTTP_ANY, .handler = on_request};
    if (e == ESP_OK && (e = httpd_register_uri_handler(srv, &uri)) != ESP_OK) {
        httpd_ssl_stop(srv);
    }
    if (e != ESP_OK) {
        sn_wa_wipe(r, sizeof(*r));
        heap_caps_free(r);
        unlock();
        ESP_LOGE(TAG, "the server did not start: %s", esp_err_to_name(e));
        return e;
    }
    sn_wa_wipe(r->pkey, sizeof(r->pkey));   /* the server keeps its own copy */
    s_rec = r;
    if (r->floor > s_floor) {
        s_floor = r->floor;                 /* a start after a stop keeps the sign-ins made here */
    }
    s_srv = srv;
    static esp_timer_handle_t badge_timer;
    if (!badge_timer) {
        const esp_timer_create_args_t ta = {.callback = badge_make, .arg = &badge_timer, .name = "remote_badge"};
        if (esp_timer_create(&ta, &badge_timer) == ESP_OK) {
            esp_timer_start_periodic(badge_timer, 1000000);
        }
    }
    unlock();
    audit(NULL, "remote control on");
    return ESP_OK;
}

void sapp_remote_stop(void)
{
    if (!s_mtx) {
        return;
    }
    lock();
    httpd_handle_t srv = s_srv;
    if (!srv) {
        unlock();
        return;                             /* not running, or another task is stopping it */
    }
    s_srv = NULL;
    s_stopping = true;                      /* a start waits: the record stays until the server stops */
    unlock();
    httpd_ssl_stop(srv);                    /* not under the lock: its handlers take it */
    lock();
    if (s_rec) {
        sn_wa_wipe(s_rec, sizeof(*s_rec));
        heap_caps_free(s_rec);
        s_rec = NULL;
    }
    memset(s_seen, 0, sizeof(s_seen));
    s_stopping = false;
    unlock();
}

bool sapp_remote_running(void)
{
    if (!s_mtx) {
        return false;
    }
    lock();
    bool on = s_srv != NULL;
    unlock();
    return on;
}

int sapp_remote_sessions(void)
{
    if (!s_mtx) {
        return 0;
    }
    lock();
    int n = s_srv ? sessions_locked() : 0;
    unlock();
    return n;
}

bool sapp_remote_active(void)
{
    return sapp_remote_sessions() > 0;
}

void sapp_remote_set_busy(sapp_remote_busy_t fn)
{
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateRecursiveMutex();
    }
    lock();
    s_busy = fn;
    unlock();
}

void console_set_remote_gate(bool (*fn)(char *text, size_t cap, bool leaving));       /* sapp_core/console.c */

void sapp_remote_set_refuse(sapp_remote_refuse_t fn, bool refuse_unknown)
{
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateRecursiveMutex();
    }
    lock();
    s_refuse = fn;
    s_refuse_unknown = refuse_unknown;
    unlock();
    console_set_remote_gate(fn ? console_gate : NULL);
}

void sapp_remote_set_handler(sapp_remote_handler_t fn)
{
    if (!s_mtx) {
        s_mtx = xSemaphoreCreateRecursiveMutex();
    }
    lock();
    s_handler = fn;
    unlock();
}

void sapp_remote_location(bool on)
{
    portENTER_CRITICAL(&s_feed);
    s_loc_on = on;
    if (!on) {
        memset(&s_fix, 0, sizeof(s_fix));
        s_fix_us = 0;
    }
    portEXIT_CRITICAL(&s_feed);
}

bool sapp_remote_location_get(sapp_fix_t *fix)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_feed);
    bool ok = s_loc_on && s_fix_us && now - s_fix_us < FIX_FRESH_US;
    rf_fix_t f = s_fix;
    int64_t at = s_fix_us;
    portEXIT_CRITICAL(&s_feed);
    if (!ok) {
        return false;
    }
    fix->lat = f.lat;
    fix->lon = f.lon;
    fix->acc_m = f.acc_m;
    fix->alt_m = f.alt_m;
    fix->speed_mps = f.speed_mps;
    fix->course_deg = f.course_deg;
    fix->time = f.time;
    fix->age_ms = (uint32_t)((now - at) / 1000);
    return true;
}

void sapp_remote_notify(const char *title, const char *text)
{
    time_t t = time(NULL);
    rf_ring_t *made = s_ring ? NULL : heap_caps_calloc(1, sizeof(*made), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    portENTER_CRITICAL(&s_feed);
    if (!s_ring) {
        s_ring = made;
        made = NULL;
    }
    if (!s_ring) {
        portEXIT_CRITICAL(&s_feed);
        ESP_LOGW(TAG, "no memory for an alert");
        return;
    }
    run_id_locked();
    uint32_t seq = rf_alert_add(s_ring, t >= (time_t)MIN_CLOCK ? (uint32_t)t : 0, title, text);
    portEXIT_CRITICAL(&s_feed);
    heap_caps_free(made);                   /* another task's first alert came at the same time */
    ESP_LOGI(TAG, "alert %lu", (unsigned long)seq);
}
