/*
 * Saved Wi-Fi networks: the list the launcher (sentinel-bootloader) keeps and hands to every app, so
 * that the Tab5 joins whichever of them is in range.
 *
 * The launcher edits the list, apps only read it. Before it starts an app the launcher writes the list to
 * a 4 KiB flash sector of its own and lists that sector in the app's partition table as the data partition
 * SN_WIFI_LABEL. With sharing off, or without a saved network, the sector is erased. The network the
 * launcher used last also stays in the settings block (sn_shared.h, wifi_ssid and wifi_pass): that is all
 * an app from before this list reads.
 *
 * Why not in the settings block: eight full-length networks do not fit there beside the other settings,
 * and that block carries the radio limits (docs/shared-settings.md has the numbers).
 *
 * The sector holds one block in sn_shared.h's format. Its keys, N from 0 (used last) to SN_WIFI_MAX - 1:
 *   wnN_ssid   the name, 1 to 32 bytes; a network without one is skipped
 *   wnN_pass   the password or the 64-digit key; not there for an open network
 *   wnN_hid    "1": the network was not in a scan, so it is tried without having been seen
 *   wnN_sec    how to sign in, when it is more than a password. A reader skips a network whose wnN_sec it
 *              does not know
 * Reserved, for a later version (a reader ignores keys it does not know):
 *   wnN_ip     a fixed address: "address/bits gateway dns dns"
 *   wnN_eap, wnN_id, wnN_user, wnN_ca, wnN_dom    WPA-Enterprise, with wnN_sec "eap"
 *
 * Plain C with no ESP-IDF dependency: the launcher compiles this file too, and tests/host checks it on
 * the PC.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SN_WIFI_LABEL      "sn_wifi"
#define SN_WIFI_OFFSET     0xB000u      /* in the launcher's reserved range below the pool */
#define SN_WIFI_SIZE       0x1000u
#define SN_WIFI_SUBTYPE    0x57u        /* data partition subtype ('W'); look it up by label */
#define SN_WIFI_MAX        8
#define SN_WIFI_SSID_LEN   33           /* with the NUL */
#define SN_WIFI_PASS_LEN   65
#define SN_WIFI_NEAR_DBM   (-75)        /* sn_wifilist_order(): weaker than this comes after the others */

typedef struct {
    char ssid[SN_WIFI_SSID_LEN];
    char pass[SN_WIFI_PASS_LEN];        /* "": an open network */
    bool hidden;
} sn_wifi_net_t;

typedef struct {
    int n;
    sn_wifi_net_t net[SN_WIFI_MAX];     /* used last first */
} sn_wifilist_t;

/* One name of a scan. */
typedef struct {
    char ssid[SN_WIFI_SSID_LEN];
    int8_t rssi;
} sn_wifi_seen_t;

/* Encode l into out (cap bytes, at most SN_WIFI_SIZE). Returns the block's length, or -1 when not even an
 * empty block fits. Networks that do not fit are left out whole, the ones used longest ago first;
 * *left_out (may be NULL) says how many. */
int sn_wifilist_encode(const sn_wifilist_t *l, uint8_t *out, size_t cap, int *left_out);

/* Decode a block. False (l empty) when it is not a valid one. */
bool sn_wifilist_decode(const uint8_t *blob, size_t len, sn_wifilist_t *l);

/* The network's index, or -1. */
int sn_wifilist_find(const sn_wifilist_t *l, const char *ssid);

/* Save a network as the one used last, in place of one of the same name. A full list loses the one used
 * longest ago: its name goes to dropped ("" when none was; may be NULL). False: the name or the password
 * is too long, or there is no name; l is as before. */
bool sn_wifilist_put(sn_wifilist_t *l, const char *ssid, const char *pass, bool hidden, char dropped[SN_WIFI_SSID_LEN]);

/* False when there is no such network. */
bool sn_wifilist_remove(sn_wifilist_t *l, const char *ssid);

/*
 * The one network in wifi_ssid / wifi_pass, against the list: a launcher from before the list changes only
 * that pair. Another network, or another password, in the pair was saved by it: it goes to the front. No
 * pair (ssid NULL or ""): that launcher forgot its network, or wiped its secrets, and the list goes too.
 * True when l changed.
 */
bool sn_wifilist_reconcile(sn_wifilist_t *l, const char *ssid, const char *pass);

/*
 * Which networks to try, best first: the ones seen, in the list's order, those at SN_WIFI_NEAR_DBM or
 * better before weaker ones; then the hidden ones that were not seen. Returns how many indices are in order.
 */
int sn_wifilist_order(const sn_wifilist_t *l, const sn_wifi_seen_t *seen, int n_seen, uint8_t order[SN_WIFI_MAX]);

/* Zero the list in a way the compiler keeps: it holds passwords. */
void sn_wifilist_wipe(sn_wifilist_t *l);

#ifdef __cplusplus
}
#endif
