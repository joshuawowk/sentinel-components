/*
 * App handoff: one app asks Sentinel's launcher to start another app with a short argument
 * ("open KVM on 10.0.0.5"), and the app it starts reads that argument.
 *
 * The launcher keeps a 4 KiB mailbox sector in its reserved range below the pool and lists it in
 * every app's partition table as the data partition SN_HANDOFF_LABEL. The sector holds at most
 * one block in the sn_shared.h format (version 1), carrying one of two messages:
 *
 *   request   app to launcher   to=<app>  [arg=<text>]
 *       Written by the app that asks, just before it returns to the launcher. <app> is the app
 *       to start: its ESP-IDF project name (esp_app_desc_t project_name, "sentinel-kvm"), or the
 *       name the launcher shows for it ("Sentinel KVM", any case).
 *   delivery  launcher to app   for=<project>  [from=<project>]  [arg=<text>]
 *       Written by the launcher just before it starts the app a request named: `for` is the
 *       started app's project name, `from` the project name of the app that asked.
 *
 * Whoever starts next takes the block and erases the sector, so a message is read once: the
 * launcher at each of its starts, an app when it starts (sapp_core: sapp_init). An app drops a
 * delivery whose `for` is not its own project. Values are 1 to SN_SHARED_VAL_MAX bytes of any
 * text without NUL; an empty argument is left out.
 *
 * Plain C with no ESP-IDF dependency: the launcher compiles this file too, and tests/host checks
 * it on the PC.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sn_shared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SN_HANDOFF_LABEL    "sn_handoff"
#define SN_HANDOFF_OFFSET   0xA000u     /* in the launcher's reserved range below the pool */
#define SN_HANDOFF_SIZE     0x1000u
#define SN_HANDOFF_SUBTYPE  0x48u       /* data partition subtype ('H'); look it up by label */

typedef enum {
    SN_HANDOFF_NONE = 0,                /* blank, damaged, or neither message */
    SN_HANDOFF_REQUEST,
    SN_HANDOFF_DELIVERY,
} sn_handoff_kind_t;

typedef struct {
    sn_handoff_kind_t kind;
    char app[SN_SHARED_VAL_MAX + 1];    /* request: `to`; delivery: `for` */
    char from[SN_SHARED_VAL_MAX + 1];   /* delivery: `from`, "" when absent */
    char arg[SN_SHARED_VAL_MAX + 1];    /* "" when absent */
} sn_handoff_t;

/* Encode a request (arg may be NULL or ""). Returns the block length, or -1 when `to` is empty
 * or a value is too long or does not fit in cap. */
int sn_handoff_request(const char *to, const char *arg, uint8_t *out, size_t cap);

/* Encode a delivery (from and arg may be NULL or ""). Returns the block length, or -1. */
int sn_handoff_delivery(const char *for_project, const char *from, const char *arg, uint8_t *out, size_t cap);

/* Read the block in blob[0..len): its kind, with out filled for a request or a delivery. A block
 * with both `to` and `for`, or with an empty one, is SN_HANDOFF_NONE. out may be NULL. */
sn_handoff_kind_t sn_handoff_parse(const uint8_t *blob, size_t len, sn_handoff_t *out);

/* True when hdr (the sector's first len bytes) is erased flash: there is nothing to take or erase. */
bool sn_handoff_blank(const uint8_t *hdr, size_t len);

#ifdef __cplusplus
}
#endif
