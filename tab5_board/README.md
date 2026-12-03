# tab5_board: the Tab5 board layer

Board support for the M5Stack Tab5 that the Sentinel launcher (`sentinel-bootloader`) and every
Sentinel app build from: IO expanders, the three panel variants (ST7123, ST7121, ILI9881C) and their
touch controllers, the keyboard, the SD card, battery, RTC, and the reset path into an app.

This directory is the one copy. Until 2026-12-03 it was a copy of the launcher's
`firmware/components/board/`; the launcher and this component were brought back to the same code
on that date (the launcher's fixes plus this copy's multi-touch API), and from then on fixes land
here first. The launcher consumes it through the sentinel-components submodule, like the apps.

- Builds on ESP-IDF v5.4.1 and v6.1 (the display code is guarded where 6.1 renamed the DPI API).
- `tools/gen_panel_tables.py` regenerates `panel_tables.c` from M5Stack's M5Tab5-UserDemo; the
  generated file is committed.
- Hardware facts and their sources are in the tab5-re research notes,
  `docs/research/hardware-from-source.md` (not public).
- `sapp_core` vendors `sentinel_log.h` and `sn_logring.c` from the launcher's sentinel_core at
  `9a37f1a` (PR #40: owner-tagged crash blocks).
