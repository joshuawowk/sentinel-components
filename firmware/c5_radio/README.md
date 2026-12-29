# C5 radio service

Sentinel's own firmware for the ESP32-C5 (ClickUp "C5 radio service"). Tab5 apps reach it through
`sapp_radio` over the Sentinel radio protocol (`../../sapp_radio/shared/srp.h`); the repository
README's "C5 radio service" section describes the protocol and the link.

Version 0.1.0 began on 2026-12-03 with the service core (hello, ping, status, link rate, restart, region and mode). The
802.15.4, Wi-Fi and ESP-NOW modes and the CC1101 and nRF24 modules followed (2026-12-03 and 2026-12-04), then on 2026-12-04 the FPV video mode
(receive only, in the shipped images since v0.22.0) and on 2026-12-05 the BLE mode. The BLE mode is in the shipped images since
v0.23.0, without the mesh provisioner (`sdkconfig.mesh` adds it; since v0.25.0 a second image, `sentinel-radio-mesh`, ships it,
and its hello sets `SRP_CAP_BLE_MESH`) and with the Bluetooth controller's code in flash, so that the FPV mode still has its
heap on the UART image.

Hardware status, from the release notes (newest test of the radio image 2026-12-07; re-derive with
`grep -n -i tested ../../docs/releases/*.md`): on a Tab5 with the Waveshare C5 kit on USB-A (`uart` image) the FPV, BLE and
Bluetooth Mesh modes ran from apps, and the Wi-Fi, 802.15.4 and ESP-NOW modes each started, on 2026-12-06 and 2026-12-07
([v0.22.0](../../docs/releases/v0.22.0.md), [v0.23.0](../../docs/releases/v0.23.0.md),
[v0.25.0](../../docs/releases/v0.25.0.md)); the Wi-Fi bridge ran as sapp_net's second radio on 2026-12-05
([v0.21.0](../../docs/releases/v0.21.0.md)). On a XIAO ESP32-C5 over USB, driven from a PC, the core and the 802.15.4 mode
ran on 2026-12-03 ([v0.14.0](../../docs/releases/v0.14.0.md)), and the Wi-Fi, 802.15.4, BLE and ESP-NOW modes each started
and did one action on 2026-12-07 (v0.23.0). Not recorded as run: ESP-NOW with another device, the CC1101 and nRF24 modules,
a `usb` image on a Tab5's USB-A port, and the M-Bus wiring from a Tab5.

## Layout

