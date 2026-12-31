/*
 * Web control while an app runs (sentinel-bootloader docs/web-control.md). The launcher's web
 * control answers at https://<Tab5>/ while the launcher is on screen; an app that calls
 * sapp_remote_start() answers at the same address, with the same certificate, password and
 * sessions, so a browser keeps working across the switch:
 *
 *   GET  /api/v1/info            {"api": 1, "app": <project name>, "name", "wait_s"}; the name is the project name
 *                                 too when the app has set none (sapp_init(), sapp_set_info())
 *   POST /api/v1/login, /logout, GET /api/v1/session    as the launcher's
 *   GET  /api/v1/status          {"app": {"project", "name", "version", "uptime_s", "time",
 *                                 "pages", "location", "alert_seq"},
 *                                 "wifi": {"ip"}, "remote": {"sessions"}}
 *   POST /api/v1/return          back to Sentinel (sapp_return_to_launcher)
 *   POST /api/v1/apps/start      {"name": <project or shown name>}: another app, through the
 *                                 launcher (sapp_handoff). Return and start answer 409 while
 *                                 either is already under way, and {"error": <text>, "confirm": true}
 *                                 while the app says that it would interrupt something
 *                                 (sapp_remote_set_busy): sent again with "confirm": true they go on.
 *                                 409 and {"error": <text>} alone while the app refuses
 *                                 (sapp_remote_set_refuse): "confirm" changes nothing then
 *   POST /api/v1/location        {"lat", "lon", "acc_m", "time", "alt_m"?, "speed_mps"?,
 *                                 "course_deg"?}: the phone's position (time: Unix seconds of the
 *                                 fix). 204; 400 out of range; 404 unless the app turned it on
 *                                 (sapp_remote_location), which status shows as "location": true
 *   GET  /api/v1/alerts?after=n  {"run", "seq", "alerts": [{"seq", "time", "title", "text"}]}:
 *                                 the app's alerts newer than n (sapp_remote_notify), oldest
 *                                 first. "run" is new each start of the app: when it changes,
 *                                 start again from 0. status carries "alert_seq", the newest
 *   /app/...                     the app's own pages (sapp_remote_set_handler), signed in
 *
 * The launcher hands over its certificate, password record and session key while web control is
 * on (sn_remote.h); with web control off, sapp_remote_start() returns ESP_ERR_NOT_FOUND and
 * nothing listens. Sign-in lockout and sign-outs made here last until the app exits. While a
 * session is active (a signed-in request in the last 30 s) the screen says "Remote" at the top left, in the
 * 16 px above the header's buttons, over full-screen video too. It takes no taps; the app's settings page ends the
 * sessions with sapp_remote_panel(). Not shown while an app draws the panel itself (gfx_pause(true)): such an app
 * shows sapp_remote_active() its own way.
 *
 * Port 443 (control port 32771): no other server of the app may have either, or the second one does not start. Needs CONFIG_ESP_HTTPS_SERVER_ENABLE and
 * CONFIG_HTTPD_MAX_REQ_HDR_LEN=2048 (a browser's headers with the session cookie). The clock comes
 * over from the launcher across the restart; sign-in waits for it. Any task, except as
 * sapp_remote_stop() says.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_http_server.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start serving if the launcher's web control is on. ESP_ERR_NOT_FOUND when it is off (or the
 * app was not started by Sentinel), ESP_OK when it serves (or already did). Call after sapp_init() and
 * net_start(), before gfx_init(): it works without a screen, and the sign comes once there is one. */
esp_err_t sapp_remote_start(void);
/* Waits for the server to finish its requests, so not from an /app/ handler (it runs on the
 * server's task) or while holding gfx_lock (a handler may be waiting for it). A start while
 * another task is stopping it returns ESP_ERR_INVALID_STATE. */
void sapp_remote_stop(void);
bool sapp_remote_running(void);
/* A signed-in request came in the last 30 s. */
bool sapp_remote_active(void);
/* How many sessions did. */
int sapp_remote_sessions(void);
/* Every browser and phone has to sign in again: for the rest of this run (End sessions in the launcher's Settings
 * ends them for good). Any task. */
void sapp_remote_end_sessions(void);
/* For the app's settings page, under a "Web control" title: whether it is on and in use, and an End sessions button.
 * As wide as its parent. On the LVGL task or with gfx_lock held. */
lv_obj_t *sapp_remote_panel(lv_obj_t *parent);

/*
 * The app's own pages: requests whose path starts with /app/ reach `fn` once signed in (and, for
 * a browser's writes, with a valid CSRF token). `path` has no query. The answer is the
 * handler's; sapp_remote_headers() adds the security headers every answer should carry.
 */
