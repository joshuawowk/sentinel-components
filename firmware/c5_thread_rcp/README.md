# C5 Thread radio co-processor (`thread-rcp`)

An IEEE 802.15.4 radio co-processor (RCP) for the ESP32-C5: the C5 does the radio and nothing
else, and a host runs the OpenThread stack and talks to it over a UART in Spinel (OpenThread's
host protocol, HDLC-framed, a plain stream with no framing of Sentinel's). It is Espressif's stock
`ot_rcp` example, built for the C5 on ESP-IDF 6.1.1, with a small `sdkconfig` and no source changes.
Sentinel owns almost none of the code.

This is a launcher image, like the C5 radio service ([`../c5_radio`](../c5_radio/README.md)): the
launcher's companion radio firmware manager (`c5fw`, in sentinel-bootloader) writes a merged
whole-flash image to the C5, and an app asks for the image by id. The id of this one is
**`thread-rcp`**. The launcher does not list it yet: that is a later pull request. Until then an
`images.ini` entry on the SD card names it, on a unit that accepts one.

## What is copied, and from where

From ESP-IDF v6.1 (commit `fff9895c82d7`, `examples/openthread/ot_rcp`), unchanged:

| File | License |
|---|---|
| `main/esp_ot_rcp.c`, `main/esp_ot_config.h` | CC0-1.0 (their SPDX headers are kept) |
| `main/Kconfig.projbuild`, `partitions.csv` | none stated in the file; same example |
| `sdkconfig.defaults` down to the line "Sentinel: the uart image" | none stated in the file; same example |

Sentinel's own: `CMakeLists.txt` (the example's, with a header comment), `main/CMakeLists.txt`
(names the components the code includes, and leaves out the example's `idf_component.yml`, which
pulls in console components for iperf and coexistence tests that this image does not use, so the
build needs no registry download), the end of `sdkconfig.defaults`, `sdkconfig.usb`, `build.sh`.
To compare with the example: `diff -r $IDF_PATH/examples/openthread/ot_rcp/main main`.

Everything else is ESP-IDF itself, linked from the ESP-IDF install: OpenThread (BSD-3-Clause),
Mbed TLS, the PHY and 802.15.4 libraries and the rest are in
[THIRD-PARTY-NOTICES.md](../../THIRD-PARTY-NOTICES.md). That file lists, for this image, what the
linker took in.

## The two variants