| File | What |
|---|---|
| `main/svc.c`, `svc.h` | The service core: parses requests, answers them, sends events, reverts link rates. Plain C, tested on the PC by `tests/host/test_radio_link.c` |
| `main/main.c` | The link (UART, or USB-Serial-JTAG on the bench) and the chip: MAC, heap, restart |
| `main/Kconfig.projbuild` | Menu "C5 radio service": the link, UART pins, fastest rate |
| `sdkconfig.defaults` | Target esp32c5, 8 MB flash; the log on the C5's USB port, so the UART carries only the protocol; the FPV mode (since v0.22.0) and Bluetooth with the BLE mode (since v0.23.0, the controller's code in flash), so every build includes both |
| `partitions.csv` | NVS, PHY data and one 3 MB app, for all the radio modes together |
| `sdkconfig.fpv` | The FPV video mode's one line, `CONFIG_C5R_MODE_FPV=y`. `sdkconfig.defaults` has it since v0.22.0, so every build includes the mode; the file stays for the old command. (`sdkconfig.ble` is gone: its options moved into `sdkconfig.defaults` in v0.23.0, and a build command that still names it must drop it) |
| `sdkconfig.mesh` | The Bluetooth Mesh provisioner in the BLE mode (ESP-BLE-MESH options; `C5R_MODE_BLE_MESH` follows). Not in the stock images since v0.23.0: it costs every mode about 14 KB of heap. Since v0.25.0 each release also ships it as the second C5 image `sentinel-radio-mesh` (`c5-radio-mesh-uart.bin`, and `c5-radio-mesh-usb.bin` with `sdkconfig.bench`), which an app asks for with `CONFIG_SAPP_RADIO_IMAGE="sentinel-radio-mesh"`; hello then reports `SRP_CAP_BLE_MESH` (bit 7), set in `main/mode_ble.c` when `C5R_MODE_BLE_MESH` is on, and since v0.31.0 also `SRP_CAP_MESH_MODELS` (bit 13: subscription lists, Health fault test and clear, and current faults as `MESH_MSG` op 8). To build it yourself, add it after `sdkconfig.defaults` (and before `sdkconfig.bench` for the USB build) for the IoT setup app's mesh features |
| `sdkconfig.bench` | USB build: the protocol on the C5's USB port, the log on UART0. For a PC on the bench, or the Tab5's USB-A port (`RADIO_LINK_USB`) |
| `main/modes.h`, `modes.c` | Where radio modes and SPI modules plug in; tested by `tests/host/test_c5_modes.c` |
| `main/modes_table.c` | The modes and modules built in, one line each |
| `main/mode_espnow.c`, `Kconfig.mode_espnow` | ESP-NOW mode: a plain pipe for raw ESP-NOW frames on one channel (send, receive with an optional prefix filter, counters); types 0x40-0x43. The C5 holds no keys: the peers encrypt their own payloads. Codec: `sapp_radio/shared/srp_espnow.[ch]`; Tab5 calls: `sapp_radio/radio_espnow.c`; test: `tests/host/test_srp_espnow.c` |
| `main/mode_fpv.c`, `Kconfig.mode_fpv` | FPV video mode, receive only: listens on one channel for an ESP32 camera FPV air unit (hx-esp32-cam-fpv raw broadcast, packet version 5), restores lost packets with the erasure code, and sends the newest whole JPEG frame the link can carry on to the Tab5; also a passive channel search. Types 0x80-0x84. On in every build since v0.22.0 (`CONFIG_C5R_MODE_FPV=y` in `sdkconfig.defaults`, +14 KB of the 3 MB app); `Kconfig.mode_fpv` itself still defaults to off. Codecs: `sapp_radio/shared/fpv_air.[ch]`, `srp_fpv.[ch]`; Tab5 calls: `sapp_radio/radio_fpv.c`; tests: `tests/host/test_fpv_air.c`, `test_srp_fpv.c` |
| `main/mode_ble.c`, `Kconfig.mode_ble` | BLE mode: a Bluetooth LE central on NimBLE (scan, one connection, discovery, read, write, notifications) and a Bluetooth Mesh provisioner (ESP-BLE-MESH: provision, configure, OnOff and Health messages; the network kept in NVS); types 0x30-0x3F. Codec: `sapp_radio/shared/srp_ble.[ch]`; Tab5 calls: `sapp_radio/radio_ble.c`; test: `tests/host/test_srp_ble.c`. On in every build since v0.23.0: Bluetooth and the NimBLE options are in `sdkconfig.defaults` (`C5R_MODE_BLE` follows them); the mesh only with `sdkconfig.mesh` (`C5R_MODE_BLE_MESH` follows it). The mode starts the Bluetooth controller and the NimBLE host only when the Tab5 asks for it and stops both when it ends, but its code and static RAM stay in the image: with the controller's code in flash the other modes have about 3.5 KB less heap than in v0.22.0 (sizes and heap per mode in the v0.23.0 release notes) |
| `main/spibus.c`, `Kconfig.mod_spibus` | The modules' shared SPI bus (SPI2: SCK 6, MOSI 7, MISO 2) |
| `main/mod_cc1101.c`, `Kconfig.mod_cc1101` | CC1101 module (E07-433M20S): CS 3, GDO0 4, optional TX_EN/RX_EN; types 0x50-0x57 |
| `main/mod_nrf24.c`, `Kconfig.mod_nrf24` | nRF24 module (E01-2G4M27SX): CSN 3, CE 4, IRQ not wired; types 0x58-0x5F (0x5F: ESB link with acknowledgement payloads, for a Crazyflie and other ESB devices). Skips its probe when the CC1101 answered on the same CS |

## Adding a radio mode or module

A **mode** uses the C5's own radio: 802.15.4, OpenThread RCP, Wi-Fi, BLE or ESP-NOW. One runs at a
time; `SRP_T_SET_MODE` stops the running mode and starts the next, and after any error the C5 is
idle. A **module** is a chip on the C5's SPI bus (CC1101, nRF24, SX1262, LR2021). It works beside
any mode, is probed at boot, and is offered only when it answers.

1. **Files.** Put the code in `main/mode_<name>.c` or `main/mod_<name>.c`, which the build picks up
   (run `idf.py reconfigure` after adding one), and its options in `main/Kconfig.mode_<name>` or
   `main/Kconfig.mod_<name>`, which the "C5 radio service" menu picks up. Define one
   `c5r_mode_t` or `c5r_module_t` (`modes.h`) and add it to `modes_table.c` under its Kconfig
   option. Leave `svc.c`, `svc.h`, `main.c` and the link code alone; changes there go through the
   service core's owner.
