# Sentinel components

Shared ESP-IDF components for the Sentinel M5Stack Tab5 apps (apps started by the Sentinel
launcher, `sentinel-bootloader`). Each app repo consumes this as a **git submodule** and points
its `EXTRA_COMPONENT_DIRS` at it.

| Component | What |
|---|---|
| `tab5_board/` | Tab5 board support: IO expanders, panel, touch, keyboard, SD, battery, RTC |
| `sapp_core/` | App lifecycle, console, settings ([what the launcher shares](docs/shared-settings.md)), app password, random numbers for keys, crash log, SD-card settings import, app handoff |
| `sapp_gfx/` | LVGL on the Tab5 panel: touch and the Tab5 Keyboard (A164) as LVGL input, a video window that bypasses LVGL, screenshot and input-injection commands |
| `sapp_net/` | Wi-Fi through the ESP32-C6 (esp_hosted) and, as a second radio with failover, the C5; USB Ethernet (with every received frame and raw sending for diagnostic apps), extra interfaces, network console, mDNS |
| `sapp_netui/` | The shared Wi-Fi screen: scan with both radios, join, forget, and the Wi-Fi radio choice (Auto, C6, C5) per network |
| `sapp_usbhid/` | USB-C as a keyboard and mouse (TinyUSB), CDC console, mouse jiggler |
| `sapp_blehid/` | Bluetooth LE keyboard and mouse through the ESP32-C6, with passkey pairing |
| `sapp_tls/` | The Tab5's self-signed TLS certificate, shared by an app's HTTPS servers |
| `sapp_mirror/` | Screen mirror: the app's screen in a browser over HTTPS, with touch and keys from the browser |
| `sapp_remote/` | Web control while an app runs: the launcher's sign-in, page and API on the app's HTTPS server, and the app's own pages |
| `sapp_wg/` | WireGuard VPN client: one tunnel to a lab network, without Tailscale |
| `sapp_usbserial/` | USB serial adapters on USB-A (CDC-ACM, FTDI, CP210x, CH34x, an ESP chip's own USB port) |
| `sapp_thread/` | OpenThread host for the C5's `thread-rcp` image over USB serial or UART: start check, scans, join and form, tables, Network Diagnostic, ping ([README](sapp_thread/README.md)) |
| `sapp_espflash/` | Flashing ESP chips on USB-A: detect, write with MD5 check, erase, back up, from images on the SD card |
| `sapp_gecko/` | Updating Silicon Labs EFR32 USB sticks (Zigbee, Thread) through the Gecko Bootloader: `.gbl` check, menu, XMODEM-CRC; host tests only, not yet tried on a stick ([README](sapp_gecko/README.md)) |
| `sapp_radio/` | The link to the C5 radio service, Sentinel's own firmware on the ESP32-C5 |
| `sapp_rfdec/` | Decoders for 433/315 MHz on-off-keyed remotes (EV1527, PT2262, HT12E) and Oregon Scientific sensors, from the CC1101 module's pulse captures |
| `sapp_bitdec/` | Decoders for FSK/NRZ bitstream protocols (POCSAG paging) from the CC1101 module's packet captures, plus a shared Manchester helper for the TPMS decoders to come |
| `sapp_ethdec/` | Ethernet frame decoders (LLDP, CDP, STP, ARP, DHCP, IPv6 router advertisements, protocol mix), link statistics and PCAP/pcapng files, for the Ethernet tap and diagnostic apps |
| `tab5_audio/` | Speaker, headphone jack and the two microphones (ES8388 + ES7210 on one I2S port) |
| `tab5_camera/` | The built-in camera (SC202CS on MIPI-CSI through esp_video): newest-frame capture, grey pictures |
| `sapp_qrscan/` | Scan a QR code with the camera: preview and reader as one LVGL object that gives back text and overwrites everything after |
| `sapp_scan/` | Barcode and QR code reading (zxing-cpp's readers, Apache-2.0) behind a C API |
| `sapp_usbkbd/` | USB keyboards and barcode scanners on USB-A, as lines of text (scanner lines told from typing) |
| `tab5_imu/` | The BMI270 motion sensor: acceleration, rotation, temperature (Bosch's Sensor API, BSD-3-Clause) |
| `tc358743/` | HDMI-to-CSI bridge support (KVM) |
| `usb_host_uvc/` | Espressif's UVC driver, patched for bulk capture dongles (KVM) |
| `idf_fixes/esp_driver_sdmmc/` | ESP-IDF's SD/SDIO host driver with two fixes: a transfer ends only once its DMA has written the data, and on 6.x the C6's interrupt is not dropped after the card is unmounted (opt-in, [README](idf_fixes/esp_driver_sdmmc/README.md)) |
| `idf_fixes/nvs_page/` | NVS keeps a blob through a power cut: ESP-IDF's page code with one condition changed, in every app and the launcher without a line of their own ([README](idf_fixes/nvs_page/README.md)) |

`firmware/c5_radio/` is not a component: it is the C5 radio service itself, an ESP-IDF project
for the ESP32-C5 ([C5 radio service](#c5-radio-service)).
`firmware/c5_thread_rcp/` is the other C5 image: Espressif's stock OpenThread radio co-processor
([README](firmware/c5_thread_rcp/README.md)).

## Rules for apps

- **The Tab5 Keyboard (A164) works in every app** (Josh, 2026-12-03). sapp_gfx starts it with
  `gfx_init()`: typing into text fields, arrows / Tab / Enter / Esc navigation, on-screen
  keyboards hidden while it is attached (`gfx.h` has the details). An app does not read
  `board_kbd_get()` itself while LVGL runs; it marks each dialog's way out with
  `gfx_kbd_mark_escape()`. Check typing into the app's text fields on a device before a release.
  A page or tab switch that hides the focused control puts the focus on what the app last gave
  `gfx_kbd_focus()`, else on a control that reads keys, else on the page's Back, else on its top-left control
  in view. A text field gets it only when there is no such control, and Return to Sentinel, where another Enter would
  leave the app, only when it is alone. The same when the focus sat on Return to Sentinel (Esc in a field puts it
  there) and a tap switches the page within 0.6 s. A
  button that disables itself keeps the focus, and a rebuilt list keeps its place (`gfx.h`).
  A touch hides the focus ring, and the next Enter or Space only shows it again; pressed once more it acts (since
  v0.33.0). So a script that sends `tap` and then `kbd key 0x28` for a button sends the key twice, or Tab first; the
  same for its first key on a Tab5 with no keyboard, and after a minute without keys. Text fields take Enter at once. A field with a "Show password" control is marked with `gfx_kbd_mark_secret()`, so the
  console's `kbd` never prints it.
  A terminal that needs every key (Ctrl chords, Tab, Esc, function keys) registers its view with
  `gfx_kbd_set_raw()` and hands one key back as its way out, which then presses the control
  marked with `gfx_kbd_mark_escape()` as usual. A game that needs keys held together (two
  arrows and a button) calls `board_kbd_set_raw(true)` only while `gfx_pause(true)` holds and
  reads `board_kbd_get_key()`: every key's press and release by its place, which HID mode can't
  report (its release names no key).
- **Give a core to every task that computes for long or has a deadline, and keep it off the UI's core.** sapp_gfx's `ui`
  task runs on core 0 (since v0.34.0), so such a task goes on core 1: `xTaskCreatePinnedToCore(..., 1)`. A task made with
  `xTaskCreate()` is tied to the core on which it first uses floating point, for good, and these pile up on core 0:
  in one app the UI, the camera, the sound and a detector all sat there, the detector got no time at all and core 1
  was 98 % idle. The console's `tasks` shows each task's core; built with `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS=y`
  (not a default: it adds a counter to every task and work to every task switch) it also shows each task's share of
  one core over the last second.
- **Every app's way out is Return to Sentinel** (Josh, 2026-12-09; it replaces the Exit button of
  2026-12-08, and the label "Return to launcher" of v0.29.0). On the app's first screen the last
  (right-most) button of the `gfx_topbar()` actions row is `gfx_return_button(actions, NULL, NULL)`:
  a house icon and "Return to Sentinel", pressed by Esc, calling `sapp_return_to_launcher()`. An app
  that must ask or save first passes its own callback and calls `sapp_return_to_launcher()` when ready.
- **A full-screen view keeps its way out one tap or one Esc away** (Josh, 2026-12-13): the picture has no header,
  and `gfx_fullscreen_bar()` shows the standard header with Return to Sentinel for about 3 s on a tap or the first
  Esc; a second Esc leaves. See [Full-screen views](#full-screen-views).
- **Settings writes while the camera streams are safe with `tab5_camera`** (issue 83). ESP-IDF turns the flash cache off
  for every flash write and read, and the camera's frame interrupt used to stall on it for good: the watchdog reset the
  chip with no panic and no core dump (reset reason 7). A frame that ends during a flash operation is now handled right
  after it ([Camera](#camera)). An operation that keeps the next picture waiting for more than about 14 ms (a 4 KB erase
  takes 28 to 30) costs that picture, so batch the writes when every frame counts. This does not hold for a camera an app
  drives without `tab5_camera`.
- **On the way out the camera stops before the first settings write.** `sapp_return_to_launcher()`, `sapp_restart()` and
  `sapp_handoff()` stop it before the exit functions run, so those may write. An app that writes before it calls them
  (a run it ends, an armed state it clears) calls `camera_exit_stop()` first itself, once it is certain to leave: after
  the PIN was accepted or the question answered, because the camera does not start again.
- **`sapp_return_to_launcher()` and `sapp_handoff()` reset the digital core themselves** under Sentinel, with the launch
  marker cleared (LP_STORE15), so no bootloader has to reset the whole chip in between, which could hang the Tab5 for good
  (sentinel-bootloader issue 194). The USB controllers and the SD card host are reset too: their DMA outlives a
  core reset. USB-C stays connected. The launcher's boot log shows `3/warm/launcher`. The way out no
  longer resets the low-power domain: an app that starts the LP core or holds LP pins stops them in an exit function.
- **An app may use deep sleep as often as it likes.** Built with ESP-IDF 6.1 it wakes up with a watchdog's reset, which
  Sentinel's bootloader takes for a crash, and three in a row, each within 30 s of the start before, stop an app. `tab5_board`
  ends that count before each deep sleep, whichever ESP-IDF function starts it (it takes one of the three places of
  `esp_deep_sleep_register_hook()`). `esp_reset_reason()` still says `ESP_RST_WDT` after such a wake-up. An app that crashes
  at every start is stopped as before; one that crashes after a wake-up, starts again and sleeps again is not.
- **ESP-IDF has five shutdown handlers in all** (`esp_register_shutdown_handler()`), and with none left Wi-Fi's start
  aborts the app. These components share one, `board_on_restart()` (`board.h`); timekeeping and Wi-Fi take two. An app
  with functions of its own gives them to `board_on_restart()` too, or uses `sapp_on_exit()`, which takes no place.
  One that still writes to the SD card is given after the first `board_sd_mount()`, so that it runs before the card is held.
- **tab5_board holds both I2C controllers**: controller 0 is the system bus (GPIO31/32) and
  controller 1 the keyboard connector (GPIO0/1), claimed in `board_init()`. An app never opens an
  I2C bus with `i2c_port = -1` or `1`; I2C on Port.A (or anywhere else) is bit-banged. Before
  2026-12-03 an app that did so first took controller 1 and the keyboard stayed dead with nothing
  in the log; now that app's own bus fails to open instead, and `board_kbd_start()` logs why.

## App handoff

An app starts another app through the launcher with a short argument, such as a Dashboard alert
opening KVM on that host: `sapp_handoff("sentinel-kvm", "10.0.0.5")` (`sapp_core/include/sapp_handoff.h`).
The launcher shows the app it is about to start for 3 seconds, and a touch or a key stays in the
launcher instead; the started app reads the argument with `sapp_handoff_arg()`, once per run. The
app is named by its ESP-IDF project name or by the name the launcher shows; one that is only in
the SD library is installed first. Needs Sentinel Bootloader v0.1.14 or later
(`sapp_handoff_available()`); the mailbox format, for apps that do not use sapp_core, is in
`sapp_core/shared/sn_handoff.h`. Console: `handoff` shows how the app was started, and
`handoff APP "ARG"` starts another.

## Console transfers

A command that sends bytes (`shot`, an app's file pull) calls `console_send_blob()`, in one piece or several, and then
`console_ok()`. Its last line then ends in ` bytes=N crc=HEX`: the number of bytes, and their CRC-32 as zlib's `crc32`
in eight hex digits. The app does not add them, and an app that ends its reply in `bytes=N` itself gets it only once.
A host compares both and asks again when they differ (Sentinel KVM's `tools/sappctl.py blob` does). Apps on older
components send neither or only `bytes=N`, so a host must take a reply without them.

A reply over USB-C waits up to 200 ms a line for a host that seems gone, because ESP-IDF's "connected" flag drops for a
few milliseconds when the computer is late (issue 133). It also waits for a program that does not read for a moment.
Without the computer taking anything, one command waits 1 s at most, and then drops lines. Log lines do not wait for the
flag. `info` counts all of it since the start:
`usb_console held 3 held_max_ms 4 dropped_gone 0 dropped_full 0 dropped_log 12`. `held` are the replies that waited and
went out; `dropped_gone` and `dropped_full` are replies lost because the port stayed unconnected or nobody read it.
`dropped_log` also counts up while no computer is attached.

## Bluetooth keyboard and mouse

`sapp_blehid` makes the Tab5 a Bluetooth LE keyboard, mouse and media remote through the
ESP32-C6 (esp-hosted HCI over SDIO; the C6 does BLE 4.2, Bluedroid runs on the P4). An app that
sends keys with `sapp_usbhid` calls `blehid_init()` after `usbhid_init()` and gets Bluetooth as
well: while Bluetooth is on, everything sapp_usbhid sends (keys, typing, mouse, media keys, the
jiggler) goes over Bluetooth instead of USB-C, and USB-C stays the console. Another transport
can take the same place with `usbhid_set_sink()`.

- **Off by default.** `blehid_set_on(true)` (setting `ble`, console `ble on`) starts the C6 link
  and Bluedroid; about 2.6 s on a Tab5. The C6 link is not started before that.
- **Pairing only in a window.** `blehid_pair(seconds)` (console `ble pair`, 120 s by default)
  opens it; it also opens by itself while nothing is bonded. The Tab5 shows a six-digit passkey
  (`blehid_status()`) that is typed on the computer: LE Secure Connections with MITM protection,
  bonded. A pairing attempt outside the window is refused and the link dropped. Bonded computers
  reconnect without a window; `blehid_forget()` removes every bond. A bonded computer that starts
  pairing again (it forgot the Tab5) loses its old bond here too (Bluedroid drops it), so open
  the window to pair it again.
- **Advertising** only while Bluetooth is on, nothing is connected, and the window is open or a
  computer is bonded.
- The app shows the state and the passkey; `blehid_set_notify()` calls back on every change.
- Settings for an app: the Bluetooth block in `test_apps/build_all/sdkconfig.defaults`.
  ESP-IDF's `esp_hid` headers clash with TinyUSB's `class/hid/hid_device.h`, so `sapp_blehid`
  carries the report descriptors as bytes rather than including TinyUSB.
- `test_apps/ble_host` is a BLE HID host for device tests: a second Tab5 plays the computer
  (`hscan`, `hopen`, `hpass`, `hrep`, `hleds`; see its `main.c`). The Macro deck's
  `tests/device/test_bluetooth.py` drives both. An ESP32 host needs
  `CONFIG_BT_GATTC_NOTIF_REG_MAX` of 6 or more: the default 5 silently drops the keyboard.

## Screen mirror

`sapp_mirror` shows the app's screen in a browser and takes touch and keys from it: remote help,
demos, pictures for the user guide. One HTTPS page (port 8443 by default) behind the app password
(HTTP Basic, any user name), with the Tab5's self-signed certificate from `sapp_tls`, which the
app's other HTTPS servers (Sentinel Files' web file manager) share: an app shows one certificate.

- **Off by default.** `mirror_set_on(true)` (setting `mirror`, console `mirror on`) starts it.
  `mirror_panel_create()` puts "Screen mirror" with a switch, the address and the fingerprint on
  an app's settings page. While someone watches, the Tab5 shows "Screen shared" in a corner.
- **Frames:** the page asks for a frame; the Tab5 hashes the frame the panel shows and answers
  "no change" (204) when it is the page's last one, else encodes it with the P4's JPEG encoder
  (720 x 1280, the panel's own orientation; the page turns it upright). On a Tab5 a frame of
  Files' screen took about 0.1 s to copy and encode and came to about 80 KB at the default
  quality 60 (`mirror quality N`, 20..95).
- **Input:** a click is a tap as long as the press, a drag is a drag, the wheel scrolls (a short
  drag), keys go to the app as if typed on the A164 (`gfx_kbd_remote_key()`: the keyboard then
  counts as attached for a minute, so the focus outlines show and on-screen keyboards hide).
  Keys go to the Tab5 only while the picture has the focus, which it gets when the page opens;
  Ctrl+Alt on their own, or a click outside, release them and move the focus to the checkbox.
  Keys typed while a request is out go together in the next one (the Tab5 serves one request at
  a time). Input needs the header `X-Requested-With: sentinel-mirror`, so another site's page cannot send
  it with the browser's stored password. Five wrong passwords in a minute from one address
  block logins from that address for a minute (the lockout in `sapp_auth.h`, per source, which
  the network console shares); other addresses are not refused. A browser that already gave
  the right password keeps watching during a block of its own address, until a wrong password
  comes from that address, and its frames do not clear the address's wrong passwords.
- An app calls `mirror_init()` after `gfx_init()` and `net_start()`, adds `sapp_mirror` and
  `sapp_tls` to its components and the HTTPS lines of `test_apps/build_all/sdkconfig.defaults` to its settings.
- A view that draws straight into the frame buffers (`gfx_pause()`) is mirrored too, but the
  "Screen shared" badge is LVGL's and is not drawn over it.
- Sentinel Files' `tests/device/test_mirror.sh` is the device test (curl, and the page in
  headless Chromium when Playwright is there).

## Web control while an app runs

The launcher's web control (sentinel-bootloader `docs/web-control.md`, ClickUp SENTINEL-122) answers
at `https://<Tab5>/` while the launcher is on screen. `sapp_remote` lets an app answer at the same
address, with the same certificate, password and sessions, so a browser (or a script with a
token) keeps working when the Tab5 switches between the launcher and the app.

- **Only when the launcher's web control is on.** While it is, the launcher keeps a record in the
  shared settings sector (`sn_shared`, at `SN_REMOTE_AT` = 0x800, `sapp_core/shared/sn_remote.h`):
  its certificate and key, the password record, the session key, the latest sign-in time and its
  sign-out list. Turning web control off, or Wipe secrets, erases it, and `sapp_remote_start()`
  then returns `ESP_ERR_NOT_FOUND` and serves nothing. An app could read that sector anyway (apps
  are not isolated from flash); the record holds no password, only its PBKDF2 hash.
- **Sign-in and sessions** are the launcher's code (`sapp_core/shared/sn_webauth.c`, host-tested):
  tokens from either side work on both, a browser keeps its cookie, and the page's CSRF token is
  the same. Lockout after wrong passwords and sign-outs made in the app last until the app exits
  (they are not written back to the launcher).
- **API**: `info`, `login`, `logout`, `session`, `status` (`{"app": {...}}`), `return` (back to
  Sentinel), `apps/start` (another app, by project or shown name, through the launcher's handoff; it and `return` answer 409
  with the app's reason and `"confirm": true` while they would interrupt something, `sapp_remote_set_busy()`, and go on
  when sent again with `"confirm": true`; while the app refuses, `sapp_remote_set_refuse()`, they answer 409 with its reason alone,
  `"confirm"` or not), and `/app/...`, the app's own pages (`sapp_remote_set_handler()`), reached only signed in, with
  the CSRF token on a browser's writes. Everything else answers 404 until the launcher is back.
- **The page** is the launcher's (`sapp_remote/page/`, the same files): while an app answers it
  shows what runs, Return to Sentinel, the app's own pages, and Start.
- **On the Tab5**: "Remote" at the top left, in the 16 px above the header's buttons, while a session is active (a
  signed-in request in the last 30 s). It takes no taps. It is on the system layer, so the Tab5 Keyboard and the app's
  dialogs do not notice it, and a video window leaves it its 16 rows.
- **Ending sessions**: `sapp_remote_panel()` on the app's settings page (state and an End sessions button), for the rest of the run.
- **Audit**: sign-ins and actions go to `/sdcard/sentinel/remote-control.log`, as the launcher
  writes them, when the app has the SD card mounted.
- **For an app** (step by step: [docs/adopting-sapp-remote.md](docs/adopting-sapp-remote.md)): add `sapp_remote` to its components, set `CONFIG_ESP_HTTPS_SERVER_ENABLE=y` and
  `CONFIG_HTTPD_MAX_REQ_HDR_LEN=2048` (a browser's headers with the session cookie), and call
  `sapp_remote_start()` after `sapp_init()` and `net_start()`, before `gfx_init()`. It takes port 443 and control port
  32771: any other server of the app needs others (sapp_mirror has 8443 and 32770). The clock comes over from the launcher
  across the restart; sign-in needs it set.
- Host tests: `test_webauth`, `test_remote` (the record), `test_json_flat` (the request parser),
  `test_remote_feed` (positions and alerts), `test_remote_ask`, `test_page_leave` and `test_remote_client` (a yes before leaving), `test_remote_badge` (the sign and the settings panel).

## C5 radio service

`sapp_radio` connects an app to the ESP32-C5 running `firmware/c5_radio`, Sentinel's own C5
firmware (ClickUp "C5 radio service"). Every core app uses this one firmware and protocol; the
offensive-security apps keep their own C5 firmware. An app that builds `sapp_radio` says so in its
image (the `radio` field of `sentinel_app.h`, filled in by `sapp_core`; `CONFIG_SAPP_RADIO_IMAGE`
overrides it, `none` for none; since v0.30.1 an app with `CONFIG_SAPP_NET_C5` and no image set
gets none), and the launcher's companion radio firmware manager puts the radio service on the C5
before it starts the app. An app that needs a certain release of the image names the oldest that will do in
`CONFIG_SAPP_RADIO_IMAGE_MIN` (the `radio_min` field, since v0.34.0; launcher v0.1.31 reads it). Each release carries the service as
`c5-radio-uart.bin` (link on UART0: the wiring to the Tab5, or a C5 board's USB-UART bridge on
USB-A) and `c5-radio-usb.bin` (link on the C5's own USB port), merged images written at offset 0,
and, since v0.25.0, the same two with the Bluetooth Mesh provisioner built in
(`c5-radio-mesh-uart.bin` and `c5-radio-mesh-usb.bin`), all four listed in
`c5-radio-SHA256SUMS.txt` (`.github/workflows/release.yml`; `workflow_dispatch` with `c5_tag` adds
them to an earlier release, the mesh pair only if that tag's source has `SRP_CAP_BLE_MESH`). CI builds the same
four images on every pull request and uploads them as the workflow artifact `c5-radio` (the same
five file names, kept 14 days), so a bench can take them without building.
Hardware status, newest test 2026-12-08 (re-derive with `grep -n -i tested docs/releases/*.md`): the
release notes record a Tab5 with the Waveshare C5 kit on USB-A (`uart` images) running the FPV, BLE,
Bluetooth Mesh, Thread RCP and Zigbee images between 2026-12-06 and 2026-12-08
([v0.22.0](docs/releases/v0.22.0.md), [v0.23.0](docs/releases/v0.23.0.md),
[v0.25.0](docs/releases/v0.25.0.md), [v0.27.0](docs/releases/v0.27.0.md) and the v0.27.1 notes), and a
XIAO ESP32-C5 over USB running the Wi-Fi, 802.15.4, BLE and ESP-NOW modes from a PC on 2026-12-07
([v0.23.0](docs/releases/v0.23.0.md)). Not recorded as run: a `usb` image on a Tab5's USB-A port, the
M-Bus wiring (GPIO 37 and 38) from a Tab5, and the CC1101 and nRF24 modules.

- **Two C5 images.** `sentinel-radio` is the stock service, the default for an app that builds
  `sapp_radio` (except an app with `CONFIG_SAPP_NET_C5`, which asks for none: see
  [Two Wi-Fi radios](#two-wi-fi-radios)). `sentinel-radio-mesh` is the same service with the mesh provisioner
  (`firmware/c5_radio/sdkconfig.mesh`), which costs every mode about 14 KB of the C5's heap; it comes
  from the two `c5-radio-mesh-*` assets. An app that needs the mesh sets
  `CONFIG_SAPP_RADIO_IMAGE="sentinel-radio-mesh"` and the launcher puts that image on the C5 before it
  starts the app. An app can tell which one it is talking to from the hello: `radio_info()` fills
  `srp_hello_t.caps`, and `SRP_CAP_BLE_MESH` (bit 7, "BLE mode with the mesh provisioner") is set only by the
  mesh image, so a mesh feature can hide itself on the stock one.
- **Protocol** (`sapp_radio/shared/srp.h`, `srp_msg.h`): binary frames with a sync word, a header
  with its own CRC-8, up to 2048 bytes of payload and a CRC-32. Each request gets one reply with
  the same sequence number; the C5 also sends events (its hello when it starts, and later captured
  frames). A receiver skips noise such as the C5's boot messages.
- **Link rate.** Both ends start at 115200 bit/s. `sapp_radio` then moves to its configured rate
  (2 Mbit/s by default, at most 5 Mbit/s, RTS/CTS when both pins are wired), checks it with a
  ping, and both ends fall back if the check fails. Off 115200, the C5 goes back to it after 3 s
  without a good frame, and `sapp_radio` pings once a second to keep the rate, so the next app
  finds the C5 at 115200.
- **Messages so far:** hello (firmware version, protocol, C5 MAC, capabilities, region, mode),
  ping, status, link rate, restart, region and mode, then each radio mode's and module's own
  (802.15.4, Wi-Fi, ESP-NOW, BLE, and the CC1101 and nRF24 modules, below). The Thread radio
  co-processor, BLE and other modules each come with the task that needs them, as message types
  registered with `svc_register()`. The C5 runs one radio mode at a time.
- **Region.** The C5 starts in US/Canada. It accepts Licensed Laboratory unless the request
  marks the unit as sold (spec: Sentinel-Tab5 `docs/radio-ideas.md`, "Radio regions").
  `sapp_radio` sets the region at every connect, since the C5 keeps whatever the last app set:
  the setting `radio_region` (`us_ca`, the default, or `lab`), which apps get from the launcher's
  Radio region setting, and the launcher's `radio_sold` mark, which an app cannot override. On a
  sold unit the C5 refuses Licensed Laboratory and `sapp_radio` uses US/Canada. While Licensed
  Laboratory is in force, `sapp_radio` shows "Licensed Laboratory: no power limits" at the top of
  the screen over the app (LVGL's system layer, outside the keyboard's focus), and
  `radio_region()` and `radio_region_banner()` tell the app. `radio region [us_ca|lab]` changes
  it until the app restarts.
- **Transmit log.** Every CC1101 and nRF24 transmit the C5 accepts is logged, merged into bursts
  (the same module, frequency, power and region, each within 1 s of the last, at most 60 s). The
  last 32 bursts stay in RAM (`radio txlog`); each is appended to
  `/sdcard/sentinel/txlog/<app id>.csv` (`CONFIG_SAPP_RADIO_TXLOG_DIR`), with the time, module,
  frequency, the chip's power setting, the region and the counts. Without the card, the bursts
  still in RAM are written when it is back.
- **Pins** (Sentinel's C5 build, a XIAO ESP32-C5 on a proto module): the C5's UART0, TX GPIO11
  (XIAO D6) and RX GPIO12 (D7), to the Tab5's UART2 on the M-Bus, TX GPIO37 (pin 14) and RX GPIO38
  (pin 13). RTS/CTS are not wired. These are the defaults (menu "Sentinel radio" on the Tab5,
  "C5 radio service" on the C5); the Grove route is UART1, TX GPIO53 and RX GPIO54. The C5's log
  goes to its USB port. The C5's EN and BOOT pins are not wired to the Tab5: it is reset and
  flashed over its own USB port.
- **USB link.** A C5 that is not wired can plug its own USB port into the Tab5's USB-A port
  instead: `radio_cfg_t.link = RADIO_LINK_USB` (or menu "Sentinel radio", "Link to the C5"), with
  the C5 on the build that carries the protocol on its USB port (`firmware/c5_radio`,
  `sdkconfig.bench`). `sapp_radio` opens the first USB serial port with the C5's VID:PID
  (303a:1001) through `sapp_usbserial`, keeps DTR and RTS released (RTS resets the C5), reopens
  it when the C5 restarts or is plugged back in, and skips the rate change. One USB serial port
  per app: an app on this link cannot also use another USB serial adapter.
- **ESP-NOW mode** (`shared/srp_espnow.h`, `include/sapp_radio_espnow.h`, the C5's
  `mode_espnow.c`): the C5's own radio as a plain ESP-NOW pipe (`SRP_MODE_ESPNOW`,
  `SRP_CAP_ESPNOW`). Set the channel and an optional payload-prefix filter, send frames of 1 to
  250 bytes to a MAC or broadcast (each send gets an id and a delivered or failed event), and
  receive frames as events with the sender, RSSI and channel. Peers are unencrypted and kept by
  the C5 (16, least recently used dropped); whatever encryption a protocol needs is its own, so
  the C5 never holds keys (the field probes encrypt each frame). US/Canada: 2.4 GHz channels
  1 to 11 and 5 GHz 36 to 48 and 149 to 165, at the driver's default power. PC bench
  `tools/srp.py espnow`. Recorded on 2026-12-07 ([v0.23.0](docs/releases/v0.23.0.md)): the mode started on a Tab5
  with the Waveshare kit (`uart` image, from an app's console), and a XIAO on the `usb` image sent a broadcast
  from a PC. No frame received from another device is recorded; the mesh image's ESP-NOW mode was not run
  ([v0.25.0](docs/releases/v0.25.0.md)).
- **FPV video mode** (`shared/srp_fpv.h`, `shared/fpv_air.h`, `include/sapp_radio_fpv.h`, the
  C5's `mode_fpv.c`; `SRP_MODE_FPV`, `SRP_CAP_FPV`): receives an ESP32 camera FPV air unit
  (hx-esp32-cam-fpv raw broadcast, packet version 5) on one channel and transmits nothing. The C5
  restores lost packets with the air unit's erasure code (Vandermonde over GF(2^8), checked against
  zfec's output in `tests/host/test_fpv_air.c`), follows one air unit, and sends JPEG frames on part
  by part, dropping whole frames when the link is busy so the Tab5 always gets the newest one. Also
  the air unit's own settings and statistics, and a passive channel search (2.4 GHz 1-11, 5 GHz
  36-64, 100-144, 149-165). On in the shipped C5 images since v0.22.0 (`CONFIG_C5R_MODE_FPV=y` in `sdkconfig.defaults`). Run on 2026-12-07 on a Tab5 with the
  Waveshare kit (`uart` image): FPV Receiver locked to an ESP32-C5 test transmitter on 2.4 GHz channel 7 and
  showed live video for 2.5 minutes at 6 to 10 frames a second ([v0.23.0](docs/releases/v0.23.0.md); first run
  2026-12-06, [v0.22.0](docs/releases/v0.22.0.md)). Not run: a real FPV air unit, 5 GHz, longer video, and live
  video on the mesh image.
- **BLE mode** (`shared/srp_ble.h`, `include/sapp_radio_ble.h`, the C5's `mode_ble.c`): the
  C5's own radio as a Bluetooth LE central on NimBLE (`SRP_MODE_BLE`, `SRP_CAP_BLE`): scan with
  advertising data passed on raw, one connection with an MTU exchange, discovery of services,
  characteristics and descriptors, read (long reads joined), write (with or without response,
  long writes), and notifications and indications as events. On request it is a Bluetooth Mesh
  provisioner instead (ESP-BLE-MESH): unprovisioned devices as events, provisioning over PB-ADV
  or PB-GATT, Configuration Client messages (composition, app key, bindings, publish and
  subscribe, reset), Generic OnOff and Health messages, and the node table; the network is kept
  in the C5's NVS. +9 dBm, capped there in US/Canada. The central is in the stock C5 images since
  v0.23.0 (the Bluetooth options are in `sdkconfig.defaults`); the mesh provisioner is not, because
  its static buffers cost every mode about 14 KB of heap. Since v0.25.0 it is in a second image,
  `sentinel-radio-mesh` (`c5-radio-mesh-uart.bin` and `c5-radio-mesh-usb.bin`, built with
  `sdkconfig.mesh`), which an app asks for with `CONFIG_SAPP_RADIO_IMAGE="sentinel-radio-mesh"` and
  whose hello sets `SRP_CAP_BLE_MESH`; on the stock image the bit is clear and the mesh requests answer
  `SRP_ERR_UNSUPPORTED`. Run on 2026-12-07 on a Tab5 with the Waveshare kit (`uart` image), from IoT Setup v0.2.1: a scan that
  heard 10 to 11 advertisers, and Improv Wi-Fi setup and Espressif provisioning over GATT with a test peer
  ([v0.23.0](docs/releases/v0.23.0.md)); on the mesh image, provisioning of an ESP32-C5 test node, still in the
  provisioner's list after a C5 restart ([v0.25.0](docs/releases/v0.25.0.md)). The XIAO on the `usb` image
  connected to a PC's Bluetooth adapter in 8 of 8 tries (v0.23.0). Not run: GATT with a device other than the
  test peer, `c5-radio-mesh-usb.bin`, and a scan during provisioning.
- **CC1101 module** (`shared/srp_cc1101.h`, `include/sapp_radio_cc1101.h`, the C5's
  `mod_cc1101.c`): an Ebyte E07-433M20S on the C5's SPI bus, probed at boot (`SRP_CAP_CC1101`).
  Sweeps (RSSI against frequency), packet receive and transmit with the app's settings (2-FSK,
  GFSK, OOK, 4-FSK, MSK; up to 1024-byte packets on receive, 255 on transmit), on-off keying
  capture as pulse and gap durations (for 433 MHz sensors), and an RSSI stream at one frequency.
  Transmit follows the region: in US/Canada only 433.05 to 434.79 MHz, at the chip's minimum
  output (PATABLE 0x00, `SRP_CC_TX_MIN`, until a bench measurement shows more stays under the
  15.231(e) limit of about -22.4 dBm EIRP), at most 1 s per transmission with 30 times that (at least 10 s) of quiet
  (FCC 15.231(e), ISED RSS-210); Licensed Laboratory lifts these. Wiring on today's board: CS
  GPIO3, GDO0 GPIO4 (the nRF24's lines too, so one module at a time), GDO2 not wired. Console
  `cc1101`; PC bench `tools/srp.py cc`. Not run on hardware: no release note through v0.27.1 records a run.
- **nRF24 module** (`shared/srp_nrf24.h`, `include/sapp_radio_nrf24.h`, the C5's `mod_nrf24.c`):
  an Ebyte E01-2G4M27SX (nRF24L01+ with a PA and an LNA) on the C5's SPI bus, probed at boot
  (`SRP_CAP_NRF24`). Channels 0 to 125 (2400 to 2525 MHz) at 250 kbit/s, 1 and 2 Mbit/s. A channel
  scan (how often the chip's RPD bit showed a carrier on each channel), packet receive on two
  pipes (3 to 5 byte addresses, CRC, fixed or dynamic length up to 32 bytes), a carrier watch on
  one channel for finding a signal, and transmit with or without auto-acknowledge, with retries
  counted. Transmit follows the region: in US/Canada only 1 Mbit/s on channels 4 to 76 or
  2 Mbit/s on channels 6 to 70, keeping the PA's spill out of the restricted band above
  2483.5 MHz, at the chip's lowest setting (-18 dBm), which is still about +14 dBm out of the
  module's PA (FCC 15.247 digital modulation, which needs a 6 dB bandwidth of at least 500 kHz,
  so not 250 kbit/s; the module has no FCC ID of its own). Receiving with auto-acknowledge sends
  acknowledgements, so it follows the same rules; the scan and the carrier watch never
  acknowledge. Licensed Laboratory lifts these. Wiring on today's board: CSN GPIO3,
  CE GPIO4 (the CC1101's lines too, so one module at a time: the C5 skips the nRF24 probe when
  the CC1101 answered), IRQ not wired, so the C5 polls the chip. Console `nrf24`; PC bench
  `tools/srp.py nrf`. Not run on hardware: no release note through v0.27.1 records a run, and
  [v0.21.0](docs/releases/v0.21.0.md) says no nRF24 module is fitted on a bench C5.
- **Wi-Fi bridge as a network interface** (`include/sapp_radio_wifi_netif.h`): in bridge mode the
  C5 joins a 2.4 or 5 GHz network and passes Ethernet frames, and `radio_wifi_netif_start()` turns
  that into an esp_netif on the Tab5 (DHCP, route priority 90, below the ESP32-C6's Wi-Fi at 100,
  so it carries traffic when the C6 has no network). Frames from lwIP go through a ring and a
  sender task, so lwIP's thread never waits on the radio link; a full ring drops the frame. An app
  registers it with sapp_net's `net_extra_add()` (a generic hook: sapp_net does not depend on
  sapp_radio), so `net_active()`, `net_ip()`, `net_active_netif()`, mDNS, SNTP and the `netif`
  console command include it. Registered with `RADIO_WIFI_NETIF_EXTRA` (join and leave), it is
  sapp_net's second Wi-Fi radio: see [Two Wi-Fi radios](#two-wi-fi-radios).
- **Console:** `radio`, `radio ping [COUNT] [BYTES]`, `radio stat`, `radio rate BIT/S [rtscts]`,
  `radio mode NAME`, `radio region [us_ca|lab]`, `radio txlog`, `radio reboot`.
- **Needs** `sapp_core`, `sapp_gfx` (the Licensed Laboratory banner) and `sapp_usbserial` (the USB
  link) in `EXTRA_COMPONENT_DIRS`.
- **Tests.** `tests/host/test_srp.c` covers the codec and the parser (noise, damage, every split
  point). `test_radio_link.c` runs the app's client against the C5's service core over an
  in-memory link that garbles bytes sent at the wrong rate. `tools/srp.py` speaks the protocol
  from a PC to a C5 running the bench build, which carries the link on the C5's own USB port
  ([firmware/c5_radio/README.md](firmware/c5_radio/README.md)).

## Two Wi-Fi radios

The Tab5's ESP32-C6 does 2.4 GHz only. Many enterprise networks are 5 GHz only or steer clients
off 2.4 GHz; the C5 joins those (2.4 and 5 GHz, Wi-Fi 6) and bridges them to the Tab5 over its
link, which carries a few Mbit/s on UART. An app that registers the C5's bridge as sapp_net's
second Wi-Fi radio gets the saved network on whichever radio reaches it (`sapp_net.h`, "Two
Wi-Fi radios").

- **Adopting the C5 (since v0.30.0):** an app that uses Wi-Fi sets `CONFIG_SAPP_NET_C5=y` and
  lists `sapp_radio` and `sapp_usbserial` in `EXTRA_COMPONENT_DIRS`. On v0.30.0 it also sets
  `CONFIG_SAPP_RADIO_IMAGE="none"`, so the launcher never re-flashes the C5 for it; from v0.30.1 that is the default
  with `CONFIG_SAPP_NET_C5` (keeping the line does no harm). `net_start()` then opens a
  C5 on USB-A (any C5 adapter: the C5's own USB port, CH34x, CP210x) and registers its bridge,
  with no code in the app (`sapp_net.h`, "The C5 without app code"). Setting `c5_wifi`: `usb`
  (default), `uart` (the wiring from Kconfig) or `off`. The C5 carries Wi-Fi only while it runs
  the radio service with Wi-Fi; with another image the app stays on the C6, and
  `net_c5_state_text()` says why. An app with its own use of the C5 keeps it: its first
  `radio_init()`, `radio_set_mode()` or `radio_on_event()` claims the C5 and sapp_net leaves it
  alone from then on (`sapp_radio.h`, "Sharing the C5 with sapp_net"). The cost, measured on two
  apps (SSH, Screen Streamer): about 130 KB of flash and 9 KB of static internal RAM, plus the
  task stacks of the C5 link and the USB host (about 20 KB of internal RAM and 4 KB of PSRAM; before v0.36.0 all
  internal). The link task's stack stays internal: apps' event callbacks run on it, and a task with its stack in
  PSRAM must not touch the flash. Once opted in,
  `net_scan()` asks the C5 too: up to 20 s longer and about 3 KB more stack on the calling task.
- **By hand (before v0.30.0, still works):** `sapp_radio_wifi_netif.h` has the lines an app adds
  to register the bridge itself.
- **Screen:** `sapp_netui` (`netui_wifi_open()`) is the shared Wi-Fi screen. It lists the
  networks both radios hear (5 GHz-only ones marked "C5 only"), joins, forgets, shows the band,
  channel and PHY of the link, and has "Wi-Fi radio: Auto, C6, C5" per network.

- **Per network**, setting `wr_<hash of the SSID>` or `wifi radio [auto|c6|c5] ["SSID"]` on the
  console (`net_wifi_set_pick()`): `auto` (the default), `c6` or `c5` only.
- **Auto:** the C6 alone first; the C5 joins as well when the C6 reports the network missing (a
  5 GHz-only network), gives up, or has no address after 15 s. The first radio with an address
  carries the traffic and the other leaves. sapp_net remembers which radio carried each network,
  and one that last came up on the C5, or one being joined with `net_connect()`, starts on both
  at once (the C6 wins if it has an address within 20 s). A radio that carries is never dropped
  for the other, so open connections last as long as their radio; when it loses the network for
  5 s (at once if the C6 reports the network missing), the other joins too and again the first
  with an address carries. The C5 joins again by itself after it restarts.
- **What the app sees:** `net_state()`, `net_wifi_ip()` and `net_rssi()` describe the network on
  whichever radio carries it, `net_active()` says `NET_IF_WIFI` for both and `net_active_netif()`
  gives the carrying netif (sapp_wg follows it). `net_wifi_radio()` names the radio and
  `net_wifi_link()` reports the band, channel, width, PHY and the association's top PHY rate; the
  C5's status line adds its link to the Tab5 and that link's rate. The `wifi` command prints both.
- **Scan:** `net_scan()` asks both radios and merges the lists by SSID (`net_ap_t.radios`), so
  5 GHz-only networks show up; the `wifi scan` command prints which radio heard each.
- **Test:** `test_apps/c5_wifi` is a probe app built the way an app adopts the C5, and
  `test_c5_wifi.sh` its device test (a C5 on the Tab5's USB-A port or wiring);
  `tests/host/test_net_pick.c` covers the choice itself (`sapp_net/net_pick.c`, plain C),
  `test_net_c5.c` the C5's states and the scan merge, `test_net_c5_look.c` when an absent C5 is known, `test_radio_share.c` the claim rule.

## VPN (WireGuard)

`sapp_wg` puts the app on a lab network through a WireGuard peer (a router, a `wg-quick` server,
a cloud VM), without Tailscale. One peer, IPv4.

- **Off by default.** Set it up from a `wg-quick` file: put it at `/sdcard/sentinel/wg0.conf` and
  press "Import wg0.conf from the SD card" on the app's settings page (`wg_panel_create()`), or
  `wg import [FILE]` on the console. The keys go into the settings, are overwritten in the file, and the file is renamed to
  `wg0.conf.done`. If that fails (a read-only file) the panel and the console say so: delete the file. Flash cards may keep old copies. Or `wg genkey` makes the Tab5's key pair (the public key
  shows on the panel and with `wg pubkey`), and the settings `wg_peer`, `wg_addr`, `wg_endpoint`
  and `wg_allowed` are set by hand. Then the switch, or `wg on`.
- **Routes:** packets for the peer's allowed IPs go through the tunnel, everything else the usual
  way; the local network and the endpoint itself always stay direct, so `0.0.0.0/0` sends
  everything else through the tunnel. Once the tunnel is set up, packets for the allowed IPs
  wait for the peer rather than take the normal route; before that (waiting for the clock or the
  endpoint's address) they go the usual way. IPv6 entries and the `DNS` line are left out (names
  resolve through the local network's DNS, which with `0.0.0.0/0` should be on the local network). The peer's own name is
  first looked up outside the tunnel.
- From the file it takes `PrivateKey`, `Address`, `PublicKey`, `PresharedKey`, `Endpoint`,
  `AllowedIPs` and `PersistentKeepalive` (default 25 s); it ignores `ListenPort`, `MTU`, `Table`,
  `SaveConfig`, `FwMark` and the `Pre`/`Post` hooks, and takes one `[Peer]`.
- The tunnel waits for the clock to be set (the handshake carries the time, and a peer refuses
  one older than the last it saw), follows the active interface (Wi-Fi or USB Ethernet) and
  rebuilds when it or the address changes, and looks a host-name endpoint up again after two
  minutes without a handshake.
- `wg` shows the state, the last handshake and the last packet received; `wg ping IP [COUNT]`
  pings through it.
- An app calls `wg_init()` after `net_start()` and adds `sapp_wg` to its components. SSH
  Terminal is the first; its `tests/device/test_vpn.sh` is the device test, against a throwaway
  peer on the PC (wireproxy, user space).
- On a Tab5 over Wi-Fi (2026-12-03, five runs): 4.8 to 5.9 Mbit/s out and 4.6 to 5.7 Mbit/s in
  through the tunnel, while the same link gave 2.8 to 8.8 Mbit/s directly. A peer that restarted
  is reached again within about 15 s.
- The protocol code is esphome-libs/wireguard (BSD-3-Clause) with seven fixes, listed in
  `sapp_wg/wireguard/PROVENANCE.md`. `tests/host/test_wg_handshake.c` checks a whole handshake,
  byte for byte, against an independent implementation from the WireGuard paper
  (`tests/host/wg_vectors.py`).

## USB serial and ESP flashing

`sapp_usbserial` drives USB serial adapters on the Tab5's USB-A port: CDC-ACM devices (an ESP
chip's own USB-Serial-JTAG too) and the FTDI, CP210x and CH34x chips, through Espressif's esp-usb
host drivers. `usbser_start()` powers USB-A and installs the USB host library (or joins it, if the
app installed it); `usbser_list()` and `usbser_changed()` follow what is plugged in;
`usbser_open()` opens one port with its line settings and DTR/RTS, and received bytes go to a
callback or to a 32 KB buffer read with `usbser_read()`. Serial console and ESP32 Flasher use it.
USB network adapters are CDC devices too (ECM, NCM, RNDIS); they are not listed and not opened.

`sapp_espflash` flashes ESP chips plugged into USB-A, with Espressif's esp-serial-flasher
(Apache-2.0, from the registry) over `sapp_usbserial`: detect (chip, revision, MAC, flash size),
write an `idf.py build` folder or a `.bin` with an MD5 check of each region, erase, read the flash
to the SD card (a backup before a write, if asked), and show the target's output after it
restarts. Jobs run on their own task (`include/espflash/flasher.h`); images are read from
`/sdcard/flasher` (`img_set_dir()` to change it).

- An app calls `usbser_start()` after `board_init()`, sets its options with `fl_set_opts_fn()`
  (baud rate, verify, reset mode; read at the start of each job), then `fl_init()`. It adds
  `sapp_usbserial` and `sapp_espflash` to its components and the `CONFIG_SERIAL_FLASHER_*` lines
  of `test_apps/build_all/sdkconfig.defaults` to its settings: the library's own ports stay off,
  `flash_port.c` is the port.
- ESP32 Flasher is the first app; its `tests/device/test_flasher.sh` is the device test. On
  2026-12-03, with an ESP32 (rev 3.1, 4 MB flash) behind a CP2102 on a Tab5, it detected the chip,
  backed up its 4 MB, wrote a `hello_world` build folder with the MD5 check and showed the board's
  output; on this component it wrote the 4 MB backup back as a merged image in 61 s, checked.
- **Refused writes (since v0.21.0):** a write is refused, before anything is written, when the
  target reports flash encryption on, secure boot on or secure download mode (a plain image would
  leave it unbootable), and when its flash size cannot be detected and the image does not give
  one (`flash_size` in `flasher_args.json`). An ESP32 cannot report its security state, so it is
  not checked there.
- A compressed block waits as long as what it writes takes (40 s per MB, at least 3 s, as esptool
  allows): one 1 KB block of a blank area can stand for a megabyte of flash, and the library's own
  1 s per block made large merged images fail.
- `usbser_close()` closes from a task on the CDC-ACM driver's core, below its priority: closing
  from the other core could release the interface before the driver took back its flushed receive
  transfer, and the driver aborts the program then. Don't close from the rx callback.
- The rules (image kinds, `flasher_args.json`, reset sequences per adapter, baud steps, progress,
  MD5, deflate) are plain C with host tests in `tests/host/espflash`.
- The launcher's companion radio firmware manager (ClickUp SENTINEL-93) builds `sapp_usbserial`
  and two files of `sapp_espflash` (`flash_port.c`, the loader port, and `resetseq.c`) with only
  esp-serial-flasher's ESP32-C5 stub, to stay small; the field probes are meant to share it. `CONFIG_SAPP_USBSERIAL_FTDI=n` leaves the FTDI driver out (1.4 KB).

## Wi-Fi receive memory

Data that an app has not read yet waits in internal RAM, up to one TCP window for each open connection: ESP-Hosted
copies each packet with a plain `malloc()`, which stays internal below `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` (4096).
Four video streams with a 32 KB window held 133 KB, with 63 KB of internal RAM left (CCTV Monitor, 2026-12-13, issue
133). An app that keeps several connections open sets a 16 KB window, as CCTV Monitor does since its v0.3.3:
`CONFIG_LWIP_TCP_WND_DEFAULT=16384` and `CONFIG_LWIP_TCP_RECVMBOX_SIZE=16`. The 65534 in `test_apps/` suits one fast
download at a time.

The next large user is the UI: 80 KiB while something scrolls or a live picture is on (`gfx_live_view()`).
`CONFIG_SAPP_GFX_BAND_LINES=0` keeps it out of internal RAM. The cost is frame rate: on a Tab5 a long list of
rows scrolled at about 7 frames a second with the default 16 lines and at 5 to 6 with 0, and a camera view took
about 50 ms a frame instead of 20; compare `perf` on the console. 1 to 15 lines do not build: the accelerator does
not take bands that thin, and with 8 the same list scrolled at 3 frames a second.

## SD card and Wi-Fi on one controller

The microSD card (slot 0) and the ESP32-C6 (slot 1) share the ESP32-P4's one SDMMC controller. `tab5_board` handles
three faults around it; an app has nothing to set.

- **The controller stops taking commands** (issue 154; seen in 2 of about 270 starts). `sd_bus.c` sits around the
  driver's transactions (`--wrap`), so ESP-Hosted's too. A command that is not taken for 100 ms gets the controller's
  clock restarted while the driver still waits for it, so nothing is repeated or lost; the start takes about 0.2 s
  longer. If that does not help, the controller is reset after the driver's 1 s, and a command to the card or the C6 fails. The log
  has `SDMMC controller` with the registers, and `board_sdmmc_repairs()` counts.
- **A restart in the middle of a card transfer.** `esp_restart()` waits up to 1 s for the transfer in progress and holds back
  others, from the first mount on. Files still open are not closed: do that in `sapp_on_exit()`.
- **A card left in the middle of a write over SPI**, by a crash or an older app, answers nothing until its power is cut.
  When the SPI fallback fails too, `sd_wake.c` ends that write and mounts again. What this can do to the
  card's data is in that file.
- **A dead DMA bus.** The SD host (card, Wi-Fi), the AHB DMA (I2S, UART), USB and Ethernet share one bus of the ESP32-P4. A
  software reset in the middle of a transfer can leave it dead for every app that follows: commands work, data never
  ends, and only cutting the power of the digital core clears it. So `esp_restart()`, `board_restart()`, the way back to the
  launcher and a panic first stop those DMA engines, wait for them (microseconds, 3 ms at most) and reset them. An app
  that resets the chip in another way calls `board_bus_quiet()` or `board_core_reset()`. ESP-IDF's answer to a brown-out resets
  without it, as a watchdog does. And every start copies 64
  bytes over the bus before `app_main()`; should that not end (after a watchdog reset, or an app with older components), the Tab5
  sleeps for a hundredth of a second, once, and the same app starts again about a second later with the log line
  `the chip's DMA bus was dead at the start`. `esp_reset_reason()` keeps the reason from before (`bus_quiet.c`).
- **Test:** `tests/host/test_bus_quiet.c`, `test_sd_bus.c`, `test_sd_wake.c`; on a Tab5 `test_apps/sd_stress`.

## Hardware loops on the ESP32-P4

- On ESP32-P4 chips before revision v3.0 (all Tab5s so far) a hardware loop (`esp.lp.setup`) can lose a turn: when its last instruction
  needs the vector unit or the FPU while that unit is switched off after an interrupt. Nothing reports it, and the result is wrong. ESP-IDF
  6.1 and 6.1.1 do nothing about it.
- **Hit by it:** esp-dl, whose loops end in a vector instruction, so a model gives another answer for the same picture now and then.
- **An app with esp-dl** sets `CONFIG_SAPP_HWLOOP_FIX=y`. It is off by default, and other apps don't need it. `sapp_core/hwloop_trap.S` then
  wraps ESP-IDF's `rtos_int_exit` and `_panic_handler` at link time, so the app cannot wrap these two itself.
- **ESP-IDF versions:** 6.1 and 6.1.1 only. The build stops with any other from 6.1 on, until somebody has checked it
  (`sapp_core/CMakeLists.txt` says how).
- **ESP-IDF 5.4.1 isn't safe for hardware loops or vector code in more than one task**, and the option doesn't exist there. After an
  interrupt without a task switch it doesn't save the loop registers again at the next one; at a task switch it doesn't save the vector
  register q3, and it brings SAR and FFT_BIT_WIDTH back swapped (its `portasm.S`).
- **Not tested on v3.x chips:** a build for v3.0 and later leaves the wrappers out and says so.
- **One turn can still get lost:** when an interrupt arrives exactly at the loop's last instruction and that instruction would have been the
  task's first use of the unit since it was switched off outside the loop. Using the unit just before the loop, as esp-dl does, avoids it.
- **Not covered:** ESP-IDF doesn't save the vector unit's CFG register (rounding, misaligned access) at a task switch. Don't let two tasks on
  one core use different values, for example a model and a vector routine that sets its own rounding.
- **Test:** `test_apps/hwloop_trap` on a Tab5; `-D FIX=0` shows the fault.

## Failed LVGL assertions

LVGL checks its arguments and its allocations (a NULL object, no memory). Its own answer to a failed check is
`while (1);`: with LVGL's log off nothing is printed, the UI task keeps the screen lock, and the app freezes with no
trace. In an app with `sapp_gfx` it panics instead, with `assert failed: LVGL <file>:<line> (assertion)`, a backtrace
and a crash record (`crashlog`, core dump), and the app restarts.

- **Nothing to set:** `sapp_gfx/CMakeLists.txt` gives LVGL the handler (`lvgl_assert.cmake`, `lvgl_assert.h`). An app
  that sets `CONFIG_LV_ASSERT_HANDLER_INCLUDE` to a header of its own keeps that one, and the build warns about it.
- **Size:** about 13 KB of the app's image (13,168 and 12,960 bytes in two apps).
- **Test:** `tests/host/test_lvgl_assert.c`; on a Tab5 the console command `lvassert` of `test_apps/theme_gallery`.

## Theme

`gfx_init()` applies the Sentinel theme, so an app looks like the launcher: dark, amber accent, flat
buttons with no shadow. Before, an app got LVGL's light default theme, which draws a grey shadow
around every button and leaves text areas, dropdowns, switches and the keyboard white or light grey.
`gfx_theme.h` has the colour tokens (`GFX_C_BG`, `GFX_C_CARD`, `GFX_C_ACCENT`, and so on), the fonts
(`GFX_F_SM` to `GFX_F_XL`), the metrics, and helpers for the parts every app builds: `gfx_label`,
`gfx_button` (five kinds), `gfx_card`, `gfx_topbar`, `gfx_dialog` and `gfx_app_color`, and from
v0.29.0 `gfx_return_button`, the header's Return to Sentinel button (in `return_btn.c`, not `theme.c`,
as it calls `sapp_core`). Red is a
background with `GFX_C_ACCENT_FG` text, or text on `GFX_C_CARD` or `GFX_C_BG`. An "off" status icon is
`GFX_C_MUTED`. An app with a complete theme of its own sets `CONFIG_SAPP_GFX_THEME=n`; the helpers
still work.

Additions from the first three apps to adopt it (additive; two visible changes to existing layouts: a matrix set shorter than 48 px grows to 48, and
the header's actions row is now child 2, so take it from `gfx_topbar()`'s `actions` out-parameter, not child 1):

- **Focus ring through a restyle.** `gfx_style_button()` and `gfx_style_card()` strip an object's styles
  with `lv_obj_remove_style_all()`, and `kbd.c` adds its ring style to a control only once, so a live
  button restyled (Run turning into a DANGER Stop) lost its ring. They now keep the ring style the
  object has and put it back. `gfx_style_field()` removes nothing and was never affected. An app that
  calls `lv_obj_remove_style_all()` itself still loses the ring on that object.
- **Header status slot.** `lv_obj_t *gfx_topbar_status(lv_obj_t *bar)` returns a slot between the title
  (child 0) and the actions row: a transparent, clipped, non-scrolling column, vertically centred and
  left-aligned, for a path, a date and status, or a message. Labels added to it are one line each and
  end in "..." when too long, so the actions are never pushed off. The slot stays hidden, and the title
  grows as before, until the app first calls `gfx_topbar_status()`; the title then takes its text's
  width at most (up to what the actions leave) and the slot the rest.
- **`void gfx_focus_room(lv_obj_t *obj)`**: lets a container draw its children's focus ring (2 to 5 px
  outside them) without clipping. `gfx_topbar()` and `gfx_dialog_buttons()` use it; call it on your own
  rows and button bars that are exactly as tall as their buttons. Not for a container that scrolls.
- **Button matrix items** are at least `GFX_CHIP_H` (48 px) high: the theme sets `min_height` on the
  matrix, because LVGL sizes items as the matrix's height divided by its rows. That is exact for one
  row; for r rows the app still sets a height of at least `r * 48 + (r - 1) * 8`. The on-screen keyboard
  keeps its own sizing.
- **A disabled chip** (`GFX_BTN_CHIP`), button matrix item, or button matrix as a whole
  (`lv_obj_add_state(m, LV_STATE_DISABLED)`) is a `LINE` outline without a fill and `MUTED` text, on the screen and
  on a card; the chosen one has an `EDGE` outline. No dimming in the app. Other disabled buttons stay `CARD_HI` with
  `MUTED` text.

Screen frame, rows of choices and status lines (from the review of the first three apps; apply to every
app; one visible change to existing layouts: `GFX_TOP_H` is 72, not 68, and the header's buttons start
16 px from the top instead of being centred in 68):

```
y   0..72    header: gfx_topbar(). Buttons 56 high start at y = 16 (GFX_MARGIN); title and status centred on them
y  72..88    gap (GFX_MARGIN)
y  88..704   content: gfx_body(). x = 24..1256 (GFX_PAD from each side)
y 704..720   bottom margin: 16 (GFX_MARGIN), the same as the top
```

- `lv_obj_t *gfx_body(lv_obj_t *screen)`: a transparent, non-scrolling container, no padding or
  border, at (24, 88), `screen` width less 48 by `screen` height less 104 (on 1280x720: 24,88 to
  1256,704). The size is read from `screen`, so a rotated screen gets its own. Build every screen as
  `gfx_topbar(screen, ...)` then `gfx_body(screen)`; put columns in the body (flex row, `GFX_GAP`
  between) and let every column's last card or list row end on its bottom line: cards stretch with
  `lv_obj_set_flex_grow`. For two columns give one a fixed width and let the other grow: LVGL's
  flex grow with unequal ratios can leave the last pixel of the row empty. `gfx_dialog` is unaffected
  (it sits on `lv_layer_top()` and uses neither the header nor the body).
- `lv_obj_t *gfx_chip_row(lv_obj_t *parent)`: a full-width, transparent flex row, gap 8, as high as
  its content. Every child made in it gets flex grow 1, so the chips share the width equally (within
  one pixel; the row is filled to both edges). Add chips with `gfx_button(row, text, GFX_BTN_CHIP, cb,
  user)`; do not set a width on them. `gfx_style_button()` on a chip already in the row keeps the grow.
- `lv_obj_t *gfx_status_line(lv_obj_t *parent)` and `void gfx_status_set(lv_obj_t *line,
  gfx_status_kind_t kind, const char *text)`: the "Ping finished." or "24 items" line, the last line of
  the column it belongs to: a full-width label, right-aligned, `GFX_F_SM`, one line ending in "..."
  when too long. Kinds `GFX_ST_MUTED`, `GFX_ST_OK`, `GFX_ST_WARN`, `GFX_ST_INFO`, `GFX_ST_BAD` set
  the text colour to `GFX_C_MUTED`, `_OK`, `_WARN`, `_INFO`, `_BAD`. Red text only on `GFX_C_BG` or
  `GFX_C_CARD`.
- **Text room.** Every `gfx_button` kind has at least 18 px of padding each side of its text (26 for a
  button, 18 for a chip: `GFX_BTN_PAD_X`, `GFX_CHIP_PAD_X`). An app must not set a width narrower than
  the text plus that padding.

List rows (v0.30.0): every list looks like the launcher's. Two visible changes to existing lists:
`gfx_row_button()` rows and the theme's `lv_list` rows become the launcher's compact rows, and
`gfx_list()` puts 10 px between rows instead of 8.

| Row | Looks like | Size | Make it with |
|---|---|---|---|
| Standard | the Library in list mode | 84 high, 52 px icon tile, title over a second line, value or chevron, optional 52 px row action | `gfx_list_row()` |
| Compact | the Storage page | 64 high, optional 22 px colour marker, title, value | `gfx_row_button()`, `gfx_row_marker()`, or `lv_list` |

- Rows are `GFX_C_CARD` on the screen and `GFX_C_CARD_HI` on a card, radius 14, 10 px apart in a
  `gfx_list()`. `LV_STATE_CHECKED` marks the chosen row amber.
- `gfx_list_row(parent, icon, title, detail, value, cb, user)`: `icon` `""` shows the title's initials in
  `gfx_app_color(title)`, a symbol shows the symbol, NULL shows no tile. `gfx_row_icon(row, icon, color,
  fresh)` changes the tile; `fresh` gives the launcher's "new" tile (dark, with a 3 px edge in the colour).
  `gfx_row_action(row, symbol, cb, user)` adds the square "more" button. `gfx_list_row_set()` changes the
  texts of a live row, for a page of rows reused.
- The whole row is one keyboard stop, and its row action is a second stop.

`test_apps/theme_gallery` shows both rows on a Tab5 for device checks, next to the launcher's Library
and Storage page.

 `tests/host/test_theme.c` renders every styled widget in every state to a PNG (set
`THEME_GALLERY_DIR` to keep it) and checks the contrast pairs.

Pages the Tab5 serves to a browser take the same look: `SN_WEB_CSS` in
`sapp_core/include/sn_web_style.h` (tokens as CSS variables, buttons, fields, cards, tables) is what
`sapp_remote/page/app.css` and `sapp_mirror/page.html` carry, and the test checks that their tokens
equal the `GFX_C_*` values. How a page uses it, and the class list: [sapp_core/web/README.md](sapp_core/web/README.md).

## Video window

`sapp_gfx`'s video window shows pictures (camera feeds, decoded video) without LVGL drawing them:
`gfx_video_show()` has the pixel-processing accelerator (PPA) scale each picture to fit, turn it
to the panel's portrait scan and convert YUV to RGB, all in one pass straight into the back frame
buffer, which is then swapped. A full-screen image redrawn by LVGL took about 150 ms a picture
(about 5 a second at best, with the UI task busy most of a core); here it is the accelerator's time
alone, and the calling task sleeps meanwhile.

```c
gfx_video_open(0, HDR_H, 1280, 720 - HDR_H);      /* the picture area under a header */
gfx_video_pic_t pic = {.data = yuv, .fmt = GFX_VIDEO_YUV420, .w = 640, .h = 360};
if (gfx_video_show(&pic) != ESP_OK) {
    /* stepped aside (a dialog is up) or no window: show it the LVGL way, as before */
}
gfx_video_close();                               /* LVGL draws the place again */
```

- **Formats:** RGB565 (as the JPEG decoder gives it), RGB888, and the P4's own YUV 4:2:0 layout
  (the JPEG decoder's and the PPA's: even rows U Y Y, odd rows V Y Y per two pixels; an I420
  picture from a software H.264 decoder is repacked into it). Limited or full range, BT.601 or
  BT.709. A part of the picture (`x, y, w, h`) and a row length (`stride`) can be given.
- **Fit:** the largest scale in steps of 1/16 that fits, centred, with black bars filled once per
  frame buffer (or `GFX_VIDEO_FILL`: cover the window, cropping the edges). A block shape that
  would stall the accelerator (hardware bug DIG-734) is avoided by trimming a few pixels at its
  edges (`vid_geom.c`, host tests in `tests/host/test_vid_geom.c`).
- **LVGL keeps running:** touch, the Tab5 Keyboard (Esc still presses the control marked with
  `gfx_kbd_mark_escape()`) and everything outside the window. Anything LVGL draws inside the
  window on the screen itself is not shown while pictures are, and LVGL does not render there.
  An LVGL change outside the window goes out with the next picture (within 80 ms otherwise).
- **It steps aside by itself** while something visible on `lv_layer_top()` overlaps the window
  (a dialog, a menu, an on-screen keyboard), while another screen is loaded, and during
  `gfx_pause()`; `gfx_video_show()` returns `ESP_ERR_INVALID_STATE` then, and the app shows its
  picture the LVGL way (an `lv_image`) until a picture goes through again.
- **Under a full-screen header it keeps playing** ([Full-screen views](#full-screen-views)): the
  window shows pictures below the header's rows, in the same place and size with their top rows
  left out (`vid_crop_top()`), and the `video` command shows `under_header=`.
- Console: `video` (state, the last picture's geometry, frames, fps, accelerator and wait times;
  `video reset`), and `video demo [s] [fmt] [w h] [fill]` (a moving test picture full screen).
- **Measured** (2026-12-04, both bench Tab5s, ESP-IDF 6.1 and 5.4.1; accelerator time per picture
  and pictures a second, full screen): 640x360 YUV 14-15 ms (62-68), 640x360 RGB888 16 ms (59),
  1280x720 RGB565 42 ms (23), 1280x720 YUV 44 ms (22), 1920x1080 RGB565 89 ms (11). The time
  grows with the picture's size. LVGL keeps refreshing around the window meanwhile.
- `test_apps/video_probe` is the device test (`test_video.sh`): a header around the window,
  pictures in each format, a dialog over it, Esc, and the frame rates.

## Full-screen views

A view whose picture fills the screen (a game, a video, a mirror, one camera) has no header, so the picture stays
clear. Its way out is the standard header, shown on demand (Josh, 2026-12-13: "a tap shows the header for a few
seconds"; Sentinel-Tab5 `docs/design/ui.md`, "Full-screen views"). `gfx_fullscreen_bar()` in `sapp_gfx`
(`fullscreen.c`, since v0.31.0) does it:

```c
lv_obj_t *view = lv_obj_create(scr);              /* the picture: the whole screen */
lv_obj_remove_style_all(view);
lv_obj_set_size(view, GFX_W, GFX_H);
lv_obj_t *actions;
lv_obj_t *bar = gfx_fullscreen_bar(view, cam_name, &actions, on_back_to_grid, NULL);
gfx_button(actions, "Snapshot", GFX_BTN_NORMAL, on_snapshot, NULL);   /* optional; Return stays right-most */
gfx_video_open(0, 0, GFX_W, GFX_H);
```

- **A tap on the picture, or the first Esc,** slides the header (`gfx_topbar()`, on `lv_layer_top()`) down over the
  top 72 px. Return to Sentinel (`gfx_return_button()` with your `leave_cb`) is its right-most button and has the
  keyboard focus.
- **A second Esc, Enter, or a tap on Return to Sentinel leaves.** `leave_cb` NULL calls
  `sapp_return_to_launcher()`; pass your own to save or ask first. Where the second Esc goes in a view reached from
  another screen (a camera from the grid, a game from the library) is still open (Sentinel-Tab5 `docs/design/ui.md`,
  "Open: full-screen views").
- **Any other key, a tap on the picture, or 3 s with no touch and no key** (`GFX_FULLSCREEN_MS`;
  `gfx_fullscreen_timeout()` changes it) hide the header. The key that hides it is used up. Tab and the arrows move
  between the header's buttons and keep it up. A header button hides the header before its own action runs.
- **Raw-key slots.** While the header shows, each of its buttons takes one of `gfx_kbd_set_raw()`'s eight slots,
  Return to Sentinel first. With a view's own raw keys, that leaves room for six app buttons. Past that, a
  button gets no raw keys, and the console logs it once.
- **The view** is made clickable and marked with `gfx_kbd_mark_escape()`. An app that reads keys on it
  (`gfx_kbd_set_raw()`) returns false for Esc, so that Esc reaches it. The header is deleted with the view.
- **With the video window,** the picture keeps playing under the header. While it shows, the window shows pictures
  only below its 80 rows (the 72 px header and the 8 it keeps below it for its buttons' focus rings), in the same
  place and size, with their top rows left out. `gfx_video_show()` goes on returning `ESP_OK`, so the app changes
  nothing. A window with fewer than 16 rows below the header steps aside instead, as for a dialog ([Video
  window](#video-window)).
- **The focus ring** shows on Return to Sentinel (or the focused header button) whenever the header shows, from a
  tap too: `kbd.c` hides its own ring after a touch, and the header is where the keyboard is.
- **With LVGL paused** (`gfx_pause(true)`, the app draws the panel and reads touch and keys itself): on a tap or Esc,
  call `gfx_fullscreen_peek(bar)` with `gfx_lock()` held. `gfx_fullscreen_on_change(bar, cb, user)` calls
  `cb(true, user)` before the header shows: stop drawing, then `gfx_pause(false)`. It calls `cb(false, user)` after
  the header hides: set a flag, and the drawing task calls `gfx_pause(true)` and draws again. The callback runs on
  the task that showed or hid the header: yours for peek and hide, the UI task for a tap, a key or the timeout. A
  finger still down when the header shows doesn't count as a tap on the picture when it lifts. LVGL shows the
  view's screen while the header is up, so give it the last picture or a dark background.
- **Per view, two switches** (the defaults follow Josh's rule; the two questions are open on the dashboard,
  items `fullscreen-second-esc` and `fullscreen-touch-input`):
  - `gfx_fullscreen_touch(bar, GFX_FS_TOUCH_ANY | GFX_FS_TOUCH_TOP | GFX_FS_TOUCH_TWO)` sets which touches show
    the header where taps are input: any tap (the default), a tap in the top 24 px, or a two-finger tap (seen only
    by a view that reads touch itself: ask `gfx_fullscreen_touch_peeks(bar, x, y, fingers)`, then peek). Esc always
    shows it.
  - `gfx_fullscreen_focus(bar, back)` focuses the view's own Back (marked with `gfx_kbd_mark_escape()`) instead of
    Return to Sentinel, so Esc, Esc goes back to the previous screen. The default is Return to Sentinel: Esc, Esc
    leaves the app.
- `gfx_fullscreen_button_stay(btn, true)` keeps the header up when that button is pressed (Prev and Next stepping
  through cameras): its action runs and the 3 s start again. Other buttons hide the header before their action.
- `gfx_fullscreen_shown()`, `gfx_fullscreen_hide()`. Host tests: `tests/host/test_fullscreen.c` (Esc, Enter, taps,
  other keys, the timeout, an app button, peek with a finger down, a view not in front, the screen as the view,
  deleting the view, the default way out). Device test: `test_apps/video_probe`'s `vfull on|paused|off` and `vpeek`
  (`test_video.sh`).

## Audio

`tab5_audio` runs the Tab5's ES8388 codec (speaker and 3.5 mm jack) and ES7210 microphone ADC on
I2S port 1 in full duplex, through Espressif's esp_codec_dev (Apache-2.0, from the registry):
`audio_init(48000)`, then `audio_write()` with interleaved stereo frames and `audio_read()` with
four-channel frames (left microphone, echo reference, right microphone, headset microphone).
Reads and writes go to the I2S channels directly, with timeouts, and never wait for each other.

- It starts muted with the speaker amplifier off: an app sets `audio_set_volume()` and
  `audio_speaker(true)` itself. `audio_speaker(false)` leaves sound on the headphone jack only.
- **Output only:** `audio_init_output()`, or `audio_tone()` alone, starts the speaker side without the microphones
  (no receive DMA, no ES7210), about 24 KB of internal memory less. `audio_ready()` then stays false and
  `audio_output_ready()` is true; `audio_init()` later replaces it with both directions.
- `audio_tone(hz, ms)` plays a short sine tone (an alert, a key click) in the left channel, at the volume set. It
  fades in and out, and switches the speaker amplifier on only while it plays. It blocks for the tone plus about
  110 ms. Host tests: `tests/host/test_audio_tone.c` (the samples) and `test_audio_stop.c` (the amplifier and a stop
  in the middle).
- `audio_headphones()` reads the jack's detect line (IO expander E1.P7); `audio_hp_detect_raw()`
  gives the level as read.
- I2S DMA keeps running through the CPU-only reset of `esp_restart()` on the P4, and the ES8388
  keeps its registers: `audio_init()` registers `audio_stop()` as a shutdown handler.
- `test_apps/av_probe` is the device test (`test_av.sh`): an acoustic loopback from the speaker
  into the microphones, volume, mute, speaker off and a rate change.

## Camera

`tab5_camera` streams the Tab5's SC202CS (sold as SC2356, on the screen side) at 1280 x 720 and
30 fps through Espressif's esp_video (V4L2 on MIPI-CSI, with the ISP's auto exposure and white
balance), as RGB565, UYVY (the ISP's own YUV 4:2:2) or RGB888. `camera_open()` resets the sensor (E1.P6), waits until it
answers on the system I2C bus (0x36) and starts esp_video; the sensor module has its own clock. A capture task keeps the newest frame: `camera_get()` hands it out until
`camera_put()`, and older frames are given back to the driver unseen (`skipped` in
`camera_status()`). `camera_to_grey()` makes a grey picture, optionally scaled down, for code
reading and motion detection.

- **Two repairs of the camera stack** (`cam_fix.c`, put in with the linker's `--wrap`, so ESP-IDF and esp_video stay
  unmodified). Apps need nothing for them.
  - With the display's interrupt cache safe (below), the camera's frame interrupt also runs while a flash operation has
    the cache off, but esp_video 2.6.0's part of it reads a table in flash and buffer lists in PSRAM. When those were
    not in the L1 cache, the core never came back. Such a frame now waits for the end of the flash operation: a task
    handles it.
  - The DMA stands still meanwhile. When it starts again more than about 14 ms after the end of a frame, the sensor has
    begun the next one. That one arrives with its first 4 rows only and is dropped (`cut` in `camera_status()`); the one
    after it is whole. The capture task tells them by a mark near the end of each buffer that the DMA did not overwrite.
  - A color matrix with an element beyond the ISP's limit (4; 16 from chip revision 3) is scaled down as a whole: white
    stays white, the picture gets darker. ESP-IDF refuses such a matrix, esp_video keeps it, and the camera then did not
    start again until the app restarted. The sensor's tuning table reaches 4.5 in warm light, and the blue gain of the
    white balance comes on top.
  - The wrappers depend on what ESP-IDF and esp_video call. When the CSI driver's DMA callback is not found,
    `cam_fix` logs an error at `camera_open()`; the build of `test_apps/build_all` fails when nothing calls one of the
    four functions any more.
  - `camera_fix.h` has counters and switches for device tests; `test_apps/camera_flash_stress` uses them.
- An app adds the `CONFIG_CAMERA_SC202CS*` and `CONFIG_ESP_VIDEO_*` lines of
  `test_apps/build_all/sdkconfig.defaults`.
- The CSI PHY shares LDO channel 3 (2.5 V) with the display; the camera takes it too, so it also
  works with the display off.
- `camera_close()` takes about 75 ms and leaves no task and no memory behind (until v0.42.0: 535 ms, and a sleeping task with 4,352 bytes of internal memory each time).
- `camera_open()` and `camera_close()` do their work on a short task pinned to the core of the
  display's DMA interrupt (`board_display_dma_core()`, core 0 without a display). ESP-IDF gives
  all DW-GDMA channels one interrupt and adds a channel to it only from that interrupt's core:
  from a task on the other core the stream failed to start (`dw-gdma: alloc interrupt failed`).
- With `CONFIG_LCD_DSI_ISR_CACHE_SAFE` (or its old name `CONFIG_LCD_DSI_ISR_IRAM_SAFE`), which
  makes the DW-GDMA interrupt cache-safe, `tab5_camera`'s Kconfig turns on
  `CONFIG_CAM_CTLR_MIPI_CSI_ISR_CACHE_SAFE` (ESP-IDF 6). Without it the CSI controller's DMA
  callback context could land in PSRAM in an app short of internal RAM, and the stream did not
  start (`user context not in internal RAM`). An existing `sdkconfig` keeps its old value: delete
  it. ESP-IDF 5.4.1's CSI driver does not compile with its ISR IRAM-safe option, so there an app
  with the display option may hit that error.

## Barcode and QR reading

`sapp_scan` reads QR codes (and Micro QR, rMQR), Data Matrix, PDF417, Aztec and the 1D codes
(Code 128/39/93, EAN/UPC, ITF, Codabar, DataBar) with zxing-cpp 3.2.1's readers, vendored in
`sapp_scan/zxing-cpp` (Apache-2.0; `PROVENANCE.md` lists the few changes for ESP-IDF).
`scan_grey()` takes a grey picture, `scan_yuyv()` a YUYV frame's luma in place (a UYVY frame from
`address + 1`); each result has
the format's name, the text and the corners.

- zxing-cpp's decoders use C++ exceptions: an app sets `CONFIG_COMPILER_CXX_EXCEPTIONS=y`.
- The library builds as C++20 even where ESP-IDF 6.1 compiles C++ as C++26.
- Host tests (`tests/host/scan`) draw QR, Code 128 and EAN-13 codes from module patterns
  (`scan_vectors.py`) and read them back; `test_apps/av_probe` times a read on the P4 and reads
  camera frames.

- Options (Kconfig): `CONFIG_SAPP_SCAN_QR_ONLY` leaves the other readers out, `CONFIG_SAPP_SCAN_TEXT_MAX` is the longest text
  (default 512 bytes; 2960 for the fullest QR code), `CONFIG_SAPP_SCAN_WIPE` overwrites what the decoder frees, by replacing C++'s
  `new` and `delete` in the whole app. `scan_opts_t.give_up` is a function that can end the reading of QR codes early.
- `tests/host/scan/test_qr_pictures.c` reads QR codes that are turned, tilted, blurred, dark, inverted, small, or two at a time;
  `fuzz_qr.c` reads broken ones.

### A QR code from the camera: `sapp_qrscan`

`qrscan_create(parent, callback, arg)` makes an object of 640 x 360 with the camera's picture, for a dialog of the app's own. The
callback gets the texts on the UI task; when it returns true or the object is deleted, the scan is over. Made for codes that are secrets:

- **The end never holds up the screen.** The object lets go of the picture at once; a lock screen is drawn first (`lv_refr_now()`), and the
  buffers are overwritten right after it, in about 50 ms. Behind that the camera closes and the decoder ends, also in the middle of a
  picture; what it still finds is thrown away. A scan started meanwhile waits for it. Before writing to the flash, `qrscan_camera_off(ms)` waits for the camera.
- **Overwritten:** the camera's frames (`camera_set_private()`), preview, grey picture, texts, the decoder's stack, and its heap with
  `CONFIG_SAPP_SCAN_WIPE`. Not the panel's frame buffers and LVGL's draw buffers: the next refreshes write over them.
- **Screenshots** (the console's `shot`, `sapp_mirror`'s page) show a grey rectangle there: `gfx_private_area(obj)`, for any object.
- It reads three pictures at half size, then one at full size. On a Tab5 a code is found in 0.2 s (one account) to 1 s (an export of
  ten accounts); a picture without a code takes 0.6 s at half size and 2.5 s at full size. After 4 s it is given up: a sheet full of the squares in
  a QR code's corners would keep the decoder much longer.
- `CONFIG_SAPP_QRSCAN_TEST` is for test builds: the console command `qrscan` puts made-up codes in place of the camera's picture.
  A release must not have it; its image then contains "TEST BUILD: the console can put pictures".

`GFX_F_CODE` is the font for a large one-time code or clock, 48 px. With `CONFIG_SAPP_GFX_DIGITS_48` it has only the digits and the space
(5 KB instead of LVGL's 97 KB; then set `CONFIG_LV_FONT_MONTSERRAT_48=n`).

## USB barcode scanners and keyboards

`sapp_usbkbd` opens keyboards on the USB-A port (up to two, through a hub) with Espressif's USB
host HID driver (esp-usb, Apache-2.0) and turns their key reports into lines of text: a barcode
scanner in its usual keyboard mode types a code and Enter, and `usbkbd_get_line()` hands it out
with `fast` set when every key came within `usbkbd_set_max_gap_ms()` (default 30 ms) of the last,
so an app can tell a scan from a person typing. Boot-protocol and report-protocol keyboards work
(the report descriptor is checked for a keyboard collection); US layout, keypad included;
Backspace edits a line and Esc drops it. `usbkbd_set_key_cb()` gives every key as it goes down
and up. `usbkbd_inject()` types a line as if a scanner had (console commands, device tests).

- The USB host library is shared with `sapp_usbserial` and the app: whichever starts first
  installs it and runs its event loop.
- Host tests (`tests/host/test_kbdrep.c`) cover report parsing, phantom and rollover reports,
  Caps Lock, the US layout, descriptor checks and the line and speed rules.

## Motion sensor

`tab5_imu` runs the Tab5's Bosch BMI270 at 0x68 on the system I2C bus through Bosch's BMI270
Sensor API (vendored in `tab5_imu/bosch`, BSD-3-Clause, `PROVENANCE.md`). `imu_init()` loads the
sensor's configuration (8 KB over I2C) and starts the accelerometer (+/-4 g) and gyroscope
(+/-1000 deg/s) at 100 Hz; `imu_read()` gives both in g and deg/s with the sensor's temperature;
`imu_sleep()` stops them. For tilt, tamper and "has it moved" checks.

## Building and testing

History preserved from the original `sentinel-apps` monorepo.

### Supported ESP-IDF versions

Use **v6.1.1** for a new app. The supported versions are these; the launcher's
`docs/research/idf-6.1.md` has the background of the move to 6.

| ESP-IDF | What uses it |
|---|---|
| **6.1.1** | New app releases (on 2026-12-28 some apps still build with 6.1). CI builds every component (`test_apps/build_all`), the theme gallery, the card-less link check (`test_apps/wraps`) and the Thread host with it. The C5 `thread-rcp` images are built and released with it |
| 6.1 | The C5 radio service and Zigbee images are built and released with it (CI builds them the same way), and CI builds the Thread host with it |
| 5.4.1 | Apps that have not moved to 6. CI builds every component and `test_apps/wraps` with it. `sapp_thread`'s OpenThread host needs 6.1 or later |

6.1.0 can crash in its SPI driver when internal memory is short ([tab5_board](tab5_board/README.md)),
so release apps with 6.1.1. An app on ESP-IDF 6 needs `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`: the
Tab5's P4 is revision v1.x.

CI also runs the host unit tests (`tests/host`) on each pull request. Locally:
`cd test_apps/build_all && idf.py build`;
`cmake -S tests/host -B build/host && cmake --build build/host && ctest --test-dir build/host`.

Releases: tag `vX.Y.Z` on `main` and add its notes as `docs/releases/vX.Y.Z.md`, with the title on
the first line. The Release workflow publishes the GitHub release once both are on GitHub, in
either order.

## License

Dual-licensed: [PolyForm Noncommercial 1.0.0](LICENSE) for noncommercial use, and a commercial license
with each Sentinel device. Third-party parts keep their own licenses. See [LICENSING.md](LICENSING.md).
