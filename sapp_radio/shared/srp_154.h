/*
 * Sentinel radio protocol: the raw IEEE 802.15.4 mode (SRP_MODE_802154), message types 0x10-0x1F.
 *
 * The C5 receives every frame on one channel (promiscuous: no address filter, no acks sent) and
 * sends each to the Tab5 as an event; it scans channels for energy; and it sends single frames
 * (a beacon request, for example) at a capped power. Zigbee, Thread and Matter decoding happens
 * on the Tab5. Payloads are little-endian and grow only at the end (srp_msg.h).
 *
 *   type  name           request                         reply / event
 *   0x10  154_CONFIG     srp_154_config_t (8 bytes)      srp_154_config_t as applied
 *   0x11  154_RX         u8 on (1 start, 0 stop)         empty; while on, 0x11 events: one frame
 *   0x12  154_ED_SCAN    srp_154_ed_req_t (6 bytes)      empty; then one 0x12 event: the result
 *   0x13  154_TX         u8 flags, then the frame        u8 result (srp_154_tx_result_t)
 *   0x14  154_STATS      empty                           srp_154_stats_t
 *
 * 154_RX event (srp_154_frame_t): u32 timestamp_us (the C5's clock, wraps after about 71
 * minutes), i8 rssi dBm, u8 lqi, u8 channel, u8 flags (SRP_154_FRAME_*), then the PSDU: the MAC
 * frame as received, its 2-byte FCS included, 1 to 127 bytes. The C5 drops frames whose FCS is
 * wrong unless SRP_154_CFG_BAD_FCS is set, and then marks them.
 *
 * 154_ED_SCAN event (srp_154_ed_t): u8 count, then count pairs of u8 channel, i8 dBm (the
 * highest energy seen on that channel during the dwell). A scan while receiving pauses the
 * capture and resumes it on the configured channel afterwards.
 *
 * 154_TX: u8 flags (SRP_154_TX_CCA), then the MAC frame without its FCS (the radio adds it),
 * 3 to 125 bytes. The C5 sends it on the configured channel at the configured power, which it
 * caps (srp_154_config_t.tx_dbm comes back capped), and replies once the radio is done.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "srp.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SRP_T_154_CONFIG  = 0x10,
    SRP_T_154_RX      = 0x11,
    SRP_T_154_ED_SCAN = 0x12,
    SRP_T_154_TX      = 0x13,
    SRP_T_154_STATS   = 0x14,
};

#define SRP_154_CH_MIN      11u
#define SRP_154_CH_MAX      26u
#define SRP_154_PSDU_MAX    127u
#define SRP_154_FCS_LEN     2u

/* srp_154_config_t.flags */
#define SRP_154_CFG_BAD_FCS 0x01u   /* also deliver frames with a wrong FCS (marked) */

typedef struct {
    uint8_t channel;        /* 11-26 */
    int8_t tx_dbm;          /* asked for; the reply carries what the C5 will use */
    uint8_t flags;          /* SRP_154_CFG_* */
    uint8_t reserved;
    uint16_t pan_id;        /* for frames the C5 builds itself later; 0xFFFF: none */
    uint16_t short_addr;    /* 0xFFFF: none */
} srp_154_config_t;
#define SRP_154_CONFIG_LEN 8u

/* srp_154_frame_t.flags */
#define SRP_154_FRAME_BAD_FCS 0x01u

typedef struct {
    uint32_t timestamp_us;
    int8_t rssi;
    uint8_t lqi;
    uint8_t channel;
    uint8_t flags;
    uint8_t len;            /* PSDU length, FCS included */
    const uint8_t *psdu;    /* points into the payload it was read from */
} srp_154_frame_t;
#define SRP_154_FRAME_HDR_LEN 8u

typedef struct {
    uint32_t channel_mask;  /* bit n = channel n, 11-26 */
    uint16_t dwell_ms;      /* per channel, 1-1000 */
} srp_154_ed_req_t;
#define SRP_154_ED_REQ_LEN 6u

typedef struct {
    uint8_t count;
    uint8_t channel[16];
    int8_t dbm[16];
} srp_154_ed_t;

#define SRP_154_TX_CCA 0x01u    /* listen first; give up if the channel is busy */

typedef enum {
    SRP_154_TX_OK        = 0,
    SRP_154_TX_NO_ACK    = 1,   /* the frame asked for an ack and none came */
    SRP_154_TX_CCA_BUSY  = 2,
    SRP_154_TX_ABORTED   = 3,
    SRP_154_TX_TIMEOUT   = 4,
} srp_154_tx_result_t;

typedef struct {
    uint32_t rx_frames;     /* frames sent to the Tab5 */
    uint32_t rx_dropped;    /* frames lost because the queue to the link was full */
    uint32_t rx_bad_fcs;
    uint32_t tx_frames;
    uint32_t tx_failed;
    uint8_t channel;
    uint8_t receiving;
} srp_154_stats_t;
#define SRP_154_STATS_LEN 22u

size_t srp_154_config_put(uint8_t *out, size_t cap, const srp_154_config_t *c);
bool srp_154_config_get(const uint8_t *in, size_t len, srp_154_config_t *c);
/* An event payload: the header, then len PSDU bytes. 0 when len is 0 or over 127, or no room. */
size_t srp_154_frame_put(uint8_t *out, size_t cap, const srp_154_frame_t *f);
bool srp_154_frame_get(const uint8_t *in, size_t len, srp_154_frame_t *f);
size_t srp_154_ed_req_put(uint8_t *out, size_t cap, const srp_154_ed_req_t *r);
bool srp_154_ed_req_get(const uint8_t *in, size_t len, srp_154_ed_req_t *r);
size_t srp_154_ed_put(uint8_t *out, size_t cap, const srp_154_ed_t *e);
bool srp_154_ed_get(const uint8_t *in, size_t len, srp_154_ed_t *e);
size_t srp_154_stats_put(uint8_t *out, size_t cap, const srp_154_stats_t *s);
bool srp_154_stats_get(const uint8_t *in, size_t len, srp_154_stats_t *s);

/* True for a channel mask that names only channels 11-26 and at least one of them. */
bool srp_154_mask_ok(uint32_t mask);
/* The IEEE 802.15.4 FCS (CRC-16/KERMIT) over len bytes. */
uint16_t srp_154_fcs(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
