/*
 * Plain-C codecs of sapp_thread, built for the PC by the host tests (tests/host/test_thread.c):
 * the operational dataset as MeshCoP TLVs (the hex a user types or a QR code holds), and the small
 * decodings of table entries (RLOC16, link margin).
 *
 * The network key and the PSKc are parsed and formatted (a join needs them) but never described:
 * thc_describe() says only whether they are present. Nothing in sapp_thread logs them.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THC_TLVS_MAX 254    /* OT_OPERATIONAL_DATASET_MAX_LENGTH */

/* MeshCoP TLV types used (OpenThread include/openthread/dataset.h, Thread 1.4 section 8.10). */
enum {
    THC_TLV_CHANNEL = 0,
    THC_TLV_PANID = 1,
    THC_TLV_EXTPANID = 2,
    THC_TLV_NETWORKNAME = 3,
    THC_TLV_PSKC = 4,
    THC_TLV_NETWORKKEY = 5,
    THC_TLV_MESHLOCALPREFIX = 7,
    THC_TLV_SECURITYPOLICY = 12,
    THC_TLV_ACTIVETIMESTAMP = 14,
    THC_TLV_PENDINGTIMESTAMP = 51,
    THC_TLV_DELAYTIMER = 52,
    THC_TLV_CHANNELMASK = 53,
};

typedef struct {
    bool has_channel, has_pan_id, has_ext_pan_id, has_name, has_pskc, has_network_key, has_mesh_local,
        has_policy, has_active_ts, has_channel_mask;
    uint8_t channel_page;
    uint16_t channel;
    uint16_t pan_id;
    uint8_t ext_pan_id[8];
    char name[17];              /* 1 to 16 bytes, NUL-terminated here */
    uint8_t pskc[16];
    uint8_t network_key[16];
    uint8_t mesh_local[8];      /* the /64 prefix */
    uint16_t rotation_hours;
    uint8_t policy_flags[2];    /* the second byte only when policy_len is 4 */
    uint8_t policy_len;         /* 3 or 4: the TLV's length */
    uint64_t active_seconds;    /* 48 bits */
    uint16_t active_ticks;      /* 15 bits */
    bool active_authoritative;
    uint32_t channel_mask;      /* page 0, bit n = channel n */
    int unknown;                /* TLVs of other types, skipped */
} thc_dataset_t;

typedef enum {
    THC_OK = 0,
    THC_ERR_HEX,        /* not an even number of hex digits */
    THC_ERR_LONG,       /* more than 254 bytes */
    THC_ERR_TLV,        /* a TLV runs past the end, or a known one has the wrong length */
    THC_ERR_MISSING,    /* a join needs channel, PAN ID, extended PAN ID, name, network key, mesh-local prefix, active timestamp */
} thc_err_t;

/* Hex digits (upper or lower case; spaces, colons and dashes between pairs are skipped) to bytes.
 * Returns the byte count, or -1 for bad hex or too small a buffer. */
int thc_hex_to_bin(const char *hex, uint8_t *out, size_t cap);
/* Lower-case hex, NUL-terminated. Returns the length written (2n), 0 if cap < 2n + 1. */
size_t thc_bin_to_hex(const uint8_t *in, size_t n, char *out, size_t cap);

/* TLVs to fields. Unknown types are skipped and counted. */
thc_err_t thc_parse(const uint8_t *tlvs, size_t n, thc_dataset_t *ds);
/* thc_parse and the check that the fields a join needs are there. */
thc_err_t thc_parse_for_join(const uint8_t *tlvs, size_t n, thc_dataset_t *ds);
/* Fields to TLVs, in type order. Returns the length, 0 if it does not fit or a field is out of range. */
size_t thc_format(const thc_dataset_t *ds, uint8_t *out, size_t cap);
/* One line for a log or a screen: name, channel, PAN, extended PAN, mesh-local prefix, timestamp,
 * and "network key set" / "PSKc set" without their values. Returns the length. */
size_t thc_describe(const thc_dataset_t *ds, char *out, size_t cap);
const char *thc_err_str(thc_err_t e);

/* ---- table entries ---- */

/* Router id of an RLOC16 (top 6 bits) and child id (low 9 bits; 0 for the router itself). */
static inline uint8_t thc_rloc_router(uint16_t rloc16) { return (uint8_t)(rloc16 >> 10); }
static inline uint16_t thc_rloc_child(uint16_t rloc16) { return rloc16 & 0x1FF; }
static inline uint16_t thc_router_rloc(uint8_t router_id) { return (uint16_t)(router_id << 10); }
/* Link quality 0..3 from a link margin in dB (Thread 1.4 table 4-2, as OpenThread's LinkQualityForLinkMargin). */
uint8_t thc_link_quality(int margin_db);
/* Link margin in dB of an RSSI against the noise floor (0 when the RSSI is unknown, 127). */
int thc_link_margin(int8_t rssi, int8_t noise_floor);

#ifdef __cplusplus
}
#endif
