/*
 * Screen mirror (see sapp_mirror.h). One HTTPS server, one wildcard handler:
 *
 *   GET  /               the page (page.html)
 *   GET  /frame?h=HASH   the frame the panel shows, as JPEG in the panel's own (portrait)
 *                        orientation, with X-Hash (its hash) and X-Rot (the UI's rotation in
 *                        quarter turns; the page turns the picture upright). 204 when the
 *                        frame's hash is still HASH.
 *   POST /input          lines of "tap X Y MS", "drag X0 Y0 X1 Y1 MS" or "key USAGE MODS"
 *                        (mirror_core.h), in the UI's logical coordinates; keys typed quickly
 *                        come together. Needs the header
 *                        X-Requested-With: sentinel-mirror, which a page on another site
 *                        cannot send without the Tab5's consent (it gives none).
 *
 * Every request needs the app password (HTTP Basic). The server runs requests one at a time on
 * its own task, so the JPEG buffers belong to that task.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_cache.h"
#include "esp_http_server.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/jpeg_encode.h"
#include "lwip/sockets.h"
#include "lvgl.h"
#include "board.h"
#include "gfx.h"
#include "sapp.h"
#include "sapp_auth.h"
#include "sapp_console.h"
#include "sapp_net.h"
#include "sapp_settings.h"
#include "sapp_mirror.h"
#include "mirror_core.h"
#include "sapp_tls.h"

static const char *TAG = "mirror";

#define DEF_PORT 8443
#define DEF_QUALITY 60
/* The server's internal control socket (UDP on localhost). Every esp_http_server instance needs
 * its own; Sentinel Files' web file manager keeps the default, 32768. */
#define CTRL_PORT 32770
#define WATCH_US (5 * 1000000LL)
#define FB_BYTES ((size_t)BOARD_LCD_W * BOARD_LCD_H * 2)
#define OUT_CAP (FB_BYTES / 2)  /* a JPEG of a screen is far smaller; noise at quality 95 fits */
#define REALM "Basic realm=\"Sentinel screen\", charset=\"UTF-8\""
#define CSP "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; " \
            "img-src 'self' blob: data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"

extern const char page_start[] asm("_binary_page_html_start");
extern const char page_end[] asm("_binary_page_html_end");

static SemaphoreHandle_t s_ctl;             /* start, stop, new certificate */
static SemaphoreHandle_t s_mtx;             /* the lockout and the counters */
static httpd_handle_t s_srv;
static mi_lockout_t s_lockout;
static mi_peers_t s_peers;                  /* gave the right password: not locked out */
/* Set while the server stops: a frame request then answers 503 at once instead of waiting
 * for gfx_lock, which the stopping task may hold (httpd_ssl_stop waits for the handler). */
static volatile bool s_stopping;
static mirror_status_t s_st;
static volatile int64_t s_last_frame_us;
static lv_obj_t *s_badge;                   /* "Screen shared", on LVGL's system layer */

/* The JPEG encoder and its buffers: made at the first frame, freed when the server stops. */
static jpeg_encoder_handle_t s_enc;
static uint8_t *s_in, *s_out;
static size_t s_in_cap, s_out_cap;

static int quality(void)
{
    int q = cfg_get_int("mirror_q", DEF_QUALITY);
    return q < 20 ? 20 : q > 95 ? 95 : q;
}

static uint16_t port(void)
{
    int p = cfg_get_int("mirror_port", DEF_PORT);
    return (uint16_t)(p > 0 && p < 65536 ? p : DEF_PORT);
}

/* ---- replies ---- */

static void common_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
}

static esp_err_t fail(httpd_req_t *req, const char *status, const char *msg)
{
    if (req->content_len > 0) {
        httpd_resp_set_hdr(req, "Connection", "close");    /* the body may not have been read */
    }
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    common_headers(req);
    return httpd_resp_sendstr(req, msg);
}

/* ---- login ---- */

