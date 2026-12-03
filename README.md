# Sentinel components

Shared ESP-IDF components for the Sentinel M5Stack Tab5 apps (apps started by the Sentinel
launcher, `sentinel-bootloader`). Each app repo consumes this as a **git submodule** and points
its `EXTRA_COMPONENT_DIRS` at it.

| Component | What |
|---|---|
| `tab5_board/` | Tab5 board support: IO expanders, panel, touch, keyboard, SD, battery, RTC |
| `sapp_core/` | App lifecycle, console, settings, app password, crash log, SD-card settings import |
| `sapp_gfx/` | LVGL on the Tab5 panel; screenshot and input-injection commands |
| `sapp_net/` | Wi-Fi through the ESP32-C6 (esp_hosted), USB Ethernet, network console, mDNS |
| `sapp_usbhid/` | USB-C as a keyboard and mouse (TinyUSB), CDC console, mouse jiggler |
| `tc358743/` | HDMI-to-CSI bridge support (KVM) |
| `usb_host_uvc/` | Espressif's UVC driver, patched for bulk capture dongles (KVM) |

History preserved from the original `sentinel-apps` monorepo. Built with ESP-IDF **v5.4.1**.

CI builds every component into one Tab5 image (`test_apps/build_all`, the apps' shared settings)
and runs the host unit tests (`tests/host`) on each pull request. Locally: `cd test_apps/build_all && idf.py build`;
`cmake -S tests/host -B build/host && cmake --build build/host && ctest --test-dir build/host`.

## License

Dual-licensed: [PolyForm Noncommercial 1.0.0](LICENSE) for noncommercial use, and a commercial licence
with each Sentinel device. Third-party parts keep their own licences. See [LICENSING.md](LICENSING.md).
