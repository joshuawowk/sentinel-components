# Shared settings and saved networks: what lies where

State on 2026-12-31. The launcher (sentinel-bootloader) hands its settings to every app in flash sectors that only it writes.
`sapp_core` reads them; an app's own value always wins.

| Sector | Partition | Holds | Format |
|---|---|---|---|
| `0x9000`, first half | `sn_shared` | radio limits, one Wi-Fi network, time zone, brightness | `sapp_core/shared/sn_shared.h` |
| `0x9000`, second half | `sn_shared` | web control's record | `sapp_core/shared/sn_remote.h` |
| `0xB000` | `sn_wifi` | up to 8 saved Wi-Fi networks | `sapp_core/shared/sn_wifilist.h` |

## Why the networks have a sector of their own

The first half of `sn_shared` is 2,048 bytes. `tests/host/test_wifilist.c` fills both candidates with the longest values, using the
encoder the launcher uses, and prints these sizes:

| Content, in bytes | In `sn_shared` (limit 2,048) | In a sector of its own (limit 4,096) |
|---|---|---|
| Settings of today | 270 | - |
| 8 networks (name, password, hidden) | 1,278 | 1,020 |
| ... with a fixed address each, an NTP server and a named time zone | 2,039 | 1,612, and 439 stay in `sn_shared` |
| ... 2 of them WPA-Enterprise | 2,631: too much | 2,204 |
| ... all 8 of them WPA-Enterprise | too much | 3,980 |

- **Room:** in `sn_shared` the planned settings leave 9 bytes, and Enterprise does not fit. The own sector has room for all of it.
- **The radio limits** are in `sn_shared`. Nothing the network list does can push them out now. Besides that, the launcher puts them
  first and uses `sn_shared_encode_fit()`, which leaves out a setting that does not fit instead of all of them.
- **Released apps** read `wifi_ssid` and `wifi_pass` from `sn_shared`. Both stay there and hold the network the launcher used last.
  Those apps neither see nor print the new sector.
- **An older launcher** does not list `sn_wifi` in an app's partition table, so an app never reads a list that launcher doesn't know of.
- **The price:** one more row in each app's partition table and one more sector for the launcher to clear when a network is
  forgotten, sharing is turned off or secrets are wiped. An older launcher cannot clear it or the launcher's own list: use Wipe
  secrets, or forget the other networks, before going back to one.

## For the next settings

An NTP server and a time zone go into `sn_shared` as `ntp_server`, `tz` and `tz_name`. A fixed address and WPA-Enterprise go into
`sn_wifi` under the key names reserved in `sn_wifilist.h`. Rules for whoever adds to them:

- A reader ignores keys it does not know, and never joins a network whose sign-in (`wnN_sec`) it does not know.
- `wnN_min` is reserved for the lowest security to accept. It is a key of its own because an older reader has to go on joining such a
  network; in `wnN_sec` the value would make it skip the network.
- A launcher that rewrites the list keeps the keys it does not know with their network, up to 512 bytes for each.
- `wifi_ssid` and `wifi_pass` always name a network with a password or an open one, never an Enterprise one.
- What goes beyond one network's keys gets a name of its own in the launcher's NVS, so that an older launcher cannot lose it.

## Which network an app joins

Its own (`wifi_ssid` in the app's settings) first, else the one the launcher used last. When that is not there, `sapp_net` scans and
tries the saved networks in range, used last first and strong ones (-75 dBm or better) before weak ones, then the hidden ones. Open
networks come after all protected ones, however strong they are: anyone can set up an open network with a known name. It looks again
every 30 seconds. A network that accepts the Tab5 but gives no address for 20 seconds is left for the others, if a scan then shows
one of them; otherwise the Tab5 stays and waits. One that a person has just chosen gets the time the app gives it. An empty `wifi_ssid` in the app means no network at all, as before. Apps never change the launcher's list.
