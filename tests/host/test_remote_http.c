/*
 * Web control's own server (sapp_remote/remote.c, included, with its real sign-in, answers and record) over a fake HTTP server
 * and FreeRTOS: which requests end or replace the running app, and that an app's refusal (sapp_remote_set_refuse()) stops each
 * of them, whatever the request says and whenever the app's answer changes. Leaving is a longjmp out of the task.
 */
#include <setjmp.h>
#include <time.h>
#include <unistd.h>
#include "fake_idf.h"
const uint8_t fake_page[6][1] asm("fake_page");
#define EMPTY(sym) asm(".global " sym "\n.set " sym ", fake_page")
EMPTY("_binary_remote_index_html_gz_start"); EMPTY("_binary_remote_index_html_gz_end");
EMPTY("_binary_remote_app_js_gz_start"); EMPTY("_binary_remote_app_js_gz_end");
EMPTY("_binary_remote_app_css_gz_start"); EMPTY("_binary_remote_app_css_gz_end");
#include "../../sapp_remote/remote.c"
#include "t.h"

/* ---------------------------------------------------------------- the fakes */

static int64_t s_us = 5000000;
int64_t esp_timer_get_time(void) { return s_us; }
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void) { return 1; }
static int s_held;
void xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t t) { (void)s; (void)t; s_held++; }
void xSemaphoreGiveRecursive(SemaphoreHandle_t s) { (void)s; s_held--; }
void esp_fill_random(void *p, size_t n) { memset(p, 0x5a, n); }
const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t d = {"sentinel-x", "v1"};
    return &d;
}
const sapp_info_t *sapp_info(void) { return NULL; }
bool gfx_ready(void) { return false; }
void gfx_lock(void) {}
void gfx_unlock(void) {}
void rb_make(bool (*active)(void)) { (void)active; }

static uint8_t s_shared[SN_REMOTE_AT + SN_REMOTE_SIZE];
static const esp_partition_t PART = {sizeof(s_shared)};
const esp_partition_t *esp_partition_find_first(int t, int s, const char *l) { (void)t; (void)s; (void)l; return &PART; }
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n)
{
    (void)p;
    memcpy(dst, s_shared + off, n);
    return ESP_OK;
}

static esp_err_t (*s_handler_fn)(httpd_req_t *);
esp_err_t httpd_ssl_start(httpd_handle_t *h, httpd_ssl_config_t *c) { (void)c; *h = &s_handler_fn; return ESP_OK; }
esp_err_t httpd_ssl_stop(httpd_handle_t h) { (void)h; return ESP_OK; }
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u) { (void)h; s_handler_fn = u->handler; return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *k, const char *v) { (void)r; (void)k; (void)v; return ESP_OK; }
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { strcpy(r->status, s); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { (void)r; (void)t; return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, long n)
{
    CHECK(!s_held && (!b || n < 0 || n == 0));
    snprintf(r->answer, sizeof(r->answer), "%s", b && n < 0 ? b : "");
    return ESP_OK;
}
esp_err_t httpd_resp_send_err(httpd_req_t *r, int code, const char *m) { (void)m; sprintf(r->status, "%d", code); return ESP_OK; }
int httpd_req_recv(httpd_req_t *r, char *b, size_t n) { memcpy(b, r->body, n); return (int)n; }

/* The client's connection: a real one on this PC, so that the ports and TCP_NODELAY are the socket's own. */
static int s_fd = -1, s_client = -1;
static void connection(void)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t al = sizeof(a);
    int l = socket(AF_INET, SOCK_STREAM, 0);
    s_client = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(!bind(l, (struct sockaddr *)&a, al) && !listen(l, 1) && !getsockname(l, (struct sockaddr *)&a, &al) &&
          !connect(s_client, (struct sockaddr *)&a, al) && (s_fd = accept(l, NULL, NULL)) >= 0);
    close(l);
}
static uint16_t port(int fd)
{
    struct sockaddr_in a;
    socklen_t al = sizeof(a);
    return getsockname(fd, (struct sockaddr *)&a, &al) ? 0 : ntohs(a.sin_port);
}
static bool nodelay(void)
{
    int on = 0;
    socklen_t l = sizeof(on);
    return !getsockopt(s_fd, IPPROTO_TCP, TCP_NODELAY, &on, &l) && on;
}
int httpd_req_to_sockfd(httpd_req_t *r) { (void)r; return s_fd; }

