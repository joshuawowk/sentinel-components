# sapp_thread: OpenThread host for the C5's `thread-rcp` image

The Tab5's ESP32-P4 runs the whole OpenThread stack (a full Thread device) and uses the C5 as its
IEEE 802.15.4 radio co-processor (RCP), talking Spinel to the C5's
[`thread-rcp`](../firmware/c5_thread_rcp/README.md) image. API: [`include/sapp_thread.h`](include/sapp_thread.h).

**First run on a device on 2026-12-08:** Thread Bench v0.1.0, an app built on this component (7474dac), ran on a
Tab5 whose C5 is the Waveshare kit (CH343 bridge, the `uart` image at 460800, put on the C5 by launcher v0.1.26).
It passed the start check, scanned, formed a network alone, joined a second node's network (a XIAO ESP32-C5
running OpenThread's `ot_cli`) as child and then router, read the tables, ran Network Diagnostic, pinged 5 of 5,
stopped and started again, and forgot its dataset ([v0.27.0 notes](../docs/releases/v0.27.0.md)). See "Not proven" at the end for what is still open.

## What it does (v0)

- **Start** (`sth_start`): opens the link, resets the RCP in band (Spinel `CMD_RESET`, no pin), reads
  six properties and refuses an RCP it cannot work with, with a sentence for the user (design risk 14).
  Then it starts OpenThread and its network interface.
- **Datasets**: parse and format MeshCoP TLV hex (`thread_codec.h`), a new random dataset from
  OpenThread (`sth_dataset_new`), the active dataset as TLVs.
- **Wrappers**: active scan (name, channel, PAN, extended PAN, RSSI, joinable), energy scan, join with a
  dataset, form a network, leave; state, role and partition; own neighbour, child and router tables with
  link quality; Network Diagnostic get to a node (Route64, Child Table, Connectivity); ping (ICMPv6 echo
  from OpenThread's own stack on the Thread interface).
- **Lifecycle**: `sth_stop` leaves the network, stops OpenThread and closes the link; `sth_start` may run again.
- **Out of scope**: border router, NAT64, Matter, commissioning, injection, key display. The network
  key and PSKc are never logged: `thc_describe` says only "network key set".

## The link

| Kconfig | Route | Spinel interface |
|---|---|---|
| `CONFIG_SAPP_THREAD_LINK_USB` (default) | The C5 on the Tab5's USB-A port through `sapp_usbserial`: a CH34x/CP210x bridge board (Waveshare kit) on the `uart` image at 460800, or a XIAO's own USB-Serial-JTAG on the `usb` image | sapp_thread's own (`usb_spinel.cpp`) |
| `CONFIG_SAPP_THREAD_LINK_UART` | UART2 on the M-Bus pins, TX GPIO37, RX GPIO38, 460800 8N1 | ESP-IDF's own UART interface, unchanged |

### How the USB interface plugs in

ESP-IDF 6.1's OpenThread host picks its RCP link class at compile time
(`components/openthread/src/port/esp_openthread_radio_spinel.cpp` holds a static
`SpinelInterfaceAdapter<UartSpinelInterface>`), and has no hook for another link
(`RegisterUartInitHandler` is only reachable on the Spinel-only path). The option that removes the
radio link, `OPENTHREAD_RADIO_154_NONE`, also switches off 802.15.4 in OpenThread itself. So:

- The app keeps `CONFIG_OPENTHREAD_RADIO_SPINEL_UART=y`, and `usb_spinel.cpp` defines the methods of
  `esp::radio_spinel::UartSpinelInterface` itself, against ESP-IDF's own (private) header, so the class
  layout is ESP-IDF's. The I/O goes to the USB serial port instead of a UART.
- The component is linked whole (`WHOLE_ARCHIVE`), so its definitions are in the link before
  `libopenthread.a` is searched and ESP-IDF's `esp_radio_spinel_uart_interface.cpp.obj` is never pulled
  in. If it were, the link would fail on duplicate symbols. CI's `thread-host` job checks the map file
  for it as well.
- Framing is `spinel_link.c` (HDLC-lite and its FCS), the code the host tests run.
- The USB driver's receive callback copies bytes into an 8 KB ring and wakes OpenThread's `select()`
  main loop through an eventfd; decoding happens on OpenThread's task. `WaitForFrame` (used while
  OpenThread waits for an answer) blocks on the ring with a timeout.
