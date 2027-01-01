# Licensing

sentinel-components is **dual-licensed**.

| You are | Your license |
|---|---|
| Using it for yourself, a hobby, study, research, a school, a charity or another noncommercial purpose | [PolyForm Noncommercial 1.0.0](LICENSE), free |
| The owner of a Sentinel device you bought | The [Sentinel Device Commercial License](COMMERCIAL-LICENSE.md) for that device |
| Anyone else who wants commercial use | A commercial license from Joshua Wowk. For now, ask by opening an issue titled "Commercial license request" at <https://github.com/joshuawowk/sentinel-components/issues> (interim contact; see the note below). |

> **Interim contact.** A dedicated licensing email address will replace the GitHub Issues link
> above. Issues are public, so leave confidential details out of the request; the reply will
> move the conversation to a private channel.

## The public license

[PolyForm Noncommercial 1.0.0](LICENSE): use, change and share the software for any
noncommercial purpose. Commercial use is not allowed under it. Anyone who passes the software on
must pass on the license terms and this line:

    Required Notice: Copyright (c) 2026 Joshua Wowk (https://github.com/joshuawowk)

## The device license

Each Sentinel device bought from Joshua Wowk, or a reseller he has authorized, comes with a
commercial license for its owner ([COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md)).

- **Allows:** commercial use, and changing the software in any way, on that device.
- **Does not allow:** distributing, reselling or sublicensing the software or changed versions
  of it, or building competing products from it.
- **One owner, one device:** it does not pass to a later owner of the device. Selling the device
  itself is fine; the buyer gets the public license.

## Parts under other licenses

These parts are other people's work. They keep their own licenses, and neither license above
applies to them.

| Path | License | From |
|---|---|---|
| `usb_host_uvc/` | Apache-2.0 (its `LICENSE`); the Sentinel changes are marked in the source | Espressif's esp-usb |
| The driver built by `idf_fixes/esp_driver_sdmmc/` | Apache-2.0: ESP-IDF's own `esp_driver_sdmmc`, copied from ESP-IDF at build time and patched (changes marked "Sentinel fix"); `patch_sdmmc.py` holds short excerpts of it | Espressif's ESP-IDF |
| The NVS page code built by `idf_fixes/nvs_page/` | Apache-2.0: ESP-IDF's own `nvs_page.cpp`, copied from ESP-IDF at build time with one condition changed (marked "Sentinel fix"); `patch_nvs.py` holds short excerpts of it | Espressif's ESP-IDF |
| `tab5_board/panel_tables.c` | As its header says (Apache-2.0 / MIT) | M5Stack's M5Tab5-UserDemo |
| The key table `s_key_usage` in `tab5_board/keyboard.c` | MIT (the notice above the table) | M5Stack's M5Tab5-Keyboard-Internal-FW |
| `sapp_wg/wireguard/` | BSD-3-Clause (its `LICENSE`), and MIT for `crypto/refc/x25519.*`; the Sentinel changes are listed in its `PROVENANCE.md` and marked in the source | esphome-libs/wireguard and trombik/esp_wireguard |
| `tab5_imu/bosch/` | BSD-3-Clause (its `LICENSE`); see its `PROVENANCE.md` | Bosch Sensortec BMI270_SensorAPI |
| `sapp_scan/zxing-cpp/` | Apache-2.0 (its `LICENSE`); see its `PROVENANCE.md` | zxing-cpp |
| `sapp_scan/zxing-cpp/` | Apache-2.0 (its `LICENSE`); the Sentinel changes are listed in its `PROVENANCE.md` | zxing-cpp |
| `tab5_imu/bosch/` | BSD-3-Clause (its `LICENSE`), unchanged | Bosch Sensortec's BMI270 Sensor API |
| `firmware/c5_thread_rcp/main/esp_ot_rcp.c`, `esp_ot_config.h`, `Kconfig.projbuild`, `partitions.csv` and `sdkconfig.defaults` (down to the line that says Sentinel) | CC0-1.0 (the SPDX headers of the first two; the Kconfig, table and defaults files have none) | Espressif's ESP-IDF v6.1 `examples/openthread/ot_rcp`, copied unchanged; see its `README.md` |
| Third-party code built into the firmware: ESP-IDF and the components fetched from the ESP Component Registry (see `dependencies.lock` or each `idf_component.yml`) | Their own licenses: Apache-2.0, MIT, BSD, the ESPRESSIF MIT License and others | Espressif and others |

[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md) lists every third-party part that can be built into an app
image made with these components, with the notices and license texts that have to go with copies
of the image. Pass it on with any image you distribute, together with the app's own notices.

## Earlier versions

Commits up to `6a4aaa5` were published on GitHub under the MIT license on 2026-12-02. Anyone who got those versions keeps the MIT license for them; this change applies to later versions.

## Contributing

Outside contributions need the contributor terms in [CLA.md](CLA.md), so that both licenses can
keep being offered.
