# tab5_board: the Tab5 board layer

Board support for the M5Stack Tab5 that the Sentinel launcher (`sentinel-bootloader`) and every
Sentinel app build from: IO expanders, the three panel variants (ST7123, ST7121, ILI9881C) and their
touch controllers, the keyboard, the SD card, battery, RTC, and the reset path into an app.

This directory is the one copy. Until 2026-12-03 it was a copy of the launcher's
`firmware/components/board/`; the launcher and this component were brought back to the same code
on that date (the launcher's fixes plus this copy's multi-touch API), and from then on fixes land
here first. The launcher consumes it through the sentinel-components submodule, like the apps.

- Builds on the [supported ESP-IDF versions](../README.md#supported-esp-idf-versions) (the display code is guarded where
  6.1 renamed the DPI API).
- `tools/gen_panel_tables.py` regenerates `panel_tables.c` from M5Stack's M5Tab5-UserDemo; the
  generated file is committed.
- **The SD card** (`sd_retry.c`, `sd_wraps.c`). A write that failed is always reported as failed: ESP-IDF 6.1 and 6.1.1 can
  report a failed multi-block write as done, in SD and in SPI mode, and no version looks at the errors in the card's status
  after a write in SD mode. This holds for every caller of `sdmmc_write_sectors()` in the app. A card in SPI mode is brought
  out of a failed transfer, and the transfer is made again, up to three times. When internal memory is short, each transfer waits
  for up to 2 s. If it stays short, a write fails after about 6 s, and the card is locked for about 4 s of them. This is with
  ESP-IDF 6 and later: before that, the driver loses memory with each try, so the call fails at once. It takes about 0.5 KB of internal memory (472 bytes in the Files app). Build releases with
  ESP-IDF 6.1.1: 6.1.0 can crash in the SPI driver when memory is short.
- `sd_wraps.c` is linked into every app that uses this component (`-u`), because its `--wrap` options hold for the whole app.
  `test_apps/wraps` checks that an app without a card links. `BOARD_SD_FAULTS` is for test builds: the app then has to
  define the two functions in `sd_wraps.h` that make transfers fail; a third, for whole commands, is optional.
- **Formatting a card** (`board_sd_look()`, `board_sd_format()`; `sd_format.c`, `sd_fat32.c`). FAT32 at any size from 40 MB to
  1 TB: a partition table, 32 KB clusters (smaller under about 2.2 GB, where FAT32 would have too few), the partition and the first
  cluster on 4 MB boundaries, label SENTINEL. A card that isn't mounted is started and read twice at 400 kHz; a read that fails,
  or two looks that differ, make it "can't be read", and it is refused. So is a card over SPI, and one that has FAT and yet
  didn't mount. Before the first write, at every speed that is tried, the card is looked at again and has to be the one that
  the user confirmed: its CID, its size and what was read from it (two cheap cards can have the same CID). `parts` says how
  many partitions it has: all of them are erased, and the Tab5 mounts only one. The first write marks the card as unfinished
  and the partition table comes last, so after a power cut it is offered again. One sector of every write is read back, and two
  marks far behind the tables, which most cards that have less than they say drop or write over the start. It is a quick
  format: old files can be recovered with special tools. It doesn't use FatFs's `f_mkfs()`, which starts the partition at
  sector 63 and writes the boot sector before the tables: cut off in between, the card mounts with old data as its tables.
  An old GPT and its copy at the end of the card are overwritten. `tests/sd_fatfs` has ESP-IDF's FatFs and `fsck.fat` judge the
  result.
- `board_sd_nomem_count()` tells an app whether file work failed for want of memory (a card in SPI mode).
- Hardware facts and their sources are in the tab5-re research notes,
  `docs/research/hardware-from-source.md` (not public).
- `sapp_core` vendors `sentinel_log.h` and `sn_logring.c` from the launcher's sentinel_core at
  `9a37f1a` (PR #40: owner-tagged crash blocks).
