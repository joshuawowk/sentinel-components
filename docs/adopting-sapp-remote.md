# Web control in an app: a recipe

State on 2026-12-28, for v0.36.0, with what v0.37.0 and v0.38.0 added (from v0.36.0 on, not v0.35.0: there the "Remote" sign takes the Tab5 Keyboard and stops the video window). Pilots:
Sentinel TAK (location, alerts) and CCTV Monitor (alerts). What it is: README, "Web control while an app runs"; calls: `sapp_remote.h`.

## Steps

1. **CMake:** `sapp_remote` in `EXTRA_COMPONENT_DIRS` and in main's `PRIV_REQUIRES`.
2. **sdkconfig.defaults:**
   - `CONFIG_ESP_HTTPS_SERVER_ENABLE=y`
   - `CONFIG_HTTPD_MAX_REQ_HDR_LEN=2048`
   - `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`: TLS buffers in PSRAM, about 20 KB for each of up to 4 connections
   - `CONFIG_LWIP_MAX_SOCKETS`: what the app uses, plus 7 (ESP-IDF's default is 10)
3. **Start:** `sapp_remote_start()` once, after `sapp_init()` and `net_start()`, before `gfx_init()`. That gives status, Return to Sentinel
   and starting another app. It returns `ESP_ERR_NOT_FOUND` when web control is off in the launcher: not an error, show nothing. The
   setting cannot change while the app runs, so there is nothing to follow. An app with a start-up of its own that cannot call
   `sapp_init()` calls `sapp_set_info()` in its place (since v0.37.0), before `net_start()`, which takes the host name from it, and so
   before `sapp_remote_start()` too. Without it browser and phone show the project name, and the Tab5 is `sentinel-tab5.local`.
4. **Alerts:** `if (sapp_remote_running()) sapp_remote_notify(title, text);` where the app tells its user about something new, not for
   what it loads at start. Title up to 48 bytes, text up to 200. No secrets: a phone may show it on its lock screen.
5. **Location:** `sapp_remote_location(true)` only while the user has chosen the phone as the source; `false` forgets the last one.
   `sapp_remote_location_get()` drops one that came in over 60 s ago. Also check `time`, when the phone measured it, and read `acc_m` 0 as "not
   known". Never log it or print it (TAK: `components/tak_core/src/phone.c`).
6. **Settings page:** `sapp_remote_panel(parent)` under the title "Web control": whether it is on, and End sessions. It is the only way
   to end them inside the app.
7. **The "Remote" sign** comes by itself: 16 px high at the top left, above the header's buttons, takes no taps. A screen of the app's own keeps that
   place free (x 24 to 130, y 0 to 16). It is on `lv_layer_sys()`: leave that layer's children alone. An app that draws the panel itself
   under `gfx_pause(true)` (an emulator, say) never shows it: draw a sign of its own while `sapp_remote_active()`.
8. **Work that a return would interrupt** (a recording, a series, a transfer): `sapp_remote_set_busy(fn)` (since v0.37.0). `fn` writes one
   short sentence with what is running and how far it is, and returns true; false while nothing is. The web page shows it and
   asks before it returns or starts another app. Without a callback it leaves at once. The exit functions still have to save what they can: a
   yes comes at any moment.
   - **When:** only after a launcher with the v0.37.0 page is out. A page opened from an older launcher keeps that launcher's script when the
     Tab5 switches to the app. It shows the sentence as an error and has no way to say yes until it is reloaded.
   - **The phone:** the Android app v0.2.0 shows the sentence as an error and cannot say yes. While the app is busy, it can
     neither return nor start another app from there.
   - **In `fn`:** it runs on the web server's task and holds up every other request, so it returns soon. Never `gfx_lock()` there, only
     `gfx_lock_timeout()`. If that gives up, return true (leave the text empty, a general sentence is sent), never false: not knowing is a
     reason to ask.
   - **It is only a question.** Whoever is signed in can say yes. For a no, see the next step.
9. **An app that not everyone may leave** (its own screen asks for a PIN first): `sapp_remote_set_refuse(fn, refuse_unknown)` (since v0.38.0).
   Without it, web control's password is a way around the PIN.
   - `fn` returns `SAPP_REMOTE_REFUSED` and writes one sentence with why and what to do ("Room Sentry is armed. Disarm it on the Tab5
     first."), or `SAPP_REMOTE_MAY_LEAVE`. Use the same condition as the screen does, no wider and no narrower.
   - Every client, old ones too, shows the sentence as an error and has nothing to go on with. `"confirm": true` changes nothing. So
     there is no need to wait for a launcher or a phone app, as with `sapp_remote_set_busy()`. The two go together: the refusal comes first.
   - **Not sure is a no:** when `fn` cannot tell (`gfx_lock_timeout()` or a mutex gave up), it returns `SAPP_REMOTE_UNKNOWN`. With `refuse_unknown` true
     that refuses too. Better is an `fn` that needs no lock. The rules for `fn` in step 8 hold here as well.
   - **Set it before `sapp_remote_start()`**, and let it already answer then: from the stored setting while the app is still starting.
   - **It is asked again** right before the app leaves, with `last` true: once the client has the answer, usually within 0.2 s, at most 4 s later. If `fn` says `SAPP_REMOTE_MAY_LEAVE` then,
     it must also block, under the same lock, whatever could change that (arming by a button, a timer or MQTT). The app's first exit
     function is too late: until it runs, the app could be armed and leave all the same. Any later call with `last` false means that
     the app did not leave after all: allow it again. That call may come only once, so take the block back even when `fn` cannot get
     its lock and returns `SAPP_REMOTE_UNKNOWN`. Return on the screen needs the same step, with the same function.
   - **What it covers:** return, start of another app, and `launcher`, `restart`, `handoff` and `crash` on the network console. While an app
     runs, there is no other address that ends it: no restart, power-off, install or update, and none that stops web control.
   - **What it does not cover:** the console on USB; the rest of the network console, which can also change settings (`cfg`), so an
     app with a PIN does not call `netcon_start()`; `sapp_mirror`, whose touches meet the app's own screen and its PIN; and the
     app's own `/app/` pages and other remote inputs (MQTT), where the app checks by itself.
10. **Ports:** 443 and control port 32771 are taken: a second HTTPS server with either does not start (sapp_mirror has 8443 and 32770).
11. **Stopping** is not needed on the way out. `sapp_remote_stop()` waits for requests that may wait for `gfx_lock`: never call it
   while holding that, so not from an LVGL callback or an `/app/` handler. All `sapp_on_exit()` functions together must take under 20 s:
   Return on the screen and from the phone can come at once, and the second one waits no longer.
12. **Notes and README:** what the phone gets, where it goes, and that nothing listens with web control off.

## Memory

| | TAK | CCTV Monitor |
|---|---|---|
| App image | +76,048 bytes | +55,648 bytes |
| Internal RAM, web control off (static) | +686 bytes | +670 bytes |
| PSRAM, web control off | 0 | +55,564 bytes (its code runs from PSRAM) |
| Web control on | to be measured on a Tab5 | to be measured on a Tab5 |

From two builds each with ESP-IDF 6.1.1 (`idf.py size`), the app's own new code included. With web control on, expect the server
task's 10 KB stack and a few KB more in internal RAM, and up to about 90 KB of PSRAM for four connections; that is from reading the code. Measure it
with `info` on the console (`heap_internal`, `largest_dma`, `heap_psram`), off and on, with a session open and the app at its busiest.

**An app that has no Wi-Fi yet** and gets it only for web control pays for Wi-Fi always: `esp_hosted` starts its tasks in a constructor
before `app_main()`, about 35 KB of internal RAM, also while web control is off.

## What to test

- `tools/remote_client.py`: `check` (what must be refused without sign-in is), `tour` (there and back with one sign-in), `alerts`, `location`.
- With `sapp_remote_set_busy()`, while something runs that a return would interrupt: `remote_client.py ... return` and `... start NAME` end with exit
  code 3 and the app's sentence, and the app runs on; with `--yes` they go through. The same in the web page, loaded from this app: No, then Yes.
  The Android app v0.2.0 only shows the sentence.
- With `sapp_remote_set_refuse()`, while the app refuses: `return`, `return --yes`, `start NAME` and `start NAME --yes` end with exit code 1 and the app's
  sentence, and the app runs on. The web page and the Android app show the sentence and no question. Once it no longer refuses, all of them leave.
- Web control off: port 443 refuses the connection, and an alert in the app does no harm.
- With a session open: the Tab5 Keyboard still works in the app and its dialogs, a video window goes on, the sign shows, and End sessions in the settings signs everyone out.
- Return and start from the phone while the app has much to do but nothing to ask about, 5 times each; no crash record.

## Apps with a web server of their own

Files, PC Telemetry and KVM (HTTPS) and AI Meter (plain HTTP, port 80). Screen Streamer has none: it takes the steps above. Two servers cost two tasks and two sets of TLS buffers, and the user has two passwords. In
these apps the pages move under `/app/` with `sapp_remote_set_handler()`: signed in, on `sapp_remote`'s server, with
`sapp_remote_headers()` on every answer. Then the app's own server runs only while web control is off, or not at all.
Handlers run on the server's one task, so long transfers (Files) and live pictures (KVM) block status and Return: they need
their own server, or asynchronous handlers, before they can move. Their machine-to-machine calls (PC Telemetry's agent) stay where they are.