/* An answer made by sapp_remote itself. It must be whole, and wait for nothing. */
static int s_pieces, s_at_once;             /* how many httpd_send() had; how many bytes it takes in one call (0: all) */
static bool s_send_fails;
static char s_raw[2400];
int httpd_send(httpd_req_t *r, const char *b, size_t n)
{
    CHECK(!s_held && nodelay());
    if (s_send_fails) {
        return -1;
    }
    if (!s_pieces++) {
        s_raw[0] = 0;
    }
    n = s_at_once && n > (size_t)s_at_once ? (size_t)s_at_once : n;
    CHECK(strlen(s_raw) + n < sizeof(s_raw));
    strncat(s_raw, b, n);
    const char *body = strstr(s_raw, "\r\n\r\n"), *len = strstr(s_raw, "\r\nContent-Length: ");
    if (body && len && (size_t)atoi(len + 18) == strlen(body + 4)) {
        CHECK(sscanf(s_raw, "HTTP/1.1 %39[^\r]", r->status) == 1);
        snprintf(r->answer, sizeof(r->answer), "%s", body + 4);
    }
    return (int)n;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *k, char *v, size_t n)
{
    if (!strcmp(k, "Authorization") && r->token) {
        snprintf(v, n, "Bearer %s", r->token);
        return ESP_OK;
    }
    if (!strcmp(k, "Content-Type") && r->body) {
        snprintf(v, n, "application/json");
        return ESP_OK;
    }
    return ESP_FAIL;
}
esp_err_t httpd_req_get_cookie_val(httpd_req_t *r, const char *k, char *v, size_t *n) { (void)r; (void)k; (void)v; (void)n; return ESP_FAIL; }
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *b, size_t n) { (void)r; (void)b; (void)n; return ESP_FAIL; }
esp_err_t httpd_query_key_value(const char *q, const char *k, char *v, size_t n) { (void)q; (void)k; (void)v; (void)n; return ESP_FAIL; }

/* A task runs when the test says so. */
static void (*s_task)(void *);
static void *s_arg;
static jmp_buf s_end;
static char s_left[40];                     /* how the app was left, "" while it runs */
static bool s_no_task, s_handoff_fails;
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio, void *h)
{
    (void)name; (void)stack; (void)prio; (void)h;
    if (s_no_task) {
        return 0;
    }
    CHECK(!s_task);
    s_task = fn;
    s_arg = arg;
    return pdPASS;
}
void vTaskDelete(void *t) { (void)t; longjmp(s_end, 1); }
void sapp_return_to_launcher(void) { strcpy(s_left, "return"); longjmp(s_end, 1); }
bool sapp_handoff_available(void) { return true; }
esp_err_t sapp_handoff(const char *app, const char *arg)
{
    (void)arg;
    if (s_handoff_fails) {
        return ESP_FAIL;
    }
    snprintf(s_left, sizeof(s_left), "start %s", app);
    free(s_arg);                            /* the restart frees it */
    longjmp(s_end, 1);
}
static bool (*s_gate)(char *, size_t, bool);
void console_set_remote_gate(bool (*fn)(char *, size_t, bool)) { s_gate = fn; }

/* ---------------------------------------------------------------- the app and its clients */

static sapp_remote_leave_t s_ans;           /* the app's answer now */
static const char *s_text = "Room Sentry is armed. Disarm it on the Tab5 first.";
static int s_asked, s_flip_after;           /* refuse from this many more questions on (0: never) */
static bool s_busy_now, s_arm_in_busy;
static bool s_blocked;                      /* arming: after a last question with yes */
static int s_lasts;
static sapp_remote_leave_t app_refuse(char *text, size_t cap, bool last)
{
    s_lasts += last;
    CHECK(!s_held && cap == 161);           /* not under sapp_remote's lock */
    s_asked++;
    if (s_flip_after && s_asked > s_flip_after) {
        s_ans = SAPP_REMOTE_REFUSED;
    }
    if (s_ans == SAPP_REMOTE_REFUSED) {
        snprintf(text, cap, "%s", s_text);
    }
    s_blocked = last && s_ans == SAPP_REMOTE_MAY_LEAVE;
    return s_ans;
}
static bool app_busy(char *text, size_t cap)
{
    if (s_arm_in_busy) {
        s_ans = SAPP_REMOTE_REFUSED;
    }
    snprintf(text, cap, "A clip is being written.");
    return s_busy_now;
}
/* While the answer is on its way, before the app looks again: what happens meanwhile. */
static bool s_arm_meanwhile, s_never_confirmed;
static int s_waits;
static uint16_t s_w_here, s_w_peer;
bool lw_wait(uint16_t here, uint16_t peer)
{
    s_waits++;
    s_w_here = here;
    s_w_peer = peer;
    if (s_arm_meanwhile) {
        s_ans = SAPP_REMOTE_REFUSED;
    }
    return !s_never_confirmed;
}
void vTaskDelay(TickType_t t) { (void)t; CHECK(!"no fixed time in the way out"); }