/* The peer's address as 16 bytes (IPv4 in the first 4); all zero when unknown. */
static void peer_addr(httpd_req_t *req, uint8_t out[16])
{
    memset(out, 0, 16);
    struct sockaddr_storage a;
    socklen_t len = sizeof(a);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &len) != 0) {
        return;
    }
    if (a.ss_family == AF_INET) {
        memcpy(out, &((struct sockaddr_in *)&a)->sin_addr, 4);
#if LWIP_IPV6
    } else if (a.ss_family == AF_INET6) {
        memcpy(out, &((struct sockaddr_in6 *)&a)->sin6_addr, 16);
#endif
    }
}

/* True when the request carries the app password; otherwise the reply has been sent. The
 * lockouts (the mirror's and the device-wide one in sapp_auth) refuse only peers that have
 * not given the right password yet, so wrong guesses from elsewhere cannot cut off a viewer. */
static bool authorize(httpd_req_t *req)
{
    uint8_t peer[16];
    peer_addr(req, peer);
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool trusted = mi_peers_has(&s_peers, peer);
    bool blocked = !trusted && mi_lockout_blocked(&s_lockout, now);
    int retry = mi_lockout_retry_s(&s_lockout, now);
    xSemaphoreGive(s_mtx);
    int dev = trusted ? 0 : sapp_auth_lockout_s();
    if (dev > 0) {
        blocked = true;
        retry = dev > retry ? dev : retry;
    }
    if (blocked) {
        static char r[12];
        snprintf(r, sizeof(r), "%d", retry);
        httpd_resp_set_hdr(req, "Retry-After", r);
        fail(req, "429 Too Many Requests", "too many wrong passwords, try again in a minute");
        return false;
    }
    char hdr[256];
    esp_err_t e = httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr));
    if (e == ESP_ERR_NOT_FOUND) {       /* a browser's first request: no credentials, no strike */
        httpd_resp_set_hdr(req, "WWW-Authenticate", REALM);
        fail(req, "401 Unauthorized", "the app password is needed (any user name)");
        return false;
    }
    char pass[96];
    bool good = e == ESP_OK && mi_basic_password(hdr, pass, sizeof(pass)) && sapp_auth_check(pass);
    memset(pass, 0, sizeof(pass));
    memset(hdr, 0, sizeof(hdr));
    if (!good) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        mi_peers_drop(&s_peers, peer);
        bool now_blocked = mi_lockout_fail(&s_lockout, esp_timer_get_time());
        s_st.refused++;
        xSemaphoreGive(s_mtx);
        sapp_auth_fail("mirror");
        if (now_blocked) {
            ESP_LOGW(TAG, "five wrong passwords in a minute: logins blocked for a minute");
        }
        vTaskDelay(pdMS_TO_TICKS(MI_LOGIN_DELAY_MS));
        httpd_resp_set_hdr(req, "WWW-Authenticate", REALM);
        fail(req, "401 Unauthorized", "wrong password");
        return false;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (!trusted) {
        mi_lockout_ok(&s_lockout);      /* only a new viewer clears the strikes, not each frame */
    }
    mi_peers_add(&s_peers, peer, esp_timer_get_time());
    xSemaphoreGive(s_mtx);
    if (!trusted) {
        sapp_auth_ok();
    }
    return true;
}

/* ---- the page ---- */

static esp_err_t h_page(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    common_headers(req);
    httpd_resp_set_hdr(req, "Content-Security-Policy", CSP);
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    return httpd_resp_send(req, page_start, page_end - page_start);
}

/* ---- frames ---- */

static void encoder_free(void)
{
    if (s_enc) {
        jpeg_del_encoder_engine(s_enc);
        s_enc = NULL;
    }
    free(s_in);
    free(s_out);
    s_in = s_out = NULL;
    s_in_cap = s_out_cap = 0;
}

