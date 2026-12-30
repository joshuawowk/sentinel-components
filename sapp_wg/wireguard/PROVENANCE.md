# Where the code in this folder comes from

The WireGuard protocol code for `sapp_wg`. It is not under the repository's license: each file
keeps its own.

| Files | Source | License |
|---|---|---|
| `crypto.c`, `crypto.h`, `wireguard.c`, `wireguard.h`, `wireguardif.c`, `wireguardif.h`, `wireguard-platform.c`, `wireguard-platform.h`, `esp_wireguard_err.h`, `esp_wireguard_log.h`, `crypto/refc/blake2s.*`, `crypto/refc/chacha20.*`, `crypto/refc/chacha20poly1305.*`, `crypto/refc/poly1305-donna*` | [esphome-libs/wireguard](https://github.com/esphome-libs/wireguard) 0.4.8, commit `9b7660fed27151abdcbf32b43861044cf4a32497` (2026-10-06): a fork of trombik/esp_wireguard and droscy/esp_wireguard, which grew out of Daniel Hope's wireguard-lwip | BSD-3-Clause, [`LICENSE`](LICENSE) |
| `crypto/refc/x25519.c`, `crypto/refc/x25519.h` | [trombik/esp_wireguard](https://github.com/trombik/esp_wireguard), commit `9217c5be0836e908005301ad2c2d42009e560c0e` (2024-10-10); originally from STROBE by Cryptography Research | MIT, [`crypto/refc/x25519-license.txt`](crypto/refc/x25519-license.txt) |

The first commit that added this folder has the files exactly as they were upstream. Not taken:
`esp_wireguard.c` and `include/esp_wireguard.h` (`../wg.c` does that job), and the libsodium
dependency (X25519 comes from `crypto/refc/x25519.c` instead).

## Changes, each marked `Sentinel` in the code

1. `crypto.h`: X25519 from `crypto/refc/x25519.c` in place of libsodium. That implementation
   does not ignore the top bit of the peer's u-coordinate, as RFC 7748 says to, so
   `wireguard_x25519()` clears it on a copy. RFC 7748's vectors, one with that bit set, are in
   `tests/host/test_wg_core.c`.
2. `wireguardif.c`, `wireguardif_init()`: when the caller names an interface
   (`init_data->bind_netif`), the tunnel sends through it. Upstream always took Wi-Fi first,
   even while the Tab5 is on USB Ethernet with Wi-Fi parked.
3. `wireguardif.c`, receiving: a decrypted packet is accepted when its **source** address is
   among the peer's allowed IPs (the WireGuard paper, and the comment above the code, say
   source). Upstream compared the destination, and so had to list the device's own address as
   an allowed IP; with that, the peer could send packets from any source address.
4. `wireguardif.c`, `wireguardif_init()`: the decoded private key is wiped from the stack.
5. `wireguard.c`, `wireguard_process_initiation_message()`: the rate limit on handshake
   initiations subtracted the wrong way round (`last - now`), so it almost never applied.
6. `wireguardif.c`, `wireguard.h`: when data has gone out and nothing has come back for 15 s
   (`KEEPALIVE_TIMEOUT` + `REKEY_TIMEOUT`), a new handshake starts, as the WireGuard paper's
   section on passive keepalive says (`data_wait_tx`). Upstream kept sending with the old keys
   until they were 120 s old, so a peer that had restarted stayed unreachable for up to two
   minutes.
7. `wireguardif.c`, `wireguardif.h`: the device is found through `wireguardif_device()`, not in `netif->state`, and there is
   one at a time. `wireguardif_fini()` wipes it, with the private key. ESP-IDF 6 takes `netif->state` for its own handle when an interface goes up or down or its link
   changes, unless a bridge or PPP is built in, and crashed.
8. `wireguard-platform.c`: random numbers come from `sapp_random()` (`sapp_core`). Upstream takes them from mbedTLS or PSA, which on the
   ESP32-P4 end at a random number generator without a guaranteed noise source.

## Checks

`tests/host/test_wg_handshake.c` runs a whole handshake between two devices with this code and
compares every message, the transport keys and the first data packet byte for byte with
`tests/host/wg_vectors.h`, which `tests/host/wg_vectors.py` works out from the WireGuard paper
with Python's own BLAKE2s and HMAC and the `cryptography` package's X25519 and
ChaCha20-Poly1305.
