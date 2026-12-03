# C5 radio service

Sentinel's own firmware for the ESP32-C5 (ClickUp "C5 radio service"). Tab5 apps reach it through
`sapp_radio` over the Sentinel radio protocol (`../../sapp_radio/shared/srp.h`); the repository
README's "C5 radio service" section describes the protocol and the link.

State on 2026-12-03, version 0.1.0: the service core answers hello, ping, status, link rate,
restart, region and mode. It has no radio modes yet. Built with ESP-IDF v6.1; not yet run on a C5.

## Layout

| File | What |
|---|---|
| `main/svc.c`, `svc.h` | The service core: parses requests, answers them, sends events, reverts link rates. Plain C, tested on the PC by `tests/host/test_radio_link.c` |
| `main/main.c` | The link (UART, or USB-Serial-JTAG on the bench) and the chip: MAC, heap, restart |
| `main/Kconfig.projbuild` | Menu "C5 radio service": the link, UART pins, fastest rate |
| `sdkconfig.defaults` | Target esp32c5; the log on the C5's USB port, so the UART carries only the protocol |
| `sdkconfig.bench` | Bench build: the protocol on the C5's USB port, the log on UART0 |

A radio mode adds its message types with `svc_register()` (type ranges in `srp_msg.h`), starts and
stops through the platform's `set_mode`, and sends what it receives with `svc_event()` from any
task. Handlers and `set_mode` run without the link's lock, so they may send events too.

## Build and flash

```sh
idf.py build                       # the target, esp32c5, comes from sdkconfig.defaults
idf.py -p /dev/ttyACM0 flash       # the C5's USB port
```

The UART defaults to UART0 on the C5's default pins, at 115200 bit/s until the Tab5 asks for
more. Other pins: `idf.py menuconfig`, menu "C5 radio service".

## Bench test without a Tab5

The bench build carries the protocol on the C5's USB port, so a PC can test the firmware with
`tools/srp.py` from this repository:

```sh
idf.py -B build-bench -D SDKCONFIG=build-bench/sdkconfig \
    -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.bench" build
idf.py -B build-bench -p /dev/ttyACM0 flash
../../tools/srp.py --port /dev/ttyACM0 hello
../../tools/srp.py --port /dev/ttyACM0 ping 100 2048
../../tools/srp.py --port /dev/ttyACM0 stat
```