static esp_err_t encoder_ready(void)
{
    if (!s_enc) {
        jpeg_encode_engine_cfg_t ec = {.intr_priority = 0, .timeout_ms = 1000};
        esp_err_t e = jpeg_new_encoder_engine(&ec, &s_enc);
        if (e != ESP_OK) {
            s_enc = NULL;
            return e;
        }
    }
    if (!s_in) {
        jpeg_encode_memory_alloc_cfg_t mc = {.buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER};
        s_in = jpeg_alloc_encoder_mem(FB_BYTES, &mc, &s_in_cap);
    }
    if (!s_out) {
        jpeg_encode_memory_alloc_cfg_t mc = {.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER};
        s_out = jpeg_alloc_encoder_mem(OUT_CAP, &mc, &s_out_cap);
    }
    return s_in && s_out ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t h_frame(httpd_req_t *req)
{
    static char hash_hdr[12], rot_hdr[4];   /* header values must outlive the send */
    uint32_t have = 0;
    char q[40], v[12];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "h", v, sizeof(v)) == ESP_OK) {
        have = (uint32_t)strtoul(v, NULL, 16);
    }
    s_last_frame_us = esp_timer_get_time();
    if (!gfx_ready() || !board_framebuffer()) {
        return fail(req, "503 Service Unavailable", "no display");
    }
    esp_err_t e = encoder_ready();
    if (e != ESP_OK) {
        encoder_free();
        ESP_LOGW(TAG, "JPEG encoder: %s", esp_err_to_name(e));
        return fail(req, "503 Service Unavailable", "no memory for the picture");
    }
    int64_t t0 = esp_timer_get_time();
    /* Read the front buffer while the UI task is parked: the buffers swap on every refresh. The
     * accelerator writes them behind the cache's back, hence the invalidate. Never wait for
     * the lock without a limit: a task that stops the server while it holds the lock (an LVGL
     * event callback) waits for this handler to finish. */
    if (s_stopping || !gfx_lock_timeout(500)) {
        return fail(req, "503 Service Unavailable", "busy, trying again");
    }
    board_framebuffer_invalidate_front();
    const uint16_t *fb = board_framebuffer();
    uint32_t h = mi_hash((const uint32_t *)fb, FB_BYTES / 4);
    bool same = h == have;
    if (!same) {
        memcpy(s_in, fb, FB_BYTES);
    }
    int rot = gfx_rotation() & 3;
    gfx_unlock();

    snprintf(hash_hdr, sizeof(hash_hdr), "%08" PRIx32, h);
    snprintf(rot_hdr, sizeof(rot_hdr), "%d", rot);
    common_headers(req);
    httpd_resp_set_hdr(req, "X-Hash", hash_hdr);
    httpd_resp_set_hdr(req, "X-Rot", rot_hdr);
    httpd_resp_set_hdr(req, "Cross-Origin-Resource-Policy", "same-origin");
    const sapp_info_t *app = sapp_info();
    if (app && app->name) {
        httpd_resp_set_hdr(req, "X-App", app->name);
    }
    if (same) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        s_st.same++;
        xSemaphoreGive(s_mtx);
        httpd_resp_set_status(req, "204 No Content");
        return httpd_resp_send(req, NULL, 0);
    }
    esp_cache_msync(s_in, FB_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    jpeg_encode_cfg_t cfg = {
        .height = BOARD_LCD_H,
        .width = BOARD_LCD_W,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = (uint32_t)quality(),
    };
    uint32_t len = 0;
    e = jpeg_encoder_process(s_enc, &cfg, s_in, (uint32_t)FB_BYTES, s_out, (uint32_t)s_out_cap, &len);
    uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "JPEG encode: %s", esp_err_to_name(e));
        return fail(req, "500 Internal Server Error", "the picture could not be encoded");
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_st.frames++;
    s_st.bytes += len;
    s_st.last_bytes = len;
    s_st.enc_ms = ms;
    xSemaphoreGive(s_mtx);
    httpd_resp_set_type(req, "image/jpeg");
    return httpd_resp_send(req, (const char *)s_out, (ssize_t)len);
}

/* ---- input ---- */