static char s_token[SN_TOKEN_LEN + 1];
static httpd_req_t r;
static int ask_m(int method, const char *uri, const char *body)
{
    r = (httpd_req_t){.method = method, .uri = uri, .body = body, .content_len = body ? strlen(body) : 0, .token = s_token};
    s_pieces = 0;
    s_handler_fn(&r);
    CHECK(!s_held);
    return atoi(r.status);
}
static int ask(const char *uri, const char *body) { return ask_m(HTTP_POST, uri, body); }
/* Run the task that a request started, if any. */
static const char *run(void)
{
    s_left[0] = 0;
    void (*fn)(void *) = s_task;
    if (fn && !setjmp(s_end)) {
        fn(s_arg);
    }
    s_task = NULL;
    s_us += 1000000;
    return s_left;
}
static bool confirm_in_answer(void) { return strstr(r.answer, "confirm") != NULL; }
static bool sentence(const char *t)
{
    char want[300];
    snprintf(want, sizeof(want), "{\"error\":\"%s\"}", t);
    return !strcmp(r.answer, want);
}

#define RET "/api/v1/return"
#define START "/api/v1/apps/start"

static void restart_app(void)
{
    s_leaving = false;                      /* a new run of the app */
    s_ans = SAPP_REMOTE_MAY_LEAVE;
    s_busy_now = s_arm_in_busy = s_arm_meanwhile = s_no_task = s_handoff_fails = false;
    s_asked = s_flip_after = s_lasts = 0;
    s_blocked = false;
    sapp_remote_set_busy(NULL);
    sapp_remote_set_refuse(app_refuse, true);
}

/* Every body a client could send, to both ways out: refused with the sentence and nothing else, and nothing starts. */
static void all_refused(const char *text)
{
    static const char *const ret[] = {NULL, "{}", "{\"confirm\":true}", "{\"confirm\":true,\"force\":true}", "junk"};
    static const char *const start[] = {"{\"name\":\"files\"}", "{\"name\":\"files\",\"confirm\":true}", "{\"name\":\"sentinel-x\",\"confirm\":true}"};
    for (int twice = 0; twice < 2; twice++) {
        for (size_t i = 0; i < sizeof(ret) / sizeof(ret[0]); i++) {
            CHECK(ask(RET, ret[i]) == 409 && sentence(text) && !confirm_in_answer() && !s_task && !s_leaving);
        }
        for (size_t i = 0; i < sizeof(start) / sizeof(start[0]); i++) {
            CHECK(ask(START, start[i]) == 409 && sentence(text) && !confirm_in_answer() && !s_task && !s_leaving);
        }
    }
}

static esp_err_t app_page(httpd_req_t *req, const char *path) { (void)path; return send_json(req, "200 OK", "{}"); }