typedef esp_err_t (*sapp_remote_handler_t)(httpd_req_t *req, const char *path);
void sapp_remote_set_handler(sapp_remote_handler_t fn);
void sapp_remote_headers(httpd_req_t *req);

/*
 * What a return or a start from a browser or the phone would interrupt right now: true and a short sentence in `text`
 * (cap 161 bytes with the NUL; UTF-8), "A series is running, 120 of 400 pictures.", or false for nothing. The client
 * shows it and asks. It is only a question: with a yes the app leaves as always, exit functions and all. Called on the
 * server's task for each such request, so it returns soon. Never gfx_lock() in it, only gfx_lock_timeout(); when that gives up,
 * return true (`text` may stay empty: a general sentence is sent), never false. Clients that cannot say yes, such as a page
 * opened from an older launcher, cannot leave while it returns true (docs/adopting-sapp-remote.md). Not for Return to
 * Sentinel on the screen, where the app asks itself. NULL: none. Any task. Since v0.37.0.
 */
typedef bool (*sapp_remote_busy_t)(char *text, size_t cap);
void sapp_remote_set_busy(sapp_remote_busy_t fn);

/*
 * Whether the app may be left from afar at all right now, for an app whose own screen does not let everyone leave (a PIN).
 * SAPP_REMOTE_REFUSED with a short sentence in `text` (cap 161 bytes with the NUL; UTF-8) that says why and what to do,
 * "Room Sentry is armed. Disarm it on the Tab5 first.": the client shows it as an error, and a yes does not get past it. It
 * comes before the question of sapp_remote_set_busy(). SAPP_REMOTE_UNKNOWN when the callback cannot tell (a lock's time ran
 * out): refused too with `refuse_unknown`, else as SAPP_REMOTE_MAY_LEAVE. An empty `text` gets a general sentence.
 *
 * Asked at every return and start, with a yes in it or without, and again with `last` true right before the app leaves: once the client has
 * the answer, usually within 0.2 s, at most 4 s later (up to v0.38.1: always about 0.6 s). If it refuses only then, the app stays, though
 * the client was told that it leaves.
 * With `last` and SAPP_REMOTE_MAY_LEAVE it leaves for good, so the app must stop in the same step, under the lock with which it
 * looked, whatever could change its answer (arming itself). An exit function is too late for that: others run first, and the
 * camera is stopped before all of them. Should the app not leave after all (no memory for the start), the next call has `last` false:
 * take it back then, also when the callback cannot get its lock, as that call may be the only one.
 * The network console (sapp_net.h, netcon_start) asks too, before launcher, restart, handoff and crash. Not asked: USB's console,
 * the screen, touches from sapp_mirror (they meet the app's own screen), and what the app's own /app/ pages do.
 *
 * Called on the server's, the console's and a short-lived task, so as for sapp_remote_set_busy(): soon back, never
 * gfx_lock(). Set it before sapp_remote_start(), when it can already answer. NULL: none. Any task. Since v0.38.0.
 */
typedef enum { SAPP_REMOTE_MAY_LEAVE = 0, SAPP_REMOTE_REFUSED = 1, SAPP_REMOTE_UNKNOWN = 2 } sapp_remote_leave_t;
typedef sapp_remote_leave_t (*sapp_remote_refuse_t)(char *text, size_t cap, bool last);
void sapp_remote_set_refuse(sapp_remote_refuse_t fn, bool refuse_unknown);

/*
 * The phone's position, from the companion app (it sends one every 5 to 10 s while status says
 * "location": true). Off until the app turns it on; turning it off drops the last fix. Any task.
 */
void sapp_remote_location(bool on);
typedef struct {
    double lat, lon;                /* degrees, WGS 84 */
    float acc_m;                    /* horizontal accuracy, meters */
    float alt_m, speed_mps, course_deg;     /* NAN when the phone did not send them */
    uint32_t time;                  /* Unix seconds of the fix, by the phone's clock */
    uint32_t age_ms;                /* since it arrived, by the Tab5's own uptime */
} sapp_fix_t;
/* The newest fix that arrived under 60 s ago; false when there is none (or location is off). */
bool sapp_remote_location_get(sapp_fix_t *fix);

/* An alert for the phone (GET /api/v1/alerts): title up to 48 bytes, text up to 200, cut at a
 * character; control characters become spaces. The newest 16 are kept, from before the server
 * starts too, in about 4 KB of PSRAM taken with the first one: with web control off, skip the call
 * (sapp_remote_running()). The text is not logged. Any task. */
void sapp_remote_notify(const char *title, const char *text);

#ifdef __cplusplus
}
#endif