static esp_err_t h_input(httpd_req_t *req)
{
    char xr[24];
    if (httpd_req_get_hdr_value_str(req, "X-Requested-With", xr, sizeof(xr)) != ESP_OK ||
        strcmp(xr, "sentinel-mirror")) {
        return fail(req, "403 Forbidden", "input only from the mirror page");
    }
    if (req->content_len == 0 || req->content_len > MI_BODY_MAX) {
        return fail(req, "400 Bad Request", "bad input");
    }
    char body[MI_BODY_MAX + 1];
    size_t got = 0;
    int waits = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, body + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++waits < 3) {
            continue;
        }
        if (r <= 0) {
            return ESP_FAIL;            /* closes the connection */
        }
        got += (size_t)r;
    }
    body[got] = 0;
    if (strlen(body) != got || !gfx_ready()) {
        return fail(req, "400 Bad Request", "bad input");
    }
    int rot = gfx_rotation();
    int w = rot & 1 ? GFX_W : GFX_H, h = rot & 1 ? GFX_H : GFX_W;
    mi_input_t in[MI_BATCH_MAX];
    int n = mi_parse_body(body, w, h, in, MI_BATCH_MAX);
    if (n < 1) {
        return fail(req, "400 Bad Request", "bad input");
    }
    for (int i = 0; i < n; i++) {
        switch (in[i].kind) {
        case MI_TAP: {
            gfx_finger_t f = {in[i].x0, in[i].y0, in[i].x0, in[i].y0, 0};
            gfx_inject_play(&f, 1, in[i].ms, 0, false);
            break;
        }
        case MI_DRAG:
            gfx_inject_start(in[i].x0, in[i].y0, in[i].x1, in[i].y1, in[i].ms);
            break;
        case MI_KEY:
            gfx_kbd_remote_key(in[i].usage, in[i].mods);
            break;
        default:
            break;
        }
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_st.inputs += (uint32_t)n;
    xSemaphoreGive(s_mtx);
    common_headers(req);
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

/* ---- dispatch ---- */

static bool path_is(const char *uri, const char *path)
{
    size_t n = strcspn(uri, "?");
    return n == strlen(path) && !strncmp(uri, path, n);
}

static esp_err_t h_any(httpd_req_t *req)
{
    if (!authorize(req)) {
        return ESP_OK;
    }
    if (req->method == HTTP_GET && path_is(req->uri, "/")) {
        return h_page(req);
    }
    if (req->method == HTTP_GET && path_is(req->uri, "/frame")) {
        return h_frame(req);
    }
    if (req->method == HTTP_POST && path_is(req->uri, "/input")) {
        return h_input(req);
    }
    if (req->method == HTTP_GET || req->method == HTTP_POST) {
        return fail(req, "404 Not Found", "not found");
    }
    return fail(req, "405 Method Not Allowed", "method not allowed");
}

/* ---- the badge on the Tab5 ---- */

static bool watched(void)
{
    int64_t t = s_last_frame_us;
    return s_srv && t && esp_timer_get_time() - t < WATCH_US;
}

/* On the UI task, every second. */
static void badge_tick(lv_timer_t *t)
{
    (void)t;
    bool show = watched();
    if (show && !s_badge) {
        s_badge = lv_label_create(lv_layer_sys());
        lv_label_set_text(s_badge, LV_SYMBOL_EYE_OPEN "  Screen shared");
#if LV_FONT_MONTSERRAT_16
        lv_obj_set_style_text_font(s_badge, &lv_font_montserrat_16, 0);
#endif
        lv_obj_set_style_text_color(s_badge, lv_color_white(), 0);
        lv_obj_set_style_bg_color(s_badge, lv_color_hex(0xB3261E), 0);
        lv_obj_set_style_bg_opa(s_badge, LV_OPA_90, 0);
        lv_obj_set_style_radius(s_badge, 6, 0);
        lv_obj_set_style_pad_hor(s_badge, 10, 0);
        lv_obj_set_style_pad_ver(s_badge, 5, 0);
        lv_obj_remove_flag(s_badge, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(s_badge, LV_ALIGN_BOTTOM_RIGHT, -10, -10);
    } else if (!show && s_badge) {
        lv_obj_delete(s_badge);
        s_badge = NULL;
    }
}

/* ---- start and stop ---- */

static void ensure_sems(void)
{
    if (!s_ctl) {
        s_ctl = xSemaphoreCreateMutex();
        s_mtx = xSemaphoreCreateMutex();
        mi_lockout_init(&s_lockout);
    }
}

static esp_err_t start_locked(void)
{
    const char *cert = NULL, *key = NULL;
    size_t cl = 0, kl = 0;
    s_st.error[0] = 0;
    esp_err_t e = tls_cert_get(&cert, &cl, &key, &kl);
    if (e != ESP_OK) {
        snprintf(s_st.error, sizeof(s_st.error), "no certificate: %s", esp_err_to_name(e));
        return e;
    }
    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.httpd.uri_match_fn = httpd_uri_match_wildcard;
    cfg.httpd.max_uri_handlers = 1;
    cfg.httpd.max_open_sockets = 3;         /* each TLS connection takes about 40 KB */
    cfg.httpd.lru_purge_enable = true;      /* a browser opens more: the oldest goes */
    cfg.httpd.max_resp_headers = 10;
    cfg.httpd.stack_size = 12288;
    cfg.httpd.recv_wait_timeout = 10;
    cfg.httpd.send_wait_timeout = 10;
    cfg.httpd.ctrl_port = CTRL_PORT;
    cfg.servercert = (const uint8_t *)cert;
    cfg.servercert_len = cl;
    cfg.prvtkey_pem = (const uint8_t *)key;
    cfg.prvtkey_len = kl;
    cfg.port_secure = port();
    e = httpd_ssl_start(&s_srv, &cfg);
    if (e != ESP_OK) {
        s_srv = NULL;
        snprintf(s_st.error, sizeof(s_st.error), "server did not start: %s", esp_err_to_name(e));
        ESP_LOGE(TAG, "%s", s_st.error);
        return e;
    }
    const httpd_uri_t uri = {.uri = "/*", .method = HTTP_ANY, .handler = h_any};
    e = httpd_register_uri_handler(s_srv, &uri);
    if (e != ESP_OK) {
        httpd_ssl_stop(s_srv);
        s_srv = NULL;
        snprintf(s_st.error, sizeof(s_st.error), "handler: %s", esp_err_to_name(e));
        return e;
    }
    ESP_LOGI(TAG, "screen mirror on, port %u", (unsigned)cfg.port_secure);
    return ESP_OK;
}

static void stop_locked(void)
{
    if (s_srv) {
        s_stopping = true;                  /* a frame handler stops waiting for gfx_lock */
        httpd_ssl_stop(s_srv);              /* the server task is gone after this */
        s_srv = NULL;
        s_stopping = false;
        ESP_LOGI(TAG, "screen mirror off");
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    mi_peers_clear(&s_peers);
    xSemaphoreGive(s_mtx);
    encoder_free();
    s_last_frame_us = 0;
}

esp_err_t mirror_set_on(bool on)
{
    ensure_sems();
    cfg_set_int("mirror", on ? 1 : 0);
    xSemaphoreTake(s_ctl, portMAX_DELAY);
    esp_err_t e = ESP_OK;
    if (on && !s_srv) {
        e = start_locked();
    } else if (!on) {
        stop_locked();
        s_st.error[0] = 0;
    }
    xSemaphoreGive(s_ctl);
    return e;
}

bool mirror_is_on(void)
{
    return s_srv != NULL;
}

static esp_err_t restart(bool new_cert)
{
    ensure_sems();
    xSemaphoreTake(s_ctl, portMAX_DELAY);
    bool was_on = s_srv != NULL;
    stop_locked();                          /* the server holds pointers into the PEM texts */
    if (new_cert) {
        tls_cert_reset();
    }
    esp_err_t e = ESP_OK;
    if (was_on) {
        e = start_locked();
    } else if (new_cert) {
        const char *c, *k;
        size_t cl, kl;
        e = tls_cert_get(&c, &cl, &k, &kl);   /* make it now: the fingerprint is then known */
    }
    xSemaphoreGive(s_ctl);
    return e;
}

esp_err_t mirror_new_cert(void)
{
    return restart(true);
}

esp_err_t mirror_reload_cert(void)
{
    return restart(false);
}

void mirror_status(mirror_status_t *out)
{
    ensure_sems();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_mtx);
    out->on = s_srv != NULL;
    out->watched = watched();
    out->port = port();
}

void mirror_url(char *out, size_t cap)
{
    char ip[16];
    net_ip(ip);
    if (!cap) {
        return;
    }
    out[0] = 0;
    if (!ip[0]) {
        return;
    }
    uint16_t p = port();
    if (p == 443) {
        snprintf(out, cap, "https://%s/", ip);
    } else {
        snprintf(out, cap, "https://%s:%u/", ip, (unsigned)p);
    }
}

void mirror_fingerprint(char out[96])
{
    tls_cert_fingerprint(out);
}

/* ---- console ---- */

static void print_status(void)
{
    mirror_status_t st;
    mirror_status(&st);
    char url[48], fp[96];
    mirror_url(url, sizeof(url));
    mirror_fingerprint(fp);
    if (fp[0]) {
        console_line("fingerprint %s", fp);
    }
    console_ok("mirror %s port %u url %s watched %d frames %" PRIu32 " same %" PRIu32 " bytes %" PRIu64
               " last %" PRIu32 " enc_ms %" PRIu32 " inputs %" PRIu32 " refused %" PRIu32 " quality %d%s%s",
               st.on ? "on" : "off", (unsigned)st.port, st.on && url[0] ? url : "-", st.watched, st.frames,
               st.same, st.bytes, st.last_bytes, st.enc_ms, st.inputs, st.refused, quality(),
               st.error[0] ? " error " : "", st.error);
}

static void cmd_mirror(int argc, char **argv)
{
    esp_err_t e = ESP_OK;
    if (argc == 2 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "off"))) {
        e = mirror_set_on(!strcmp(argv[1], "on"));
    } else if (argc == 3 && !strcmp(argv[1], "cert") && !strcmp(argv[2], "new")) {
        e = mirror_new_cert();
    } else if (argc == 3 && !strcmp(argv[1], "quality")) {
        int q = atoi(argv[2]);
        if (q < 20 || q > 95) {
            console_err("quality is 20..95");
            return;
        }
        cfg_set_int("mirror_q", q);
    } else if (argc == 3 && !strcmp(argv[1], "port")) {
        int p = atoi(argv[2]);
        if (p < 1 || p > 65535) {
            console_err("port is 1..65535");
            return;
        }
        cfg_set_int("mirror_port", p);
        e = restart(false);
    } else if (argc != 1) {
        console_err("usage: mirror [on | off | cert new | quality N | port N]");
        return;
    }
    if (e != ESP_OK) {
        console_err("mirror: %s", s_st.error[0] ? s_st.error : esp_err_to_name(e));
        return;
    }
    print_status();
}

/* The app restarts or returns to the launcher right after this, on whatever task asked
 * (often the UI task, holding gfx_lock): no need to stop the server, only to make its frame
 * handler stop waiting for the lock. */
static void mirror_exit(void)
{
    s_stopping = true;
}

void mirror_init(void)
{
    ensure_sems();
    console_register("mirror", "mirror [on|off|cert new|quality N|port N]: this screen in a browser (HTTPS, app password)",
                     cmd_mirror);
    sapp_on_exit(mirror_exit);
    if (gfx_ready()) {
        gfx_lock();
        lv_timer_create(badge_tick, 1000, NULL);
        gfx_unlock();
    }
    if (cfg_get_int("mirror", 0)) {
        xSemaphoreTake(s_ctl, portMAX_DELAY);
        start_locked();
        xSemaphoreGive(s_ctl);
    }
}
