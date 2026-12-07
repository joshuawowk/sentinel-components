# C5 Thread radio co-processor (`thread-rcp`)

An IEEE 802.15.4 radio co-processor (RCP) for the ESP32-C5: the C5 does the radio and nothing
else, and a host runs the OpenThread stack and talks to it over a UART in Spinel (OpenThread's
host protocol, HDLC-framed, a plain stream with no framing of Sentinel's). It is Espressif's stock
`ot_rcp` example, built for the C5 on ESP-IDF 6.1, with a small `sdkconfig` and no source changes.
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

Both are the UART RCP (`CONFIG_OPENTHREAD_RCP_UART`): Spinel on UART0, 460800 baud, 8N1, no flow
control (the baud rate is fixed in `main/esp_ot_config.h`). UART0's default pins on the C5 are TX
GPIO11 and RX GPIO12 (`soc/uart_pins.h`), so both variants use the same two pins. What differs is
what else could write to UART0.

| | `uart` | `usb` |
|---|---|---|
| Asset | `c5-thread-rcp-uart.bin` | `c5-thread-rcp-usb.bin` |
| Build | `sdkconfig.defaults` | `sdkconfig.defaults` then `sdkconfig.usb` |
| Spinel | UART0, TX GPIO11, RX GPIO12 (set by hand in the config) | UART0, the default pins (the same two) |
| Console | the C5's USB-Serial-JTAG port | off (`CONFIG_ESP_CONSOLE_NONE`) |
| Log | application log off (`LOG_DEFAULT_LEVEL_NONE`); bootloader log at error level, on the console | application log off; bootloader log off |
| For | the XIAO ESP32-C5 wired to the Tab5 (UART0 on the M-Bus UART2 pins, as for the radio service) | a C5 board whose UART0 goes through a CH34x or CP210x USB-UART bridge to the Tab5's USB-A port, like the Waveshare ESP32-C5 kit |

**The names are not the radio service's.** `c5_radio`'s `uart` and `usb` images differ in the
link (UART0, or the C5's own USB port), and a bridge board takes its `uart` image. Here both
variants are Spinel on UART0, and `usb` is the one for a bridge board, because it is the one with
nothing else on UART0. `c5fw` picks the asset by the attached C5's USB vendor id (303A, the
C5's own port, is `usb`; any other, such as a bridge, is `uart`). The launcher entry for
`thread-rcp` has to say which file each link takes, and this mapping is the open question for
that pull request.

A host cannot use the C5's own USB port for Spinel on the Tab5: the P4's OpenThread host has
UART and SPI Spinel interfaces only (`components/openthread/src/port` in ESP-IDF 6.1). This
directory therefore has no USB-Serial-JTAG RCP variant.

## Build

On a machine with ESP-IDF 6.1 (`source ~/.espressif/v6.1/esp-idf/export.sh`):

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
| `c5-thread-rcp-usb.bin` | 368,384 bytes | 302,848 bytes | 745,728 bytes | 89,854 bytes of 320,928 |

The merged image is the second-stage bootloader at 0x2000, the partition table at 0x8000 and the
app at 0x10000, with 0xFF between, written at offset 0. `partitions.csv` is the example's: NVS
at 0x9000 (0x6000), PHY data at 0xF000 (0x1000), one 1 MB factory app at 0x10000. The flash size
in the image header is 8 MB, as in the C5 radio service's images.

## What the launcher checks

`tools/c5img_check.py IMAGE...` repeats, in Python, the checks `c5fw` makes on an image
(`c5img_check()` and `c5_regions()` in sentinel-bootloader's `c5img.c`): 0xFF before 0x2000; 0xE9
at 0x2000; chip id 0x0017 (ESP32-C5) at 0x200C; the partition table magic AA50 at 0x8000; the
factory app at 0x10000 with 0xE9 at its start and no bigger than its partition; under 16 MB. It
is a reimplementation, not the launcher's code: the images have not been through `c5fw`. The
launcher's "is it running" check reads the C5's console for a few seconds after the switch and
fails the image only on a crash or boot-loop banner, so an RCP with a quiet console passes it
(read from the source, not run).

## Reset

The Tab5 has no wire to the C5's reset or boot pins: `c5fw` resets and flashes the C5 over its USB
port. So the P4's OpenThread host cannot reset the RCP with a pin. The way left is in band: the
host sends Spinel's reset command, and the RCP restarts and answers with a reset notification.
The OpenThread host driver is expected to send it when it starts (not checked in its source), and
none of this has been tried against this image.

## Not tested yet

Nothing here has run on a C5. It has been built, and its images checked for layout, and no more.

- Boot, and a Spinel conversation with a host: protocol version and the RCP's capabilities, from
  a PC (`ot-daemon`, `pyspinel`) and from the Tab5's P4.
- The in-band reset, from a cold start and while the RCP is running.
- 460800 baud through a CH34x and a CP210x bridge, and the XIAO's wiring to the Tab5.
- What UART0 carries at reset on the `usb` variant: the chip's ROM boot banner is written before
  any image code runs and is not the image's to switch off, so a host may see a few bytes ahead of
  the first frame.
- That `c5fw` writes, restores and starts the image: only its checks were reproduced.
- The release workflow's `thread-pick`, `thread-build` and `thread-attach` jobs, which run for a
  release and have not run yet. CI runs `build.sh`, which is what `thread-build` runs.
- Flash sizes other than 8 MB, and the C5's other boards.
- Any Thread network, border router or Matter use: this directory is only the C5's half.

## Releases

A release carries `c5-thread-rcp-uart.bin`, `c5-thread-rcp-usb.bin` and
`c5-thread-rcp-SHA256SUMS.txt`, built by `.github/workflows/release.yml` from the release's own
source. `workflow_dispatch` with `c5_tag` attaches them to an earlier release whose source has
this directory. Every pull request's CI uploads the same three files as the artifact
`c5-thread-rcp` (kept 14 days), so a bench can take them without building.
