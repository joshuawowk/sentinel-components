# Resume notes

Where work in this repository stands, so a new session (or a person) can pick it up without the
history. Each section names the line of work, the date it describes and what comes next. Add a
section for your own line of work rather than starting a second file.

## State on 2026-12-06

- **Latest release: v0.21.0**, published 2026-12-05 22:54 UTC (tag e0336b2, C5 images attached).
  Notes: [docs/releases/v0.21.0.md](docs/releases/v0.21.0.md). It has two Wi-Fi radios in
  `sapp_net` (#55), the network console off by default, `sapp_init()` no longer erasing NVS, the
  USB-UART bridge link rate (#58), the BLE fixes (#73), per-source auth lockout (#75) and review
  fixes.
- **Merged since v0.21.0, for v0.22.0:** #76, the new `sapp_bitdec` component (POCSAG decoder and
  a Manchester helper; host tests only), merged 2026-12-05 23:36 UTC as 60ccac7. No v0.22.0 notes
  yet.
- **ESP-IDF:** CI builds every component for the ESP32-P4 with v5.4.1 and v6.1, and the C5 radio
  service with v6.1. The release job builds the C5 images with v6.1.
- **Pins:** sentinel-bootloader (the launcher) is at v0.21.0 since its v0.1.19 (2026-12-05).
  sentinel-timelapse is still at v0.20.0 and sentinel-openmanet at v0.18.0.
- **Open PRs:** #50 (`sapp_net` raw frame hook and raw send for USB Ethernet). It stays open and
  waits on parts (ClickUp SENTINEL-133, to do): the USB Ethernet adapters are not bought, and the
  PR is compile-checked only.
- **Next:** a follow-up PR with the open items below, then v0.22.0 (with #76); merge #50 after it
  has a device result and green CI.

### Follow-ups (open)

- Mirror lockout is per address (`sapp_mirror/mirror_core.c`, `mi_login_result`). A client that
  shares the viewer's address can cut the viewer off for up to 60 s with 6 wrong passwords.
  Direction: give an authenticated viewer a session token that works through a block.
- The network console drops the connection on the third wrong password before its `@err` reply
  is sent. Send the reply first.
- The mirror's 429 for a wrong password during a block has no `Retry-After`. The pre-check 429
  has one.
- An app's own guard (`sapp_auth_set_guard`) is not per source. Changing that changes the guard
  signature in every app repository.
- `gfx_init()` before `board_display_init()` starts the UI task, which asserts on a NULL
  `s_frame_done` (`tab5_board/display.c:453`). Fixed in v0.22.0: `gfx_init()` logs and returns
  `ESP_ERR_INVALID_STATE` when `board_display_ready()` is false.
- Device checks not yet run: the TinyUSB CDC console under lockout, and C5 nRF24 region gating
  (no E01 module fitted).
- Review findings 9, 16, 19, 20 and 26 and the `con_port` docs from the 2026-12-04 review.
- The launcher's C5 image should move to v0.21.0 or later. The older image gives the Wi-Fi Tools
  presence calibration no CSI records.

## Repository state (core repos)

State on 2026-12-05 15:45 UTC (the v0.20.0 era; the block above is current). Worked in the project thread "Roadmap: core Sentinel repos", which
also owns sentinel-bootloader (the launcher) and reviews and releases other threads' changes here.

### Where things are

- **Release v0.20.0** (tag on 8244038, published 2026-12-05 15:12 UTC), then v0.21.0 (2026-12-05
  22:54 UTC, see the block above).
- **Releases this project:** v0.1.0 (2026-12-02) to v0.21.0 (2026-12-05).
  Each release's notes are in [docs/releases/](docs/releases/).
- **Apps pin a tag** of this repository (ESP-IDF component manager `git` + `version`, or a
  submodule in the launcher). Nothing changes for an app until it moves its pin.
- **License:** MIT up to 6a4aaa5; after that PolyForm Noncommercial 1.0.0 plus the Sentinel Device
  Commercial License ([LICENSING.md](LICENSING.md)). Contributions under [CLA.md](CLA.md).
  Third-party code is listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
- **CI** (GitHub-hosted runners, this repository is public): host tests with ASan and UBSan;
  every component built for the ESP32-P4 with ESP-IDF 6.1 and 5.4.1; the C5 radio service built
  for the ESP32-C5 with ESP-IDF 6.1, as the two shipped images (UART and USB link, with the FPV and BLE modes) and the
  mesh variant (`sdkconfig.mesh`, not shipped); checks of the
  `tools/sign-app` and `tools/app-notices` actions that app releases use.

### How a release is cut

1. Merge a PR that adds `docs/releases/vX.Y.Z.md` (title on line 1, then the notes).
2. Push an annotated tag `vX.Y.Z` on that main commit. The order of the two steps does not
   matter: `release.yml` publishes the notes once both exist, builds the C5 radio images and
   attaches `c5-radio-uart.bin`, `c5-radio-usb.bin` and `c5-radio-SHA256SUMS.txt`.
3. Never tag a commit whose message contains `[skip ci]`: GitHub then skips the tag's workflows
   and no release appears. A squash merge through the REST API copies every squashed commit's
   message into the body unless `commit_message` is given, so always give it.

### Open pull requests (owned by other lines of work)

| PR | What | Waits on |
|---|---|---|
| #50 | `sapp_net`: raw frame hook and raw send for USB Ethernet | The USB Ethernet adapters (not bought yet; SENTINEL-133); compile-checked only |

### Next

Done: v0.21.0 was released on 2026-12-05 with #73. #55, #58, #73 and #75 are merged. See the
block at the top for what is next.

## Two Wi-Fi radios: C6/C5 choice and failover (#55)

State on 2026-12-05; merged as #55 and released in v0.21.0. ClickUp SENTINEL-94 part 2, "5 GHz Wi-Fi for apps"; part 1 was #36. Branch
`claude/project-thread-g8qfsb`. This section replaces the branch's own RESUME.md, which the merge
of main into the branch dropped.

- `sapp_net/net_pick.c` holds the choice as a pure-C state machine (host test
  `tests/host/test_net_pick.c`). `sapp_net/net.c` runs it on the default event task.
- `sapp_radio/radio_wifi_netif.c` adds join, leave and assoc for the C5's bridge.
  `RADIO_WIFI_NETIF_EXTRA` fills the `net_extra_t`, so sapp_radio does not depend on sapp_net.
- Console: `wifi radio [auto|c6|c5] ["SSID"]`, `wifi c6 off|on` (test hook), a `link` line in
  `wifi`. `test_apps/c5_wifi` is the probe app and `test_c5_wifi.sh` its device test.

### The policy (auto)

- The C6 joins alone. The C5 joins as well if the C6 reports no AP or gives up, or if there is
  no address after 15 s.
- `net_connect()` of a new network, or of one last carried by the C5, starts both radios. The C6
  wins if it has an address within 20 s.
- The first radio with an address carries the traffic, and the other leaves. A radio that
  carries is never dropped for the other one.
- If the carrier is down for 5 s (at once if the C6 reports no AP), the other radio joins too.
- With a pin (`c6` or `c5`) only that radio is used.
- The setting `wr_<FNV-1a of SSID>` = `"<pick> <learned>"`. A radio key the app lacks this boot
  is kept as it is.
- Apps without a second radio take the old code paths (`np_on()` is false).

### Learned

- esp_hosted 2.12 forwards `esp_wifi_sta_get_negotiated_phymode` over RPC, so the C6's PHY
  report is real.
- NVS writes do not belong on the event task. The learned radio is written by a short-lived
  task.
- A C6 that reports no AP still has retries. Only giving up (`NET_FAILED`) may fail
  `net_connect()`, otherwise a network pinned to the C6 fails early.
- Apps that adopt the C5 need `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=4096`, as build_all has.
- `lib off <id>` moves a Tab5 app to the SD library with its data, and `lib start <key>` puts
  it back. Use this to free flash for a device test.

### Known limits and follow-ups

- In auto, a wrong password waits for the caller's full timeout, because the C5 does not report
  auth failures.
- While a network is wanted, the C5 is held in Wi-Fi mode, so apps that use the C5 for other
  modes must pin the network to `c6`.
- There is no settings-panel UI for the pin yet: it is set from the console or the API. Auto
  needs none.
- The learned radio flips on a long C6 outage and back at the next race. That costs one NVS
  write per flip.

## C5 radio service: BLE mode (#69, #73)

State on 2026-12-05 15:45 UTC. Built by the IoT setup thread (IoT setup assistant and BLE Mesh
provisioner); reviewed and merged by the core repos thread.

- **In v0.20.0 to v0.22.0, off by default.** `firmware/c5_radio/sdkconfig.ble` turned on Bluetooth,
  NimBLE and ESP-BLE-MESH; CI built that variant; the released C5 images did not include it.
- **On by default from v0.23.0 (pull request "C5 radio: BLE mode in the shipped images", open on
  2026-12-07, notes in `docs/releases/v0.23.0.md`).** The options moved into
  `firmware/c5_radio/sdkconfig.defaults` and `sdkconfig.ble` is deleted (a build command that names
  it must drop it). CI builds the two shipped images and checks that `C5R_MODE_FPV`, `C5R_MODE_BLE`
  and `BT_CTRL_RUN_IN_FLASH_ONLY` are `y` in both. Sizes and heap per mode are in the release notes.
- **The mesh provisioner is not in the shipped images, and the controller's code is in flash
  (2026-12-07).** The first version of the PR (4117f5d) also shipped the mesh, and its UART image
  could not start the FPV mode on the Waveshare kit: `esp_wifi_init` ran out of memory every time
  (lowest free heap 12,876 B; v0.22.0 had 38,600 B free in FPV mode on the same kit). From a fresh
  start the XIAO's USB image failed the same way. The Bluetooth controller and the NimBLE host
  already start with the BLE mode and stop with it, so nothing could be freed at run time: the cost
  was static RAM (+39,996 B). `CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY` gives back 22,102 B and leaving the
  mesh out (`sdkconfig.mesh` adds it, CI builds that variant) 14,346 B. The shipped images now have
  about 3.6 KB less heap in every mode than v0.22.0. The FPV send queue (`C5R_FPV_TXBUF_KB`, 40 KB)
  was not lowered: it bounds the largest frame the FPV mode can pass. On the kit, the CI UART image
  of 78b7043 started the FPV mode with 35,080 B free and the 40 KB queue and showed 2.5 minutes of
  video from the test transmitter (lane A, 2026-12-07).
- **#73 (in v0.21.0)**: `MESH_START` with FRESH no longer asserts (it starts the stack,
  erases through `esp_ble_mesh_deinit(erase_flash)` and starts again); a new network has its app
  key on the first start (`MESH_START` waits for `PROV_ENABLE_COMP`, up to 1.5 s); scan counters
  are per scan; two segmented-message slots each way (4,552 B less static RAM); the Tab5 waits up
  to 6 s for the `MESH_START` reply.
- **Bench on an ESP32-C5 (ESP-IDF 6.1, after #73):** free heap at idle 158,184 B with the BLE build
  (about 198,600 B without it); 105,384 B in BLE mode; 88,748 B with the mesh running (lowest
  83,864 B). Three enter/leave cycles leave the heap unchanged. Scans drop nothing.
- **GATT connect test passed on 2026-12-07** (XIAO ESP32-C5, USB bench image built with
  `sdkconfig.defaults;sdkconfig.bench;sdkconfig.ble`, `tools/srp.py`; peripheral: a Tab5 running
  Macro Deck as a BLE HID peripheral): 3 of 3 cycles of `ble connect` got MTU 247, a read of
  handle 22 returned the device name and handle 42 the battery level, and disconnect worked.
  Service discovery listed GAP, GATT, Battery, Device Information and HID; in the run that
  captured it, characteristic discovery ended with status 0xff because the peripheral drops an
  unpaired link after about a second (reason 0x13, expected for HID). That is what turned the mode on by default.
- **Left:** a BLE scan and connect from a Tab5 app over the UART image; provision a real mesh node
  (with `sdkconfig.mesh`, which now also has the controller's code in flash: the mesh writes NVS
  while the controller runs, not tested).

## C5 radio service: nRF24 ESB link (#68, #70)

State on 2026-12-05. Built for the Crazyflie ground station app.

- In v0.20.0: `SRP_T_NRF_LINK` (0x5F), the nRF24 module as an Enhanced ShockBurst primary
  transmitter that keeps a link to one device, with `radio_nrf_link_*()` calls and
  `nrf24 link start | send | stop` on the console. Host-tested (`test_nrf24`).
- **Left:** a hardware test; no nRF24 module is wired yet.

## Learned (traps)

- **New C5 radio modes ship off by default** through an sdkconfig overlay until they are
  bench-tested (BLE did this until v0.23.0). FPV moved into `sdkconfig.defaults` in v0.22.0 (+14 KB
  of the 3 MB app) and BLE in v0.23.0 (without the mesh, which is the `sdkconfig.mesh` overlay), so
  the shipped images carry both; `sdkconfig.fpv` stays as the same one line, `sdkconfig.ble` is gone. A mode's `C5R_MODE_*` option only follows its
  dependencies: CI greps the generated `sdkconfig` for each, so a broken chain cannot ship an
  image without the mode.
- **Static RAM in the C5 image comes out of the FPV mode's headroom.** On the C5, IRAM and DRAM
  are one region, so code placed in IRAM costs heap too. The FPV mode takes about 140 KB (slots,
  block storage, a 40 KB send queue, then the Wi-Fi driver); the UART image had 38.6 KB left in
  v0.22.0 on the kit, and the XIAO's USB image about 9 KB more. Measure a new option's cost with
  `idf.py size` (HP SRAM) and the FPV mode's `stat` after a restart.
- **The FPV send queue steps down quietly** (40 KB, then 4 KB less at a time down to 8 KB) when
  the heap has no block that size, so a good free-heap figure in FPV mode can hide a smaller queue:
  read `queue_kb` too. The Wi-Fi driver is started after the queue, so the queue can also take
  what the driver needs ("Wi-Fi driver init failed: ESP_ERR_NO_MEM").
- **A failed FPV start keeps about 20 KB until the C5 restarts** (XIAO, 2026-12-07, image 4117f5d):
  idle heap went from 156,836 to 135,112 B. About 8.7 KB is the network interface layer and event
  loop, which every Wi-Fi mode makes once; the rest was not traced. Restart the C5 before measuring.
- **The C5 radio service's FreeRTOS tick is 100 Hz:** a wait in milliseconds rounds to 10 ms steps.
- **ESP-BLE-MESH on NimBLE:** `esp_ble_mesh_provisioner_direct_erase_settings()` before
  `esp_ble_mesh_init()` asserts (the stack's task does not exist yet). Net key 0 is made inside
  provisioner enable, which completes later on the stack's task: wait for `PROV_ENABLE_COMP`
  before adding app keys. Restoring a stored network does not enable the provisioner, so enabling
  after init does not return "already enabled".
- **ESP-IDF 5.4.1's `ets_sys.h`** defines `BUSY`, `OK`, `FAIL`, `PENDING` and `CANCEL` as enum
  values; do not use those names (6.1 dropped them).
- **`sapp_remote`:** do not call `sapp_remote_stop()` from an `/app/` handler or while holding
  `gfx_lock`, and never take `gfx_lock` while holding the web server's mutex.
- **`tab5_camera` with `TAB5_CAMERA_CSI_CACHE_SAFE`:** the CSI ISR calls a DW-GDMA function that
  esp_driver_dma leaves in flash; `linker.lf` places it in IRAM (#72). Check any other ISR path the
  same way when a "Cache error" panic shows up during flash or NVS writes.
- **Launchers v0.1.13 to v0.1.17** start an app with the ECC accelerator's memory powered down
  (ESP-IDF 6.1 powers it down after a signature check). An app built with ESP-IDF 5.4.1 then fails
  every TLS handshake (-0x4D00) on its first start after an install. Launcher v0.1.18 fixes it;
  an app that must run on older launchers powers the memory up itself.
- **`sapp_gfx`:** since v0.16.0, Esc and Enter from the A164 keyboard in a one-line field go to
  the on-screen keyboard bound to that field (as `LV_EVENT_CANCEL` / `LV_EVENT_READY`), even when
  it is hidden. An app that binds the on-screen keyboard while the A164 is attached loses Esc:
  bind it only `if (!gfx_kbd_present())`, unbind on defocus, or handle `LV_EVENT_CANCEL`.
