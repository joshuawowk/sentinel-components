# Sentinel components

Shared ESP-IDF components for the [Sentinel](https://github.com/joshuawowk/sentinel-bootloader)
M5Stack Tab5 apps. Each app repo (e.g. [sentinel-div](https://github.com/joshuawowk/sentinel-div))
consumes this as a **git submodule** and points its `EXTRA_COMPONENT_DIRS` at it.

| Component | What |
|---|---|
| `tab5_board/` | Tab5 board support: IO expanders, panel, touch, keyboard, SD, battery, RTC |
| `sapp_core/` | App lifecycle, console, settings, app password, crash log, SD-card settings import |
| `sapp_gfx/` | LVGL on the Tab5 panel; screenshot and input-injection commands |
| `sapp_net/` | Wi-Fi through the ESP32-C6 (esp_hosted), USB Ethernet, network console, mDNS |
| `tc358743/` | HDMI-to-CSI bridge support (KVM) |
| `usb_host_uvc/` | Espressif's UVC driver, patched for bulk capture dongles (KVM) |

History preserved from the original `sentinel-apps` monorepo. Built with ESP-IDF **v5.4.1**.
