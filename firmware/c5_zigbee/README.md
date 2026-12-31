# C5 Zigbee image

Sentinel's second C5 image: the C5 radio service's core and link (`../c5_radio`, built here from the same
source files: `svc.c`, `modes.c`, `main.c`) with one mode, the Zigbee stack (esp-zigbee-lib 2.1.0), and
nothing else. It is the C5 side of the Zigbee mesh doctor (ClickUp SENTINEL-101). The protocol (message types
0x90 to 0x9F, `SRP_MODE_ZIGBEE`, `SRP_CAP_ZIGBEE`) is in `../../sapp_radio/shared/srp_msg.h` and `srp_zigbee.h`;
the Tab5's calls are `sapp_radio/radio_zigbee.c`. A separate image, because the stack cannot be unloaded
(leaving the mode restarts the C5) and its static RAM would cost every other mode heap.

State on 2026-12-08, version 0.1.0: read and write side, with the review fixes of PR #97. Answered: NET (form as the coordinator, join as a router),
STATE, PERMIT, LEAVE (this C5 only), NBR, ROUTE, MGMT_LQI, LINK, DEVICES, DISCOVER (active endpoints, simple
descriptors), ZCL_READ, SCAN and STATS (and the RESULT, PERMIT and request-answer events). ZCL_WRITE and OTA, and
DISCOVER of a cluster's attributes, answer `SRP_ERR_UNSUPPORTED`; removing another device (LEAVE with any target but
this C5's `0xFFFE`) answers `SRP_ERR_DENIED`. Built with ESP-IDF 6.1 (the spike showed the prebuilt libraries link there; the router repo's "do not
build with 6.1" note is about 5.5.4 builds). Whether the stack runs well on 6.1 is checked on a device, not by CI: see the
pull request for what was run.

Scans (2026-12-08, #103): a scan's end event echoes the request's token (a u16 after the dwell; none from
`radio_zb_scan()`, a token from `radio_zb_scan_tok()`) and channel mask, with the C5's scan generation, after the
records, so the Tab5 can tell its scan's end from a late end of a scan it gave up on (`srp_zb_scan_ev_match()`; an event
from an older image has no tail and matches as unknown). The busy flag is cleared only after the end event is sent.
A scan with no end after 30 s is forgotten: the generation is counted up and the stack's later callbacks for it are
dropped. esp-zigbee-lib 2.1.0's scan callbacks carry no per-channel status, so a channel whose beacon request failed
reads as a channel with no beacons. The C5 does not send `SRP_ZB_SCAN_FAILED`: a scan the stack refuses is answered
`SRP_ERR_BUSY` in the reply, and no end event follows.

No silent resume: every start of the mode erases the stack's storage (`zb_storage`, sector by sector, only the sectors
that hold anything) before the stack starts, so the C5 is on no network until a `NET` request in that session. `NET`'s
factory-new flag forgets a held network (a local reset; a restart of the C5 when the stack cannot reset in place, as
after a failed start), and works from the error state, as `LEAVE` does. The keep flag is reserved and answers
`SRP_ERR_UNSUPPORTED`: with the storage erased at every start there is nothing stored to resume. `zb_fct` (the stack's
factory data) is not touched.

Forming: the C5 sets itself up as the coordinator, makes a random PAN ID and extended PAN ID (or uses the extended PAN
ID the request names), makes a 16-byte network key from the hardware random generator, hands it to the stack and wipes
its copy. The channel is the quietest of the request's mask (a mask of one channel is that channel; mask 0 means 15, 20
and 25). Joining takes only a network that permits joining (steering), with the extended PAN ID the request names if it
names one; there is no install-code path yet. `PERMIT` answers only on a network this C5 formed (`SRP_ERR_DENIED`
otherwise). `NET` STOP cancels a join or form in progress, and one that finishes anyway is undone.

The network key:
- No SRP message, log line or call returns it.
- The stack keeps a copy in the C5's flash, in `zb_storage`, which is plain NVS, not encrypted, until the next mode
  start or a leave erases it.
- With install codes off (as here), the trust centre sends the key to each joining device encrypted with the
  well-known default trust centre link key. Anyone listening on the channel while a permit-join window is open can
  read it.

| File | What |
|---|---|
| `main/mode_zigbee.c`, `Kconfig.mode_zigbee` | The mode: stack task, signal handler, the handlers, scans, the link sampler |
| `main/modes_table.c` | The mode table: the Zigbee mode only |
| `main/Kconfig.projbuild` | The link options (UART or USB-Serial-JTAG), the same symbols as `c5_radio`'s because `main.c` is shared |
| `partitions.csv` | NVS, PHY data, one 1.5 MB app at 0x10000, then the stack's storage (`zb_storage`, `zb_fct`) |
| `sdkconfig.defaults`, `sdkconfig.bench` | The UART image (log on the C5's USB port); the bench overlay puts the protocol on USB |
| `main/idf_component.yml`, `dependencies.lock` | esp-zigbee-lib pinned to 2.1.0 with its checksum |
| `NOTICE` | Origin and license of the parts adapted from the router repo |

## Build

```sh
source ~/.espressif/v6.1/esp-idf/export.sh
idf.py -B build-uart build && idf.py -B build-uart merge-bin -o c5-zigbee-uart.bin
idf.py -B build-usb -D SDKCONFIG=build-usb/sdkconfig \
    -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.bench" build
idf.py -B build-usb merge-bin -o c5-zigbee-usb.bin
../../tools/c5img_check.py build-uart/c5-zigbee-uart.bin build-usb/c5-zigbee-usb.bin
idf.py -B build-uart size        # static RAM; the free heap at run time is ZB_STATS (tools/srp.py zb stats)
```

Bench from a PC (USB build): `tools/srp.py --port PORT mode zigbee`, then `zb state`, `zb stats`, `zb scan`, and on a
private network of your own `zb form CHANNEL`, `zb permit 60`, `zb devices`, `zb leave` (the full list is in the
`srp.py` header). Always name the channel; never run `zb join` or `zb form` near a network you do not own on that channel.
`zb join CHANNELS SECONDS EXTPAN` limits a join to one extended PAN ID; `zb stop factory` forgets a held network.

Hardware status: the release notes record 2026-12-08 runs on a XIAO ESP32-C5 alone from a PC over USB
([v0.26.0](../../docs/releases/v0.26.0.md), [v0.27.0](../../docs/releases/v0.27.0.md)) and, in the v0.27.1 notes, on a Tab5
with the Waveshare kit on USB-A (`c5-zigbee-uart.bin`), a XIAO as the second Zigbee node and Zigbee Doctor as the client:
join, form, leave, permit-join, Active_EP, ZCL reads as router and as coordinator, and a C5 restart from the app. Not recorded as run (the
v0.27.0 notes list them as untested and the [v0.27.1 notes](../../docs/releases/v0.27.1.md) do not name them): `MGMT_LQI` and `DEVICES` against real
devices, simple descriptors requested from another device, leave with rejoin, `PERMIT` to another target, `FACTORY_NEW`
on a held network, and a ZCL read answer with a malformed string length (host tests only). Also not run: Active_EP sent by
the Tab5 as a router (the [v0.27.1 notes](../../docs/releases/v0.27.1.md)).