The names are `c5fw`'s: it picks the asset by the USB vendor id of the C5 it is attached to,
303A (the C5's own USB port) for `usb` and any other (a CH34x or CP210x bridge, say) for `uart`.

| | `uart` | `usb` |
|---|---|---|
| Asset | `c5-thread-rcp-uart.bin` | `c5-thread-rcp-usb.bin` |
| Build | `sdkconfig.defaults` | `sdkconfig.defaults` then `sdkconfig.usb` |
| Spinel | UART0 (`CONFIG_OPENTHREAD_RCP_UART`), TX GPIO11, RX GPIO12, 460800 baud 8N1, no flow control | the C5's USB-Serial-JTAG port (`CONFIG_OPENTHREAD_RCP_USB_SERIAL_JTAG`) |
| Console | the C5's USB-Serial-JTAG port, so UART0 carries only Spinel | the UART's default console, with every log level at none; the USB port carries only Spinel |
| Log | application log off (`LOG_DEFAULT_LEVEL_NONE`); bootloader log at error level, on the console | application log off; bootloader log off |
| For | a C5 attached by a UART: the XIAO ESP32-C5 wired to the Tab5 (UART0 on the M-Bus UART2 pins, as for the radio service), and a board whose UART0 goes through a CH34x or CP210x USB-UART bridge to the Tab5's USB-A port, like the Waveshare ESP32-C5 kit | a C5 attached by its own USB port: a bench PC running `ot-daemon` or `pyspinel`, or a C5 on the Tab5's USB-A port for whatever host side comes later |

UART0's default pins on the C5 are TX GPIO11 and RX GPIO12 (`soc/uart_pins.h`), which is where a
bridge board's USB-UART chip is wired, so the `uart` image serves bridge boards as it is. The baud
rate is fixed in `main/esp_ot_config.h`.

In ESP-IDF 6.1 `CONFIG_OPENTHREAD_RCP_USB_SERIAL_JTAG` depends on the console's secondary output
being USB-Serial-JTAG and on no OpenThread console there, which is why `sdkconfig.usb` makes the
UART the primary console. `build.sh` checks the resolved options, since a choice that cannot be
met falls back to the UART RCP without an error.

On the Tab5 the P4's OpenThread host has UART and SPI Spinel interfaces only
(`components/openthread/src/port` in ESP-IDF 6.1), so a Tab5 cannot use the `usb` image until a
host side for USB exists. That is the launcher's and the app's to decide, not this image's.

## Build

In an ESP-IDF 6.1.1 shell (the image `espressif/idf:v6.1.1`, as CI and the release workflow use). From
v0.36.0 the images are built with 6.1.1, which has a newer OpenThread than 6.1: the app must be built with
6.1.1 too (`CONFIG_SAPP_THREAD_STRICT_BUILD`).

```sh
cd firmware/c5_thread_rcp
bash build.sh            # both variants, checks, images and checksums in out/
```

`build.sh` runs the commands below, checks that each build ended with the options that define it
(a Kconfig choice that cannot be met falls back silently), checks each app against its 1 MB
partition, runs [`tools/c5img_check.py`](../../tools/c5img_check.py) on both images and writes
`c5-thread-rcp-SHA256SUMS.txt`. The CI job `c5-thread-rcp` and the release workflow run this same script.

```sh
idf.py -B build -D SDKCONFIG=build/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults" build
idf.py -B build merge-bin -o c5-thread-rcp-uart.bin
idf.py -B build-usb -D SDKCONFIG=build-usb/sdkconfig \
    -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.usb" build
idf.py -B build-usb merge-bin -o c5-thread-rcp-usb.bin
```

Sizes, built on 2026-12-07 with ESP-IDF 6.1 (re-derive with `idf.py -B <build dir> size`, or read
the `build.sh` step of the CI run):

| Image | Merged image | App | Free in the 1 MB partition | HP SRAM used |
|---|---|---|---|---|
| `c5-thread-rcp-uart.bin` | 370,608 bytes | 305,072 bytes | 743,504 bytes | 90,162 bytes of 320,928 |
| `c5-thread-rcp-usb.bin` | 357,840 bytes | 292,304 bytes | 756,272 bytes | 87,042 bytes of 320,928 |

The merged image is the second-stage bootloader at 0x2000, the partition table at 0x8000 and the
app at 0x10000, with 0xFF between, written at offset 0. `partitions.csv` is the example's: NVS
at 0x9000 (0x6000), PHY data at 0xF000 (0x1000), one 1 MB factory app at 0x10000. The flash size
in the image header is 8 MB, as in the C5 radio service's images.

## What the launcher checks

`tools/c5img_check.py IMAGE...` repeats, in Python, the checks `c5fw` makes on an image
(`c5img_check()` and `c5_regions()` in sentinel-bootloader's `c5img.c`): 0xFF before 0x2000; 0xE9
at 0x2000; chip id 0x0017 (ESP32-C5) at 0x200C; the partition table magic AA50 at 0x8000; the
factory app at 0x10000 with 0xE9 at its start and no bigger than its partition; under 16 MB. It
is a reimplementation, not the launcher's code. On 2026-12-08 launcher v0.1.26 downloaded the
v0.26.0 `uart` image, wrote it and started it on a Tab5's C5 ([v0.27.0](../../docs/releases/v0.27.0.md)).
The launcher's "is it running" check reads the C5's console for a few seconds after the switch and
fails the image only on a crash or boot-loop banner, so an RCP with a quiet console passes it
(read from the source; that switch went through).

## Reset

The Tab5 has no wire to the C5's reset or boot pins: `c5fw` resets and flashes the C5 over its USB
port. So the P4's OpenThread host cannot reset the RCP with a pin. The way left is in band: the
host sends Spinel's reset command, and the RCP restarts and answers with a reset notification.
The OpenThread host driver is expected to send it when it starts (not checked in its source).
`sapp_thread`'s start resets the RCP in band, and on 2026-12-08 Thread Bench's start went through
to the RCP's version string and "Ready" on the `uart` image; the `usb` image has not been tried.

## Tested

On 2026-12-07, the `usb` image from a local build (sha256
`94dd99fae247263f4ef7cddc7b1dd08b44c322c3b306e17f8d54d1b97f60bfa1`) was written to a XIAO ESP32-C5
over its USB-Serial-JTAG port, after a backup of the whole flash. One Spinel `PROP_VALUE_GET`
(HDLC-lite, from a PC) was answered for each of two properties, and the XIAO was then restored
from the backup and the read-back hash matched:

- `PROTOCOL_VERSION`: major 4, minor 3.
- `NCP_VERSION`: `openthread-esp32/fff9895c-b678a4f; esp32c5;  2026-12-07 23:51:27 UTC`.
- Before the request, 244 bytes were waiting on the USB port: the chip's ROM boot banner
  (`ESP-ROM:esp32c5-eco2-...`), which the chip writes before any image code runs. A host sees
  those bytes ahead of the first frame.

No network was scanned, joined or formed in that test, and the `uart` image was not run.

On 2026-12-08, on a Tab5 whose C5 is the Waveshare kit (CH343 bridge on USB-A), the v0.26.0 `uart` image ran at 460800
baud under Thread Bench v0.1.0 (`sapp_thread`): it scanned, formed a network as leader, joined a XIAO ESP32-C5's network as
child and then router, and pinged it 5 of 5 ([v0.27.0](../../docs/releases/v0.27.0.md)). Thread Bench then ran 22 stops on
the C5's `thread-rcp` image the same day ([v0.27.1 notes](../../docs/releases/v0.27.1.md)).

## Not tested yet

- The `uart` image from a PC, and over the Tab5's own UART2 wiring (GPIO 37 and 38); the Tab5's P4 ran it through the
  Waveshare kit's CH343 bridge on 2026-12-08.
- The `usb` image on a Tab5's USB-A port, and either image with a real host (`ot-daemon`, `pyspinel`): the Tab5's
  OpenThread host ran only the `uart` image.
- The in-band reset on the `usb` image (on the `uart` image Thread Bench's start went through it on 2026-12-08).
- 460800 baud through a CP210x bridge, and the XIAO's wiring to the Tab5 (a CH343 bridge ran at 460800 on 2026-12-08).
- What UART0 carries at reset on the `usb` image (its ROM banner on UART0, if any).
- That `c5fw` writes, restores and starts the `usb` image: on 2026-12-08 launcher v0.1.26 wrote and started the `uart`
  image and then put the C5 back on its earlier radio image.
- The release workflow's `thread-pick`, `thread-build` and `thread-attach` jobs: the launcher downloaded the v0.26.0
  `uart` image on 2026-12-08, and the notes record no result for the jobs themselves. CI runs `build.sh`, which is what
  `thread-build` runs.
- Flash sizes other than 8 MB, and the C5's other boards.
- Border router or Matter use: this directory is only the C5's half. Thread Bench formed and joined a network on
  2026-12-08 (above).

## Releases

A release carries `c5-thread-rcp-uart.bin`, `c5-thread-rcp-usb.bin` and
`c5-thread-rcp-SHA256SUMS.txt`, built by `.github/workflows/release.yml` from the release's own
source. `workflow_dispatch` with `c5_tag` attaches them to an earlier release whose source has
this directory. Every pull request's CI uploads the same three files as the artifact
`c5-thread-rcp` (kept 14 days), so a bench can take them without building.
