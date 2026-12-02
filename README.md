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
| `tc358743/` | HDMI-to-CSI bridge support (KVM) |
| `usb_host_uvc/` | Espressif's UVC driver, patched for bulk capture dongles (KVM) |

History preserved from the original `sentinel-apps` monorepo. Built with ESP-IDF **v5.4.1**.

CI builds every component into one Tab5 image (`test_apps/build_all`, the apps' shared settings)
on each pull request. Locally: `cd test_apps/build_all && idf.py build`.

## License

MIT, see [LICENSE](LICENSE), except where a directory or file says otherwise:

- `usb_host_uvc/`: Espressif's UVC driver, Apache-2.0 (its own [LICENSE](usb_host_uvc/LICENSE));
  the Sentinel changes are marked in the source.
- `tab5_board/panel_tables.c`: panel init tables from M5Stack's M5Tab5-UserDemo
  (Apache-2.0 / MIT, Copyright M5Stack Technology CO LTD), as its header says.
