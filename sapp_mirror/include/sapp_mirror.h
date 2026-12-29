/*
 * Screen mirror: the app's screen in a browser, with touch and keys from the browser.
 *
 * An HTTPS page (default port 8443) behind the app password (HTTP Basic, like the other
 * Sentinel web pages), with this Tab5's self-signed certificate (the one the app's other pages
 * use, from sapp_tls). The page asks for a frame; the Tab5 copies the frame the
 * panel shows, answers "no change" when it is the same as the page's last one, and otherwise
 * encodes it as JPEG with the P4's encoder. A click is a tap, a drag is a drag, the wheel
 * scrolls, and keys typed on the page reach the app as if typed on the A164 keyboard.
 *
 * Off by default. While someone watches, the Tab5 shows "Screen shared" in a corner.
 *
 * Settings: mirror (1 = on at start), mirror_port (8443), mirror_q (JPEG quality 20..95, 60).
 * Console: mirror [on | off | cert new | quality N | port N].
 *
 * The app's sdkconfig needs CONFIG_ESP_HTTPS_SERVER_ENABLE=y, CONFIG_HTTPD_MAX_REQ_HDR_LEN=1024
 * and (for ESP-IDF 6.x) CONFIG_MBEDTLS_X509_CREATE_C=y and CONFIG_MBEDTLS_X509_CRT_WRITE_C=y.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* After gfx_init() and net_start(): registers the console command "mirror" and starts the
 * mirror if the setting "mirror" is 1. */
void mirror_init(void);

/* Start or stop the mirror and remember it in the setting "mirror". Making the certificate the
 * first time takes about a second. Safe from the UI task or with gfx_lock held (since v0.21.0
 * a frame request waits at most 0.5 s for gfx_lock and answers 503 while the server stops);
 * the same holds for mirror_new_cert() and mirror_reload_cert(). */
esp_err_t mirror_set_on(bool on);
bool mirror_is_on(void);

/* Forget the certificate and make a new one (sapp_tls: the app's other HTTPS servers share it
 * and serve the new one once they restart). */
esp_err_t mirror_new_cert(void);
/* Restart the server if it runs, to serve the certificate the app has just made anew
 * (tls_cert_reset() elsewhere in the app). */
esp_err_t mirror_reload_cert(void);

typedef struct {
    bool on;
    bool watched;           /* a frame was asked for in the last 5 s */
    uint16_t port;
    uint32_t frames;        /* JPEG frames sent */
    uint32_t same;          /* requests answered "no change" */
    uint64_t bytes;         /* JPEG bytes sent */
    uint32_t last_bytes;    /* size of the last frame */
    uint32_t enc_ms;        /* time to copy and encode the last frame */
    uint32_t inputs;        /* taps, drags and keys taken */
    uint32_t refused;       /* requests with a wrong password */
    char error[64];         /* why the server is not running, "" if it is or is off */
} mirror_status_t;

void mirror_status(mirror_status_t *out);
/* "https://192.168.0.10:8443/", or "" without an address. */
void mirror_url(char *out, size_t cap);
/* SHA-256 of the certificate as "AB:CD:...", "" before there is one. */
void mirror_fingerprint(char out[96]);

/*
 * For an app's settings page: "Screen mirror" with an on/off switch, the address to open and
 * whether someone is watching; with show_fingerprint also the certificate's fingerprint (leave
 * it out where the page shows the same certificate already). Full width, as tall as its
 * content; text colour and font come from the parent. On the UI task or with gfx_lock() held.
 */
lv_obj_t *mirror_panel_create(lv_obj_t *parent, bool show_fingerprint);

#ifdef __cplusplus
}
#endif
