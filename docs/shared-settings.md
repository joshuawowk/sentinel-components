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
| ... with a fixed address each (to be kept), an NTP server and a named time zone | 2,127: too much | 1,700, and 439 stay in `sn_shared` |
| ... 2 of them WPA-Enterprise | 2,719: too much | 2,292 |
| ... all 8 of them WPA-Enterprise | too much | 4,068 |

- **Room:** the planned settings do not fit in `sn_shared`. The own sector has room for all of it, but with 28 bytes left at worst: a
  new field for every network has to be weighed against the Enterprise ones. Networks that do not fit are left out, the ones used
  longest ago first.
- **The radio limits** are in `sn_shared`. Nothing the network list does can push them out now. Besides that, the launcher puts them
  first and uses `sn_shared_encode_fit()`, which leaves out a setting that does not fit instead of all of them.
- **Released apps** read `wifi_ssid` and `wifi_pass` from `sn_shared`. Both stay there and hold the network the launcher used last.
  Those apps neither see nor print the new sector.
- **An older launcher** does not list `sn_wifi` in an app's partition table, so an app never reads a list that launcher doesn't know of.
- **The price:** one more row in each app's partition table and one more sector for the launcher to clear when a network is
  forgotten, sharing is turned off or secrets are wiped. An older launcher cannot clear it or the launcher's own list: use Wipe
  secrets, or forget the other networks, before going back to one.

## Fixed address, NTP server and time zone

Designed together on 2026-12-31 for SENTINEL-177, SENTINEL-184 and SENTINEL-173, so that apps are rebuilt once. The launcher edits all
three, apps only read them.

| Setting | Where | Value | Without it |
|---|---|---|---|
| Fixed address of one network | `sn_wifi`, `wnN_ip` | `address/bits gateway [dns [dns]]`, such as `192.168.1.50/24 192.168.1.1 1.1.1.1` | DHCP |
| ... keep it although its gateway does not answer | `sn_wifi`, `wnN_keep` | `1` | DHCP after 60 seconds |
| NTP server for all networks | `sn_shared`, `ntp_server` | a host name or an IPv4 address, up to 63 characters | `pool.ntp.org` |
| Time zone with daylight saving | `sn_shared`, `tz` and `tz_name` | the rule as POSIX writes it, up to 47 characters (`CET-1CEST,M3.5.0,M10.5.0/3`), and its name (`Europe/Berlin`) | `tz_h` |

**What an app or launcher does that does not know a setting**

- `wnN_ip`: it uses DHCP. A launcher from v0.1.40 on keeps the key when it rewrites the list; an older one knows one network only, and
  that one's address stays in the newer launcher's list.
- `ntp_server`: it asks `pool.ntp.org`. Vault already reads this name.
- `tz`: it goes on with `tz_h`. The launcher writes `tz_h` beside `tz` at every start of an app, as the offset of that moment rounded to
  whole hours. Such an app is then up to 30 minutes off in a zone with a half hour, and changes at a daylight saving switch only when it
  starts again.

**Which value wins.** The app's own always wins, also an app's own `tz_h` over the launcher's `tz`. The order is: own `tz`, own `tz_h`,
shared `tz`, shared `tz_h` (`sn_time.h`). A value that is not valid counts as not there. The list of zones is the launcher's; apps get
the finished rule.

**What the C library can do.** On a Tab5 with ESP-IDF 6.1.1, local time was compared with the IANA data for 2027 in 13 zones, a second
before and after each change: daylight saving, half and quarter hours and an hour past midnight (`/26`) are right. A change at a
negative hour (`/-1`, East and West Greenland) comes too early. `sn_tz_ok()` refuses such a rule, so these zones have only `tz_h`.

