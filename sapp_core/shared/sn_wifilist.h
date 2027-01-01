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
 *   wnN_sec    how to sign in, when it is more than a password. A reader that does not know the value never joins
 *              the network
 *   wnN_ip     a fixed address, "address/bits gateway [dns [dns]]" (sn_ipv4.h); not there, or not readable: DHCP
 *   wnN_keep   "1": a person said to keep that address although its gateway did not answer: no DHCP instead
 * Reserved for later versions:
 *   wnN_ip6    a fixed IPv6 address
 *   wnN_min    the lowest security to accept. A reader that does not know it joins as before; that is why it is not
 *              in wnN_sec
 *   wnN_eap, wnN_id, wnN_user, wnN_ca, wnN_dom    WPA-Enterprise, with wnN_sec "eap". Together at most about 440 bytes,
 *              names included: an older version keeps SN_WIFI_MORE_LEN bytes of all that it does not know of a network
 * Rules for later versions:
 *   - Keys a version does not know stay with their network when it rewrites the list (sn_wifi_net_t, more).
 *   - wifi_ssid and wifi_pass always name a network with a password or an open one, never an Enterprise one: older
 *     launchers and apps join whatever is there.
 *   - A launcher keeps what goes beyond one network's keys under a name of its own in its NVS, so that an older
 *     launcher, which writes the list as it knows it, cannot lose it.
 *
 * Plain C with no ESP-IDF dependency: the launcher compiles this file too, and tests/host checks it on
 * the PC.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sn_ipv4.h"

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
#define SN_WIFI_MORE_LEN   512          /* room for one network's keys that this version does not know */
#define SN_WIFI_NEAR_DBM   (-75)        /* sn_wifilist_order(): weaker than this comes after the others */

typedef struct {
    char ssid[SN_WIFI_SSID_LEN];
    char pass[SN_WIFI_PASS_LEN];        /* "": an open network */
    bool hidden;
    bool foreign;                       /* signs in in a way this version does not know: kept, never joined */
    sn_ip4_t ip;                        /* bits 0: an automatic address */
    bool keep;                          /* ... stays although its gateway does not answer */
    uint16_t more_len;
    char more[SN_WIFI_MORE_LEN];        /* its keys that this version does not know: field, NUL, value, NUL ... */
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

/* The first network this version can join, or -1: the one wifi_ssid and wifi_pass name. */
int sn_wifilist_first(const sn_wifilist_t *l);

/* Take out the networks this version can't join. For apps, which never write the list. */
void sn_wifilist_known(sn_wifilist_t *l);

/* Save a network as the one used last, in place of one of the same name, whose other keys it keeps. A full list loses the one used
 * longest ago: its name goes to dropped ("" when none was; may be NULL). False: the name or the password
 * is too long, or there is no name; l is as before. */
bool sn_wifilist_put(sn_wifilist_t *l, const char *ssid, const char *pass, bool hidden, char dropped[SN_WIFI_SSID_LEN]);

/* Set a network's fixed address; ip NULL or with bits 0: automatic. Its place in the list stays. False when there is no such
 * network, or the address is not a valid one. */
bool sn_wifilist_set_ip(sn_wifilist_t *l, const char *ssid, const sn_ip4_t *ip);

/* Keep its address although the gateway does not answer. Another address ends that. False when it has no fixed address. */
bool sn_wifilist_set_keep(sn_wifilist_t *l, const char *ssid);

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
 * Which networks to try, best first. Protected ones first: those seen, in the list's order, at SN_WIFI_NEAR_DBM or better
 * before weaker ones, then the hidden ones that were not seen. After them the open ones in the same way, however strong
 * they are: anyone can set up an open network with a known name. Returns how many indices are in order.
 */
int sn_wifilist_order(const sn_wifilist_t *l, const sn_wifi_seen_t *seen, int n_seen, uint8_t order[SN_WIFI_MAX]);

/*
 * For a network that took the Tab5 but is slow to give an address: the order without leaving it for nothing. 0 when the scan
 * shows no other network to join: stay, and go on waiting. Else sn_wifilist_order() with the slow one last.
 */
int sn_wifilist_order_slow(const sn_wifilist_t *l, const sn_wifi_seen_t *seen, int n_seen, const char *slow,
                           uint8_t order[SN_WIFI_MAX]);

/* Whether a network that the scan showed comes after order[i]: only then a slow one is left before it has an address. */
bool sn_wifilist_more(const sn_wifilist_t *l, const sn_wifi_seen_t *seen, int n_seen, const uint8_t *order, int m, int i);

/*
 * What to do about a network that does not come up; asked every few seconds. `tries` changes with every new attempt.
 * SN_WIFI_GIVE_UP: with other networks saved, nothing has moved for SN_WIFI_STUCK_MS (the access point took the Tab5 but
 * gives no address): look for another, and leave it when there is one. Not for a network that a person has just entered or
 * chosen: `connecting` is false then. SN_WIFI_RETRY: failed SN_WIFI_RETRY_MS ago: try again.
 */
#define SN_WIFI_STUCK_MS   20000
#define SN_WIFI_RETRY_MS   30000
typedef enum { SN_WIFI_WAIT = 0, SN_WIFI_RETRY, SN_WIFI_GIVE_UP } sn_wifi_act_t;
typedef struct {
    int64_t since;
    int state;
} sn_wifi_watch_t;
sn_wifi_act_t sn_wifi_watch(sn_wifi_watch_t *w, int64_t now_ms, bool connecting, bool failed, int tries, bool others);

/* Zero the list in a way the compiler keeps: it holds passwords. */
void sn_wifilist_wipe(sn_wifilist_t *l);

#ifdef __cplusplus
}
#endif
