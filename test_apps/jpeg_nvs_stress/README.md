# jpeg_nvs_stress

Stress test for [issue #83](https://github.com/joshuawowk/sentinel-components/issues/83): a silent
watchdog reset (`esp_reset_reason()` = 7, `ESP_RST_WDT`) on the ESP32-P4 (M5Stack Tab5) when an NVS
write overlaps hardware JPEG encoding. Not an app for people. Build check: `idf.py build` (IDF 6.1).

One task encodes a 1280 x 720 RGB565 PSRAM picture with the hardware JPEG encoder, back to back.
Another writes and commits one NVS blob every `STRESS_NVS_PERIOD_MS` (default 20 ms). Every 5 s the
app prints `stress: t=.. jpeg ok=.. err=.. nvs ok=.. err=..`. It runs until stopped. The camera is
not used: JPEG alone is the smallest case that keeps PSRAM busy by DMA.

## Device procedure

1. Build three variants with `idf.py menuconfig` (menu "JPEG + NVS stress test"):
   `jpeg_nvs_stress` with both on, a JPEG-only build (`STRESS_RUN_NVS` off), an NVS-only build
   (`STRESS_RUN_JPEG` off). Install each as a test app through the launcher (or
   `sentinelctl.py install`).
2. Run each variant for 30 minutes. Watch the console (USB serial/JTAG, which re-enumerates on
   reset, so early lines can be lost).
3. Read the result:
   - Counters keep rising on every status line: no failure in that time.
   - The chip restarts and the first line says `reset reason 7`: reproduced. Note the minutes to
     failure. Expected: only the both-on build fails; if JPEG-only or NVS-only also fails, the
     cause is not the overlap.
   - `reset reason 4` with a "Cache error" backtrace: a cache-unsafe ISR ran during a flash write
     (a different, panic-visible failure).
4. If both-on fails, repeat it with the proposed settings from the PR (the 6.1 `*_CACHE_SAFE`
   options, `SPIRAM_XIP_FROM_PSRAM`, `SPI_FLASH_AUTO_SUSPEND`) one at a time and record which
   stops it. Raise the load with `STRESS_NVS_PERIOD_MS` 1 and `STRESS_NVS_BLOB_BYTES` 3000.