int main(void)
{
    static sn_remote_t rec;
    strcpy(rec.cert, "cert");
    strcpy(rec.pkey, "key");
    strcpy(rec.pw, "p1$20000$00112233445566778899aabbccddeeff$0000000000000000000000000000000000000000000000000000000000000000");
    memset(rec.key, 7, sizeof(rec.key));
    CHECK(sn_remote_encode(&rec, s_shared + SN_REMOTE_AT, SN_REMOTE_SIZE) > 0);
    sn_token_make(rec.key, (const uint8_t *)"12345678", (uint32_t)time(NULL) + 3600, s_token);
    CHECK(sapp_remote_start() == ESP_OK && s_handler_fn);
    connection();

    /* No callback, or v0.37.0's alone: as before. */
    CHECK(ask(RET, NULL) == 202 && !strcmp(run(), "return"));
    s_leaving = false;
    sapp_remote_set_busy(app_busy);
    CHECK(ask(RET, "{}") == 202 && !strcmp(run(), "return"));
    s_leaving = false;
    s_busy_now = true;
    CHECK(ask(RET, "{}") == 409 && !strcmp(r.answer, "{\"error\":\"A clip is being written.\",\"confirm\":true}") && !s_leaving);
    CHECK(ask(RET, "{\"confirm\":true}") == 202 && !strcmp(run(), "return"));
    s_leaving = false;
    CHECK(ask(START, "{\"name\":\"files\",\"confirm\":true}") == 202 && !strcmp(run(), "start files"));

    /* Not refused: leaves; the app is asked at the request and once more before it leaves. */
    restart_app();
    CHECK(ask(RET, NULL) == 202 && s_asked == 1 && !s_lasts && !s_blocked);
    CHECK(!strcmp(run(), "return") && s_asked == 2 && s_lasts == 1 && s_blocked);
    restart_app();
    CHECK(ask(START, "{\"name\":\"files\"}") == 202 && !strcmp(run(), "start files") && s_asked == 2);
    CHECK(ask(RET, NULL) == 409 && sentence("The app is already leaving.") && s_asked == 2);

    /* The answer to either goes out in one piece that does not wait for the client (issue 209), with the headers of every other answer;
     * the app leaves only after waiting for it on the connection it went out on, confirmed or not, and also when it could not be sent. */
    restart_app();
    s_waits = 0;
    CHECK(!nodelay() && ask(RET, NULL) == 202 && !strcmp(r.answer, "{}") && s_pieces == 1 && !nodelay() && !s_waits);
    CHECK(strstr(s_raw, "\r\nContent-Type: application/json\r\n") && strstr(s_raw, "\r\nCache-Control: no-store\r\n") &&
          strstr(s_raw, "\r\nX-Frame-Options: DENY\r\n") && strstr(s_raw, "\r\nX-Content-Type-Options: nosniff\r\n") &&
          strstr(s_raw, "\r\nReferrer-Policy: no-referrer\r\n") && strstr(s_raw, "\r\nContent-Security-Policy: default-src 'self'; "));
    CHECK(!strcmp(run(), "return") && s_waits == 1 && s_w_here == port(s_fd) && s_w_peer == port(s_client) && s_w_here && s_w_peer);
    restart_app();
    s_never_confirmed = true;
    CHECK(ask(START, "{\"name\":\"files\"}") == 202 && !strcmp(r.answer, "{\"starting\":\"files\"}") && s_pieces == 1 && !nodelay());
    CHECK(!strcmp(run(), "start files") && s_waits == 2);
    s_never_confirmed = false;
    restart_app();
    s_at_once = 100;                        /* TLS may take less than it is given */
    CHECK(ask(RET, NULL) == 202 && !strcmp(r.answer, "{}") && s_pieces > 1 && !strcmp(run(), "return"));
    s_at_once = 0;
    restart_app();
    s_send_fails = true;
    CHECK(ask(RET, NULL) == 0 && !nodelay() && !strcmp(run(), "return"));
    s_send_fails = false;

    /* Refused: no body gets past it, also while the app is busy. */
    restart_app();
    s_ans = SAPP_REMOTE_REFUSED;
    all_refused(s_text);
    sapp_remote_set_busy(app_busy);
    s_busy_now = true;
    all_refused(s_text);
    s_text = "";
    all_refused("The app does not allow this now.");
    s_text = "Room Sentry is armed. Disarm it on the Tab5 first.";
    /* A sentence of the longest size, all escaped, arrives whole. */
    static char longest[RA_TEXT_MAX + 1];
    memset(longest, '"', RA_TEXT_MAX);
    s_text = longest;
    char back[2 * RA_TEXT_MAX];
    CHECK(ask(RET, "{\"confirm\":true}") == 409 && jf_string(r.answer, strlen(r.answer), "error", back, sizeof(back)) && !strcmp(back, longest));
    s_text = "Room Sentry is armed. Disarm it on the Tab5 first.";

    /* The app cannot tell: refused when it said so, else its question comes. */
    s_ans = SAPP_REMOTE_UNKNOWN;
    all_refused("The app cannot tell now whether it may be left. Try again.");
    s_ans = (sapp_remote_leave_t)77;        /* an answer this version does not know */
    all_refused("The app cannot tell now whether it may be left. Try again.");
    sapp_remote_set_refuse(app_refuse, false);
    CHECK(ask(RET, NULL) == 409 && confirm_in_answer());
    s_busy_now = false;
    CHECK(ask(RET, NULL) == 202 && !strcmp(run(), "return"));

    /* Armed between the question and the yes. */
    restart_app();
    sapp_remote_set_busy(app_busy);
    s_busy_now = true;
    CHECK(ask(RET, "{}") == 409 && confirm_in_answer());
    s_ans = SAPP_REMOTE_REFUSED;
    CHECK(ask(RET, "{\"confirm\":true}") == 409 && sentence(s_text) && !s_task);
    CHECK(ask(START, "{\"name\":\"files\",\"confirm\":true}") == 409 && sentence(s_text) && !s_task);

    /* Armed after the 202, or while the app's other callback ran: it stays, and can be left later. */
    static const char *const way[][2] = {{RET, "{\"confirm\":true}"}, {START, "{\"name\":\"files\",\"confirm\":true}"}};
    for (int w = 0; w < 2; w++) {
        restart_app();
        s_arm_meanwhile = true;
        CHECK(ask(way[w][0], way[w][1]) == 202 && !strcmp(run(), "") && !s_leaving && s_lasts == 1 && !s_blocked);
        CHECK(ask(way[w][0], way[w][1]) == 409 && sentence(s_text));
        s_arm_meanwhile = false;
        s_ans = SAPP_REMOTE_MAY_LEAVE;
        CHECK(ask(way[w][0], way[w][1]) == 202 && run()[0]);
        restart_app();
        sapp_remote_set_busy(app_busy);
        s_arm_in_busy = true;
        CHECK(ask(way[w][0], w ? "{\"name\":\"files\"}" : NULL) == 202 && !strcmp(run(), "") && !s_leaving);
        restart_app();
        s_flip_after = 1;
        CHECK(ask(way[w][0], way[w][1]) == 202 && !strcmp(run(), "") && s_asked == 2);
    }
    /* A start that fails, and no memory for the task: not leaving any more. */
    restart_app();
    s_handoff_fails = true;
    CHECK(ask(START, "{\"name\":\"files\"}") == 202 && !strcmp(run(), "") && !s_leaving);
    CHECK(s_lasts == 1 && s_asked == 3 && !s_blocked);          /* told that it did not leave */
    s_no_task = true;
    CHECK(ask(START, "{\"name\":\"files\"}") == 202 && !s_leaving && ask(RET, NULL) == 202 && !s_leaving);

    /* Every other address, with every method: none starts a way out, nor stops the server, refused or not. The launcher's
     * restart, power, install and settings addresses do not exist while an app runs. */
    restart_app();
    sapp_remote_set_handler(app_page);
    static const char *const other[] = {
        "/", "/index.html", "/app.js", "/app.css", "/app/", "/app/x", "/api/v1/info", "/api/v1/login", "/api/v1/session", "/api/v1/status",
        "/api/v1/location", "/api/v1/alerts", "/api/v1/restart", "/api/v1/poweroff", "/api/v1/power", "/api/v1/apps", "/api/v1/apps/action",
        "/api/v1/upload", "/api/v1/settings", "/api/v1/job/cancel", "/api/v1/log", "/api/v1/events", "/api/v1/return/", "/api/v1/apps/start/",
        "/api/v1/apps/start?name=files", "/api/v1/return?confirm=true",
    };
    for (int refuse = 0; refuse < 2; refuse++) {
        s_ans = refuse ? SAPP_REMOTE_REFUSED : SAPP_REMOTE_MAY_LEAVE;
        for (size_t i = 0; i < sizeof(other) / sizeof(other[0]) - (refuse ? 0 : 2); i++) {
            for (int m = 0; m < 6; m++) {   /* DELETE, GET, HEAD, POST, PUT, OPTIONS */
                ask_m(m, other[i], "{\"name\":\"files\",\"confirm\":true}");
                CHECK(!s_task && !s_leaving && sapp_remote_running());
            }
        }
        for (int m = 0; m < 6; m++) {
            if (m != HTTP_POST) {
                CHECK(ask_m(m, RET, NULL) == 405 && ask_m(m, START, NULL) == 405 && !s_task);
            }
        }
    }
    CHECK(ask("/api/v1/restart", NULL) == 404 && ask("/api/v1/poweroff", NULL) == 404);

    /* The network console asks the same question, as the last one; a command that did not end the app gives it back. */
    char why[161] = "";
    CHECK(s_gate && s_gate(why, sizeof(why), true) && !strcmp(why, s_text) && !s_leaving && !s_blocked);
    s_ans = SAPP_REMOTE_MAY_LEAVE;
    CHECK(!s_gate(why, sizeof(why), true) && s_leaving && s_blocked);
    CHECK(ask(RET, NULL) == 409 && sentence("The app is already leaving.") && s_blocked);
    CHECK(s_gate(why, sizeof(why), true) && !strcmp(why, "The app is already leaving.") && s_blocked);
    CHECK(!s_gate(why, sizeof(why), false) && !s_leaving && !s_blocked);
    CHECK(ask(RET, NULL) == 202 && !strcmp(run(), "return"));
    s_leaving = false;
    sapp_remote_set_refuse(NULL, true);
    CHECK(!s_gate);
    sapp_remote_set_refuse(app_refuse, true);

    /* Not signed in: not even the sentence. */
    s_ans = SAPP_REMOTE_REFUSED;
    s_token[5] ^= 1;
    s_asked = 0;
    CHECK(ask(RET, NULL) == 401 && ask(START, "{\"name\":\"files\"}") == 401 && s_asked == 0 && !strstr(r.answer, "armed"));
    return DONE();
}
