# Sentinel components

Shared ESP-IDF components for the Sentinel M5Stack Tab5 apps (apps started by the Sentinel
launcher, `sentinel-bootloader`). Each app repo consumes this as a **git submodule** and points
its `EXTRA_COMPONENT_DIRS` at it.

| Component | What |
|---|---|
| `tab5_board/` | Tab5 board support: IO expanders, panel, touch, keyboard, SD, battery, RTC |
| `sapp_core/` | App lifecycle, console, settings, app password, crash log, SD-card settings import |
| `sapp_gfx/` | LVGL on the Tab5 panel: touch and the Tab5 Keyboard (A164) as LVGL input, screenshot and input-injection commands |
| `sapp_net/` | Wi-Fi through the ESP32-C6 (esp_hosted), USB Ethernet, network console, mDNS |
| `sapp_usbhid/` | USB-C as a keyboard and mouse (TinyUSB), CDC console, mouse jiggler |
| `tc358743/` | HDMI-to-CSI bridge support (KVM) |
| `usb_host_uvc/` | Espressif's UVC driver, patched for bulk capture dongles (KVM) |

## Rules for apps

- **The Tab5 Keyboard (A164) works in every app** (Josh, 2026-12-03). sapp_gfx starts it with
  `gfx_init()`: typing into text fields, arrows / Tab / Enter / Esc navigation, on-screen
  keyboards hidden while it is attached (`gfx.h` has the details). An app does not read
  `board_kbd_get()` itself while LVGL runs; it marks each dialog's way out with
  `gfx_kbd_mark_escape()`. Check typing into the app's text fields on a device before a release.
  A terminal that needs every key (Ctrl chords, Tab, Esc, function keys) registers its view with
  `gfx_kbd_set_raw()` and hands one key back as its way out, which then presses the control
  marked with `gfx_kbd_mark_escape()` as usual.
- **tab5_board holds both I2C controllers**: controller 0 is the system bus (GPIO31/32) and
  controller 1 the keyboard connector (GPIO0/1), claimed in `board_init()`. An app never opens an
  I2C bus with `i2c_port = -1` or `1`; I2C on Port.A (or anywhere else) is bit-banged. Before
  2026-12-03 an app that did so first took controller 1 and the keyboard stayed dead with nothing
  in the log; now that app's own bus fails to open instead, and `board_kbd_start()` logs why.

History preserved from the original `sentinel-apps` monorepo. Builds with ESP-IDF **v5.4.1** (what
the apps release with today) and **v6.1** (where every repo is moving; see the launcher's
`docs/research/idf-6.1.md`). An app on 6.1 needs `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`: the Tab5's
P4 is revision v1.x.

CI builds every component into one Tab5 image (`test_apps/build_all`, the apps' shared settings)
on both versions and runs the host unit tests (`tests/host`) on each pull request. Locally: `cd test_apps/build_all && idf.py build`;
`cmake -S tests/host -B build/host && cmake --build build/host && ctest --test-dir build/host`.

## License

Dual-licensed: [PolyForm Noncommercial 1.0.0](LICENSE) for noncommercial use, and a commercial licence
with each Sentinel device. Third-party parts keep their own licences. See [LICENSING.md](LICENSING.md).