**The time server has no fallback.** Who sets a server of their own may not want questions to go outside their network, so
`pool.ntp.org` is not asked when it is silent. The launcher (Settings, Date and time) and apps (Wi-Fi screen, `wifi` on the console) say
it after 5 minutes: "The time server 192.168.1.5 doesn't answer. Clock last set 14:02." An app's own value that is not valid counts as
not there: the launcher's server is used, and the public one only when there is none either.

**Fixed address** (`sn_ipv4.h`, `sapp_net/net_addr.h`; the launcher compiles both)

- **Checked when entered:** the address is usable and inside its network, it is not the network's first or last, and the gateway is
  another address inside it. The gateway is required. Without a DNS server the gateway is asked.
- **Per network,** and for Wi-Fi only. USB Ethernet keeps DHCP. Another device with the same address is not detected.
- **Set after the access point has taken the Tab5,** never before: an interface that is up reports a new address at once, and that would
  count for the network before. On leaving, DHCP is switched on again, so no address stays for the next network.
- **A wrong one does not lock anybody out.** The Tab5 asks for the gateway's hardware address (ARP), which also works when the gateway
  does not answer a ping:

| After | What happens |
|---|---|
| the gateway answers, at any time | the address fits; nothing is checked any more until the next connection |
| 15 seconds without an answer | the launcher says so on the screen and offers automatic addresses. "Keep it" sets `wnN_keep` |
| 60 seconds | this connection goes on with DHCP. The setting stays, and the next connection tries it again |
| 10 more seconds without a DHCP server | back to the fixed address, for a network that has neither; no further change. The gateway is still asked, so the note goes when the router is back |

- **With `wnN_keep`** there is no question and no DHCP, in the launcher and in apps, only the note that the gateway does not answer. The
  launcher sets it for "Keep it" and removes it when the address, mask or gateway is changed.
- **Two radios, one address.** When the C6 and a C5 are on the network together (while the app picks one of them), only the C6 has the
  fixed address. The C5 comes up with an automatic one and gets the fixed one when the C6 has left, and the other way round.
- **Names keep resolving.** ESP-IDF forgets the DNS servers of all interfaces when it starts DHCP on one. `net_addr.c` puts them back
  when another interface carries the traffic.
- An app does the same without the question. Its Wi-Fi screen and `wifi` on the console say which address is in use and why.

## For the next settings

WPA-Enterprise goes into `sn_wifi` under the key names reserved in `sn_wifilist.h`. Rules for whoever adds to them:

- A reader ignores keys it does not know, and never joins a network whose sign-in (`wnN_sec`) it does not know.
- `wnN_ip6` is reserved for a fixed IPv6 address.
- The Enterprise keys of one network may take at most about 440 bytes together, names included: an older launcher keeps 512 bytes of all
  it does not know of a network, and drops what goes beyond.
- `wnN_min` is reserved for the lowest security to accept. It is a key of its own because an older reader has to go on joining such a
  network; in `wnN_sec` the value would make it skip the network.
- A launcher that rewrites the list keeps the keys it does not know with their network, up to 512 bytes for each. That includes a value
  it cannot read, such as a `wnN_ip` in a later format: it is kept, and DHCP is used.
- `wifi_ssid` and `wifi_pass` always name a network with a password or an open one, never an Enterprise one.
- What goes beyond one network's keys gets a name of its own in the launcher's NVS, so that an older launcher cannot lose it.

## Which network an app joins

Its own (`wifi_ssid` in the app's settings) first, else the one the launcher used last. When that is not there, `sapp_net` scans and
tries the saved networks in range, used last first and strong ones (-75 dBm or better) before weak ones, then the hidden ones. Open
networks come after all protected ones, however strong they are: anyone can set up an open network with a known name. It looks again
every 30 seconds. A network that accepts the Tab5 but gives no address for 20 seconds is left for the others, if a scan then shows
one of them; otherwise the Tab5 stays and waits. One that a person has just chosen gets the time the app gives it. An empty `wifi_ssid` in the app means no network at all, as before. Apps never change the launcher's list.
