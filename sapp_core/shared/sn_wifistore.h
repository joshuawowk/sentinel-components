/*
 * Keeping the saved networks (sn_wifilist.h) in the launcher's settings, so that a power cut at any moment leaves the
 * list as it was before the change or as it is after it.
 *
 * The list is one entry. Beside it stand the two settings a launcher from before the list reads and writes, wifi_ssid
 * and wifi_pass. Three entries can't change in one step, so a marker says that a change is under way: with it at the
 * start, the list is right and the pair is written again. Without it, a pair that differs is an older launcher's change
 * (sn_wifilist_reconcile()). An empty list is kept as an empty block: no entry at all means there was never a list.
 *
 * Plain C; the launcher gives the functions that read and write, tests/host ones that stop after any write.
 */
#pragma once
#include "sn_wifilist.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *ctx;
    bool (*list_get)(void *ctx, uint8_t *b, size_t *len);           /* *len: room in b, then the entry's length; false: none */
    bool (*list_put)(void *ctx, const uint8_t *b, size_t len);
    bool (*str_get)(void *ctx, const char *key, char *out, size_t cap);     /* false: none */
    bool (*str_put)(void *ctx, const char *key, const char *val);   /* val NULL: erase */
} sn_wifistore_t;

#define SN_WIFISTORE_MARK "wifi_busy"

/* block: SN_WIFI_SIZE bytes of work space; the caller wipes it afterwards. */
/* Read the list. False (l empty): there is none, or it is damaged. */
bool sn_wifistore_read(const sn_wifistore_t *s, uint8_t *block, sn_wifilist_t *l);
/* Write l. False: not all of it was written; the next start puts right what is there. */
bool sn_wifistore_save(const sn_wifistore_t *s, uint8_t *block, const sn_wifilist_t *l);
/* Once at the start: finish or take back an interrupted change, take over an older launcher's. l is the list after it.
 * *cleared: an older launcher forgot its network, so the whole list went. False: a write failed. */
bool sn_wifistore_start(const sn_wifistore_t *s, uint8_t *block, sn_wifilist_t *l, bool *cleared);

#ifdef __cplusplus
}
#endif