- `HardwareReset` returns "not implemented": there is no reset wire. OpenThread's driver resets with
  `CMD_RESET` first. DTR and RTS are opened released and never toggled (RTS resets a bridge board's C5).
- A C5 on its own USB port may re-enumerate when it restarts: a send on a lost port waits up to 3 s for
  an adapter with the same VID:PID and reopens it.

This depends on ESP-IDF's private header `esp_radio_spinel_uart_interface.hpp`; an ESP-IDF update
that changes the class needs this file checked. ESP-IDF 6.1.1 did: HDLC and the UART moved into
`esp_radio_spinel_uart_transport.cpp` (not used here, so not linked), and the class's members, private
methods and `Enable` signature changed. `usb_spinel.cpp` builds against both, and CI's `thread-host` job
builds both.

6.1.1 also moved the OpenThread submodule (`b678a4f` to `43cc05a`), so an app built with 6.1.1 does not
match an RCP image built with 6.1 (see "The start check": refused with `CONFIG_SAPP_THREAD_STRICT_BUILD`).
From v0.36.0 the RCP images are built with 6.1.1: build the app with 6.1.1 and set
`CONFIG_SAPP_RADIO_IMAGE_MIN="v0.36.0"`. On ESP-IDF below 6 or without OpenThread, only the
plain-C codecs build (so `test_apps/build_all` keeps building it on 5.4.1).

### The start check

OpenThread stops the program (`DieNow`) when the RCP does not fit. `sth_start` asks first and mirrors
OpenThread's conditions (`spinel_driver.cpp`, `radio_spinel.cpp` in ESP-IDF 6.1):

| Check | Refused when |
|---|---|
| Answer | no `PROTOCOL_VERSION` answer: `ESP_ERR_TIMEOUT`, "is the thread-rcp image on the C5?" |
| Spinel protocol | not exactly 4.3 |
| Kind | no `CAP_CONFIG_RADIO` (an NCP, say) |
| RCP API | RCP's below 4, or the RCP's minimum host API above 11 |
| Radio capabilities | lacks any of what ESP-IDF's driver requires (energy scan, tx security, tx and rx timing, ack timeout, sleep-to-tx, CSMA backoff, tx retries, rx-on-when-idle when configured) |
| Build | the OpenThread commit in the RCP's version string differs from the app's: refused with `CONFIG_SAPP_THREAD_STRICT_BUILD` (default), a warning without. Only the commit hashes are compared (prefix, 7 or more digits), not the platform or the build time |

The RCP's version string looks like `openthread-esp32/fff9895c-b678a4f; esp32c5;  2026-12-07 23:51:27 UTC`
(the `usb` image's answer on a XIAO, see the RCP README). Both halves must come from the same ESP-IDF tag.

## Using it in an app

`sdkconfig.defaults` (as [`test_apps/thread_host`](../test_apps/thread_host)):

```
CONFIG_LWIP_IPV6=y                       # Sentinel's shared defaults set it to n; a Thread app needs it
CONFIG_OPENTHREAD_ENABLED=y
CONFIG_OPENTHREAD_FTD=y
CONFIG_OPENTHREAD_RADIO_SPINEL_UART=y    # also for the USB link (see above)
CONFIG_OPENTHREAD_CLI=n                  # the CLI prints the network key on request
CONFIG_SAPP_THREAD_LINK_USB=y
# for sth_diag_get: OpenThread builds its Network Diagnostic client only on border routers otherwise
CONFIG_SAPP_THREAD_NETDIAG=y
CONFIG_OPENTHREAD_HEADER_CUSTOM=y
CONFIG_OPENTHREAD_CUSTOM_HEADER_PATH="ot_config"   # relative to the project; the header defines
CONFIG_OPENTHREAD_CUSTOM_HEADER_FILE_NAME="esp_ot_custom_config.h"   # OPENTHREAD_CONFIG_TMF_NETDIAG_CLIENT_ENABLE 1
```

Call `nvs_flash_init()` (OpenThread keeps its dataset in the `nvs` partition), `board_init()` and
`usbser_start()`, then `sth_start()`. An app names the C5 image with `CONFIG_SAPP_RADIO_IMAGE="thread-rcp"`
(the launcher's `c5fw` switches the C5 to it before the app starts). sapp_thread registers the eventfd
VFS with 4 descriptors if the app has not; an app that registered fewer may get "no eventfd left".

`CONFIG_LWIP_IPV6=y` was checked against the other components: `test_apps/build_all` builds on ESP-IDF
6.1 with it on (see the pull request that added this component for the run).

## Size

`test_apps/thread_host` (OpenThread FTD without CLI, sapp_thread, sapp_usbserial, tab5_board), ESP-IDF
6.1, esp32p4, built on 2026-12-08: app **827,312 bytes** (39% of Sentinel's 2 MiB app slot), DIRAM
112,458 bytes used (19.65%). The CI job `thread-host` prints it on every run.

## Tests

`tests/host/test_thread.c`: HDLC encode and decode (sentinel-bootloader PR 165's vectors, the ROM banner
before the first frame, escapes, every byte value split across reads, overlong frames), the Spinel
messages and the start check (every refusal), the dataset TLV codec (round trip, bad input, the key never
described) and the table-entry decodings. The launcher's HDLC code is static and in another repository,
so it is written again here and checked against the same vectors.

## Not proven (needs a bench)

Run on 2026-12-08 through Thread Bench on the Waveshare kit (see the top): the in-band reset and the
six-property check over the CH343 at 460800; OpenThread's own start on the USB interface; active and energy
scans; form; joining another node's network with its dataset (the role reached router); the tables,
Network Diagnostic get to another node and ping; the app's stop and then start again (rejoined in 3 s).

Still open, in order:

1. The XIAO on the `usb` image: whether its USB port re-enumerates after `CMD_RESET`, and whether the reopen
   path copes.
2. A second device joining a network the Tab5 formed.
3. The native UART route on GPIO 37/38.

The `sth_stop` panic in the lwIP `tcpip` task (lwIP sending after ESP-IDF's netif glue deleted its packet queue, see the
[v0.27.0 release notes](../docs/releases/v0.27.0.md)) is fixed: `sth_stop` now calls `esp_netif_action_stop` (lwIP netif down and removed, in the tcpip
thread) before `esp_openthread_stop`. Run on 2026-12-08 on a Tab5 with
Thread Bench and the C5 on the `thread-rcp` image ([v0.27.1 notes](../docs/releases/v0.27.1.md)): the sequence that hit the assert (a lone leader, Network
Diagnostic, a ping to itself, then a stop) ran without a crash, and 22 stops in all left no crash kept. A stop with children
or routers attached, and a stop while a ping is in flight, were not tried.

Also open: unplugging the C5 while Thread runs (OpenThread's RCP restoration, then its own stop), and the
heap use at run time.