2. **Message types.** Take them from the range in `srp_msg.h`: 0x10 802.15.4, 0x20 Wi-Fi, 0x30 BLE,
   0x40 ESP-NOW, 0x50 CC1101, 0x58 nRF24, 0x60 LoRa, 0x80 FPV video. Document each request, reply and event
   payload there, little-endian. A payload may only grow at the end. Events use the same types
   with `SRP_F_EVENT`. The protocol version changes only with the service core.
3. **Lifecycle.** `init()` registers the message types with `svc_register()` once at boot (for a
   module, only after `probe()` found the chip, so an absent module's types answer
   `SRP_ERR_UNKNOWN`). `start()` returns `SRP_OK`, or an `srp_err_t` after undoing what it started.
   `stop()` frees everything `start()` took, so the next mode has the heap and the radio.
4. **Errors.** A mode's handler answers `SRP_ERR_MODE` unless `c5r_mode_running()` says its mode
   runs. A module that stops answering gets `SRP_ERR_NO_MODULE`. `svc_err_text()` adds a reason.
5. **Timing.** Handlers run on the link task: answer within about 100 ms (the Tab5 waits 500 ms
   for most replies). Longer work runs on the mode's own task, and what the radio receives goes
   to the Tab5 with `svc_event()`, which any task may call. Handlers and `set_mode` run without
   the link's lock, so they may send events too.
6. **Transmitting.** Check `s->region` before sending, with the shared rules:
   `srp_cc_tx_check()` (CC1101), `srp_nrf_tx_check()` (nRF24), `srp_espnow_channel_ok()`
   (ESP-NOW) and the Wi-Fi and 802.15.4 power caps. They keep US/Canada within FCC Part 15 and
   ISED limits. A transmitting job is checked under one region and ends when the region changes.
   Licensed Laboratory lifts the limits; it is never offered on a sold unit. The C5 refuses it
   when SET_REGION carries the sold flag, and after it has seen that flag once, until it
   restarts. The lock is advisory: the C5 keeps no sold state of its own and trusts the Tab5.
7. **Pins.** Kconfig options in the module's own file, defaulting to Sentinel's C5 wiring (raw
   ESP32-C5 GPIO numbers): SPI2, shared with the C5's SD card, on SCK 6, MOSI 7 and MISO 2 (the
   card's CS, GPIO10, is held high when this firmware starts the bus); the
   nRF24 on CSN 3 and CE 4 (IRQ not wired, so poll); the CC1101 on CS 3 and GDO0 4 (GDO2 not
   wired). Today's board gives both modules the same two lines, so only one is fitted at a time
   and the other's probe fails; the carrier board (M4) gives each its own.
8. **Both ends.** Payload codecs used by the C5 and the Tab5 go in `sapp_radio/shared/srp_<x>.c`
   (plain C), with host tests in `tests/host`. The Tab5's typed calls go in
   `sapp_radio/radio_<x>.c` and `include/sapp_radio_<x>.h`, on top of `radio_call()` and
   `radio_on_event()`.
9. **Pull requests.** One per mode or module, from `main`, with CI green. Leave version numbers
   alone; they change at release.

## Build and flash

```sh
idf.py build                       # the target, esp32c5, comes from sdkconfig.defaults
idf.py -p /dev/ttyACM0 flash       # the C5's USB port
```

The UART defaults to UART0 on the C5's default pins, at 115200 bit/s until the Tab5 asks for
more. Other pins: `idf.py menuconfig`, menu "C5 radio service".

## Bench test without a Tab5, and the Tab5's USB-A port

The bench build carries the protocol on the C5's USB port, so a PC can test the firmware with
`tools/srp.py` from this repository. The same image serves a C5 plugged into the Tab5's USB-A
port, for apps whose `sapp_radio` link is `RADIO_LINK_USB`:

```sh
idf.py -B build-bench -D SDKCONFIG=build-bench/sdkconfig \
    -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.bench" build
idf.py -B build-bench -p /dev/ttyACM0 flash
../../tools/srp.py --port /dev/ttyACM0 hello
../../tools/srp.py --port /dev/ttyACM0 ping 100 2048
../../tools/srp.py --port /dev/ttyACM0 stat
```
