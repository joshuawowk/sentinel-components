# C5 Zigbee image

Sentinel's second C5 image: the C5 radio service's core and link (`../c5_radio`, built here from the same
source files: `svc.c`, `modes.c`, `main.c`) with one mode, the Zigbee stack (esp-zigbee-lib 2.1.0), and
nothing else. It is the C5 side of the Zigbee mesh doctor (ClickUp CLKUP-3780). The protocol (message types
0x90 to 0x9F, `SRP_MODE_ZIGBEE`, `SRP_CAP_ZIGBEE`) is in `../../sapp_radio/shared/srp_msg.h` and `srp_zigbee.h`;
the Tab5's calls are `sapp_radio/radio_zigbee.c`. A separate image, because the stack cannot be unloaded
(leaving the mode restarts the C5) and its static RAM would cost every other mode heap.

State on 2026-12-08, version 0.1.0: read and write side. Answered: NET (form as the coordinator, join as a router),
STATE, PERMIT, LEAVE (this C5 only), NBR, ROUTE, MGMT_LQI, LINK, DEVICES, DISCOVER (active endpoints, simple
descriptors), ZCL_READ, SCAN and STATS (and the RESULT, PERMIT and request-answer events). ZCL_WRITE and OTA, and
DISCOVER of a cluster's attributes, answer `SRP_ERR_UNSUPPORTED`; removing another device (LEAVE with a target) answers
`SRP_ERR_DENIED`. Built with ESP-IDF 6.1 (the spike showed the prebuilt libraries link there; the router repo's "do not
build with 6.1" note is about 5.5.4 builds). Whether the stack runs well on 6.1 is checked on a device, not by CI: see the
pull request for what was run.

Forming: the C5 sets itself up as the coordinator, makes a random PAN ID and extended PAN ID, makes a 16-byte network key
from the hardware random generator, hands it to the stack and wipes its copy. No message, log line or call returns the
key. The channel is the quietest of the request's mask (a mask of one channel is that channel; mask 0 means 15, 20 and 25).
Joining takes only a network that permits joining (steering); there is no install-code path yet.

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

Not run on a device as of this version: `ZB_NET` op 1 (join), `MGMT_LQI`, `DISCOVER` and `ZCL_READ` against another
device (they need a second Zigbee device; a request to the C5's own short address answered `MGMT_LQI`, `DISCOVER` but
`ZCL_READ` was refused by the stack), a restart with a stored coordinator network, a device joining the C5's network.
