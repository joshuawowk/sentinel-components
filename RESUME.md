# Resume notes

Where work in this repository stands, so a new session (or a person) can pick it up without the
history. Each section names the line of work, the date it describes and what comes next. Add a
section for your own line of work rather than starting a second file.

## Repository state (core repos)

State on 2026-12-05 15:45 UTC. Worked in the project thread "Roadmap: core Sentinel repos", which
also owns sentinel-bootloader (the launcher) and reviews and releases other threads' changes here.

### Where things are

- **Latest release: v0.20.0** (tag on 8244038, published 2026-12-05 15:12 UTC). Its successor
  v0.21.0 has notes in [docs/releases/v0.21.0.md](docs/releases/v0.21.0.md). On 2026-12-05 it is not
  tagged; check with `gh release view v0.21.0`.
- **Releases this project:** v0.1.0 (2026-12-02) to v0.20.0 (2026-12-05).
  Each release's notes are in [docs/releases/](docs/releases/).
- **Apps pin a tag** of this repository (ESP-IDF component manager `git` + `version`, or a
  submodule in the launcher). Nothing changes for an app until it moves its pin.
- **License:** MIT up to 6a4aaa5; after that PolyForm Noncommercial 1.0.0 plus the Sentinel Device
  Commercial License ([LICENSING.md](LICENSING.md)). Contributions under [CLA.md](CLA.md).
  Third-party code is listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
- **CI** (GitHub-hosted runners, this repository is public): host tests with ASan and UBSan;
  every component built for the ESP32-P4 with ESP-IDF 6.1 and 5.4.1; the C5 radio service built
  for the ESP32-C5 with ESP-IDF 6.1, by default and with the FPV and BLE variants; checks of the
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
| #50 | `sapp_net`: raw frame hook and raw send for USB Ethernet | The USB Ethernet adapters (not bought yet); compile-checked only |
| #55 | `sapp_net`: Wi-Fi radio per network (C6 or C5) with failover | **Device test failed 2026-12-05:** the probe app (`test_apps/c5_wifi`, ESP-IDF 6.1) panics about 2 s after every start, before any Wi-Fi step, so the sapp_net change is neither proven nor disproven. Do not merge until the probe boots and the test passes. The branch carries its own `RESUME.md` with the suspects and next steps: drop that file from the merge so it does not replace this one |
| #58 | `sapp_radio`: link rate on USB-UART bridges | A device test on the CH343 bridge (the FPV receiver app is its first user; paused) |

### Next

- Release v0.21.0 (notes in `docs/releases/v0.21.0.md`) with #73 once its owner has run the Tab5 device test.
- Merge #50, #55 and #58 when each has its device result and green CI.

## Two Wi-Fi radios: C6/C5 choice and failover (#55)

State on 2026-12-05. ClickUp CLKUP-3773 part 2, "5 GHz Wi-Fi for apps"; part 1 was #36. Branch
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

- **In v0.20.0, off by default.** `firmware/c5_radio/sdkconfig.ble` turns on Bluetooth, NimBLE and
  ESP-BLE-MESH; CI builds that variant; the released C5 images do not include it.
- **#73 (on main, after v0.20.0)**: `MESH_START` with FRESH no longer asserts (it starts the stack,
  erases through `esp_ble_mesh_deinit(erase_flash)` and starts again); a new network has its app
  key on the first start (`MESH_START` waits for `PROV_ENABLE_COMP`, up to 1.5 s); scan counters
  are per scan; two segmented-message slots each way (4,552 B less static RAM); the Tab5 waits up
  to 6 s for the `MESH_START` reply.
- **Bench on an ESP32-C5 (ESP-IDF 6.1, after #73):** free heap at idle 158,184 B with the BLE build
  (about 198,600 B without it); 105,384 B in BLE mode; 88,748 B with the mesh running (lowest
  83,864 B). Three enter/leave cycles leave the heap unchanged. Scans drop nothing.
- **Left:** a GATT connect test (the Tab5 device test, with a second ESP32-C5 as the peripheral);
  then a PR that turns the mode on by default. `CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY` would give back
  about 20 KB of IRAM but is marked experimental and has not been tried.

## C5 radio service: nRF24 ESB link (#68, #70)

State on 2026-12-05. Built for the Crazyflie ground station app.

- In v0.20.0: `SRP_T_NRF_LINK` (0x5F), the nRF24 module as an Enhanced ShockBurst primary
  transmitter that keeps a link to one device, with `radio_nrf_link_*()` calls and
  `nrf24 link start | send | stop` on the console. Host-tested (`test_nrf24`).
- **Left:** a hardware test; no nRF24 module is wired yet.

## Learned (traps)

- **New C5 radio modes ship off by default** through an sdkconfig overlay until they are
  bench-tested (FPV and BLE do this), so the default C5 images stay small and proven.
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
