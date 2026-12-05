# Resume: two Wi-Fi radios (C6/C5 choice and failover)

ClickUp CLKUP-3773 part 2, "5 GHz Wi-Fi for apps". Branch `claude/project-thread-g8qfsb`, PR #55.
State as of 2026-12-05. This file belongs to the branch: drop it when the PR merges.

## Goal

sapp_net picks the ESP32-C6 or the C5 per saved network, fails over between them, and reports
band, channel, PHY and rates. Part 1 (PR #36) made the C5's Wi-Fi bridge an esp_netif.

## Done

- `sapp_net/net_pick.c` / `.h`: the radio choice as a pure-C state machine. 12 host-test
  scenarios in `tests/host/test_net_pick.c`, 68 checks, all passing under ASan and UBSan.
- `sapp_net/net.c`: runs the choice on the default event task. `net_state`, `net_ip`,
  `net_wifi_ip`, `net_active*` and `net_rssi` follow whichever radio carries Wi-Fi. New calls:
  `net_wifi_radio`, `net_wifi_radio_key`, `net_wifi_pick`, `net_wifi_set_pick`,
  `net_wifi_link`, `net_wifi_band`, `net_wifi_phy_name`, `net_test_c6_block`.
- `net_extra_t` gains `join`, `leave`, `assoc` and `key`. An extra that has join and leave
  becomes the second Wi-Fi radio. Only the first one counts.
- `sapp_radio/radio_wifi_netif.c` adds `radio_wifi_netif_join/leave/assoc`. A join asks again
  after a C5 restart or a lost link. The status line gives band, PHY, width, RSSI and link.
  `RADIO_WIFI_NETIF_EXTRA` fills the `net_extra_t` in the app, so sapp_radio still does not
  depend on sapp_net.
- Console: `wifi radio [auto|c6|c5] ["SSID"]`, `wifi c6 off|on` (a test hook: the C6 counts as
  gone), and a `link` line in `wifi`.
- `test_apps/c5_wifi` holds the probe app and `test_c5_wifi.sh`, the device test.
  `test_apps/build_all` compiles the glue macro.
- README has a "Two Wi-Fi radios" section, and `sapp_net.h` has the full policy.
- CI is green on IDF 5.4.1 and 6.1. An independent review pass found no crash or memory bugs, and
  its behavior findings are fixed in 0f99217. The core repos thread reviewed the PR and found no
  changes needed.
- The probe app builds with IDF 6.1: 1,124,080 bytes, no warnings. It does not boot yet (see Left).

## Left

1. **Device test: the probe app crashes at start, so nothing was tested yet.** On 2026-12-05,
   built at dd8c277 with IDF 6.1 and installed on the Tab5 (after moving another app to the SD
   library for room), `sentinel-c5-wifi-probe` panicked within about 2 s of every start (launcher
   boot record reason 12, hint 4), three times in a row, then the launcher stopped it. The test
   printed only "FAIL app did not answer". It dies before its USB console is up, and the probe
   has no coredump partition, so there is no backtrace. No Wi-Fi or failover step ran: this says
   nothing yet about the radio choice code.
   - Next: get a backtrace. Add a coredump partition to the probe (or watch the USB-Serial-JTAG
     console from power-on), reproduce, and read the panic.
   - Leading suspect (unproven): internal RAM before the scheduler. esp_hosted starts in a
     constructor, and a large internal .bss can push the idle task's TCB into TCM
     (`xPortCheckValidTCBMem` assert loop). Compare `esp_idf_size --archives` with a working app
     that links the same components. Also check that the probe's sdkconfig matches a released app
     with sapp_net and sapp_radio. Then check the new sapp_net start-up path (`np_register`,
     ADOPT before the C6 has settled).
   - Then run `test_apps/c5_wifi/test_c5_wifi.sh build/sentinel-c5-wifi-probe.bin` with the
     Waveshare C5 kit on the Tab5's USB-A (CH343 `1a86:55d3`, not yet confirmed plugged in). It
     needs about 1.2 MB of free flash.
2. **Merge and release** (the core repos thread owns sentinel-components): **do not merge #55
   until the device test passes**; then merge, then add a line to the next minor release's
   notes. v0.19.0 and v0.20.0 shipped without it.
3. **ClickUp:** move CLKUP-3773 to Ready once it is released.

## The policy (auto)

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

## Learned

- esp_hosted 2.12 forwards `esp_wifi_sta_get_negotiated_phymode` over RPC, so the C6's PHY
  report is real.
- NVS writes do not belong on the event task. The learned radio is written by a short-lived
  task.
- A C6 that reports no AP still has retries. Only giving up (`NET_FAILED`) may fail
  `net_connect()`, otherwise a network pinned to the C6 fails early.
- Apps that adopt the C5 need `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=4096`, as build_all has.
- `lib off <id>` moves a Tab5 app to the SD library with its data, and `lib start <key>` puts
  it back. Use this to free flash for a device test.

## Known limits and follow-ups

- In auto, a wrong password waits for the caller's full timeout, because the C5 does not report
  auth failures.
- While a network is wanted, the C5 is held in Wi-Fi mode, so apps that use the C5 for other
  modes must pin the network to `c6`.
- There is no settings-panel UI for the pin yet: it is set from the console or the API. Auto
  needs none.
- The learned radio flips on a long C6 outage and back at the next race. That costs one NVS
  write per flip.
