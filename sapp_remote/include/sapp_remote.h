/*
 * Web control while an app runs (sentinel-bootloader docs/web-control.md). The launcher's web
 * control answers at https://<Tab5>/ while the launcher is on screen; an app that calls
 * sapp_remote_start() answers at the same address, with the same certificate, password and
 * sessions, so a browser keeps working across the switch:
 *
 *   GET  /api/v1/info            {"api": 1, "app": <project name>, "name", "wait_s"}
 *   POST /api/v1/login, /logout, GET /api/v1/session    as the launcher's
 *   GET  /api/v1/status          {"app": {"project", "name", "version", "uptime_s", "time"},
 *                                 "wifi": {"ip"}, "remote": {"sessions"}}
 *   POST /api/v1/return          back to Sentinel (sapp_return_to_launcher)
 *   POST /api/v1/apps/start      {"name": <project or shown name>}: another app, through the
 *                                 launcher (sapp_handoff). Return and start answer 409 while
 *                                 either is already under way.
 *   /app/...                     the app's own pages (sapp_remote_set_handler), signed in
 *
 * The launcher hands over its certificate, password record and session key while web control is
 * on (sn_remote.h); with web control off, sapp_remote_start() returns ESP_ERR_NOT_FOUND and
 * nothing listens. Sign-in lockout and sign-outs made here last until the app exits. While a
 * session is active (a signed-in request in the last 30 s) the top-right corner of the screen
 * says "Remote"; a tap there ends every session for the rest of this run (End sessions in the
 * launcher's Settings ends them for good).
 *
 * Port 443 (control port 32771). Needs CONFIG_ESP_HTTPS_SERVER_ENABLE and
 * CONFIG_HTTPD_MAX_REQ_HDR_LEN=2048 (a browser's headers with the session cookie). The clock comes
 * over from the launcher across the restart; sign-in waits for it. Any task, except as
 * sapp_remote_stop() says.
 */
#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start serving if the launcher's web control is on. ESP_ERR_NOT_FOUND when it is off (or the
 * app was not started by Sentinel), ESP_OK when it serves (or already did). Call after
 * sapp_init(); it answers once the app's network is up. */
esp_err_t sapp_remote_start(void);
/* Waits for the server to finish its requests, so not from an /app/ handler (it runs on the
 * server's task) or while holding gfx_lock (a handler may be waiting for it). A start while
 * another task is stopping it returns ESP_ERR_INVALID_STATE. */
void sapp_remote_stop(void);
bool sapp_remote_running(void);
/* A signed-in request came in the last 30 s. */
bool sapp_remote_active(void);

/*
 * The app's own pages: requests whose path starts with /app/ reach `fn` once signed in (and, for
 * a browser's writes, with a valid CSRF token). `path` has no query. The answer is the
 * handler's; sapp_remote_headers() adds the security headers every answer should carry.
 */
typedef esp_err_t (*sapp_remote_handler_t)(httpd_req_t *req, const char *path);
void sapp_remote_set_handler(sapp_remote_handler_t fn);
void sapp_remote_headers(httpd_req_t *req);

#ifdef __cplusplus
}
#endif
