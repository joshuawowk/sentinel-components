# esp_driver_sdmmc with Sentinel's DMA-completion fix

ESP-IDF's SD card and SDIO host driver, rebuilt with one fix. The Tab5's ESP32-P4 has one SDMMC
host: slot 0 is the microSD card and slot 1 the SDIO link to the ESP32-C6 (Wi-Fi and Bluetooth
through esp_hosted), so every app with Wi-Fi uses this driver.

## The bug

ESP-IDF's transaction state machine ends a data transfer as soon as the controller reports
DATA_OVER (the card side is done). For a read, the controller's internal DMA (IDMAC) may still be
writing the last of its FIFO to memory at that moment: its own interrupt (RI, `dma_status` 0x2)
comes later. The driver then invalidates the cache and returns, and the caller can read the
buffer before the last bytes are in it. The late interrupt shows up before the next transfer as

    E (37472) sdmmc_req: handle_idle_state_events unhandled: 00000000 00000002

which Sentinel KVM logged every 0.5 to 10 s while hardware JPEG decode, PPA and H.264 kept PSRAM
busy (sentinel-kvm issue #4). ESP-IDF 5.4.1, 5.5 and 6.1 all end the transfer this way; 6.x no
longer logs the late interrupt (its interrupt handler swallows RI), so the race is silent there.
In 5.4.x a late interrupt can also arrive during the next transfer, where the driver counts it as
one of that transfer's descriptors and can stop refilling descriptors early on a long read.

Linux's driver for the same controller (dw_mmc) waits for both the DMA's completion and DATA_OVER.

## The fix

- When DATA_OVER ends a transfer without a data error, wait until the IDMAC has given back the
  transfer's last descriptor (it clears the descriptor's OWN bit after its data writes). Bounded
  at 5 ms; past that the transfer fails with `ESP_ERR_TIMEOUT` and the controller is reset as for
  any failed transfer.
- ESP-IDF 5.4.0 to 5.4.2: decide that the DMA is done from the descriptors, not by counting
  interrupts (one interrupt can stand for several descriptors, and a late one can come from the
  previous transfer).
- A lone DMA interrupt between transfers is the late one: counted, not logged.

`sdmmc_fix.h` has counters (transfers per slot, how many were late, the waits, timeouts, stray
interrupts) and `sdmmc_fix_set_on(false)`, which restores ESP-IDF's behaviour while still counting,
for A/B tests on a device. Sentinel KVM shows them with its `sdfix` console command.

## A second bug, ESP-IDF 6.x only: a dropped SDIO interrupt

The controller has one interrupt handler for both slots, and in ESP-IDF 6.x it looks up the slot of the
last transaction. When that slot has been removed since (the card was unmounted, or its mount failed, and
nothing went to the C6 yet), the handler clears every pending interrupt and returns: the C6's SDIO
interrupt is gone, and ESP-Hosted, which waits for it without a time limit, is not woken. 5.4.x wakes the
waiter whatever the slot.

The fix hands an SDIO interrupt on to the waiter there too, as the handler does otherwise. `io_no_slot`
counts how often one arrived at that point, also while the fix is off. Found by reading the code for
sentinel-components issue 158 (Wi-Fi dies when the card is mounted again and again), and shown on a Tab5
on 2026-12-28: without the fix Wi-Fi scans stopped within 4000 mounts in 2 of 2 rounds, with it 8000
mounts lost none. It reaches only apps that build this copy of the driver.

## How it is built

`CMakeLists.txt` runs `patch_sdmmc.py` at configure time: it copies ESP-IDF's component from
`$IDF_PATH/components/esp_driver_sdmmc` into the build directory and rewrites the transaction file
(`src/sdmmc_transaction.c` on 5.x, `src/sd_trans_sdmmc.c` on 6.x), finding each change by an exact
excerpt of ESP-IDF's code. Supported: ESP-IDF 5.4.0 to 5.4.2 and 6.0/6.1 (checked: 5.4.1 and 6.1).
Any other version's transaction code is reported with a CMake warning and built unchanged
(`sdmmc_fix_get_stats()` then says `patched = false`), so a build never breaks on an ESP-IDF update;
check the warning after moving ESP-IDF.

## Using it

The directory is named like ESP-IDF's component, so listing it in the project's
`EXTRA_COMPONENT_DIRS` builds it in place of ESP-IDF's:

```cmake
list(APPEND EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/components/idf_fixes/esp_driver_sdmmc)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
```

It is not picked up by itself: `idf_fixes/` has no `CMakeLists.txt`, so a project whose
`components/` (or `EXTRA_COMPONENT_DIRS`) is this whole repository does not get it unless it asks.

## License

`sdmmc_fix.c`, `sdmmc_fix.h`, `sdmmc_fix_priv.h` and `patch_sdmmc.py` are Sentinel's (this
repository's license). The driver that gets built is ESP-IDF's (Apache-2.0, Espressif Systems), with
the changes marked "Sentinel fix" in the patched file; `patch_sdmmc.py` holds short excerpts of
ESP-IDF's transaction code as the places to change.
