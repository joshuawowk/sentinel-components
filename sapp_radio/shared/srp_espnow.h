/*
 * Sentinel radio protocol: the ESP-NOW mode (SRP_MODE_ESPNOW), message types 0x40-0x43.
 *
 * A plain pipe for ESP-NOW frames. The C5 sends the bytes the Tab5 gives it and passes on every
 * frame it hears on one channel; it adds no framing, keeps no keys and does no crypto. Whatever
 * encrypts or authenticates the frames does it inside the payload, on the Tab5 and on the peer.
 * Payloads are little-endian and grow only at the end (srp_msg.h). Layouts of every request,
 * reply and event are in srp_msg.h.
 *
 * 0x40 ESPNOW_CONFIG: the channel and an optional receive filter (srp_espnow_config_t).
 * 0x41 ESPNOW_SEND: one frame to a MAC address, or to everyone (srp_espnow_send_t). The reply
 *      carries the send ID the C5 gave the frame (u16, counting up from 1, wrapping). Later the C5
 *      sends an event of the same type with that ID and what happened (srp_espnow_sent_t). A
 *      broadcast has no acknowledgment, so "delivered" means only that the radio sent it.
 * 0x42 ESPNOW_RX, an event only: one per received frame (srp_espnow_rx_t). A request of this
 *      type gets SRP_ERR_UNKNOWN.
 * 0x43 ESPNOW_STAT: counters, the channel and the C5's own station MAC (srp_espnow_stat_t).
 *
 * Counters: rx counts frames sent on to the Tab5; rx_dropped frames lost because the queue to
 * the link was full (or the link failed); rx_filtered frames the filter held back, so the C5
 * heard rx + rx_dropped + rx_filtered. tx counts sends reported delivered, tx_fail sends reported
 * failed or refused by the radio driver.
 *
 * Channels (srp_espnow_channel_ok): in US/Canada 2.4 GHz 1-11 and 5 GHz 36, 40, 44, 48, 149, 153,
 * 157, 161 and 165 (no DFS channels). Licensed Laboratory takes 1-14 and 36-177, and the radio
 * driver has the last word on what the chip accepts.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "srp.h"
#include "srp_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SRP_T_ESPNOW_CONFIG = 0x40,
    SRP_T_ESPNOW_SEND   = 0x41,
    SRP_T_ESPNOW_RX     = 0x42,
    SRP_T_ESPNOW_STAT   = 0x43,
};

#define SRP_ESPNOW_MAC_LEN      6u
#define SRP_ESPNOW_FILTER_MAX   8u
#define SRP_ESPNOW_DATA_MAX     250u    /* the most one ESP-NOW frame carries here */

/* srp_espnow_config_t.flags. The other bits are reserved and must be 0. */
#define SRP_ESPNOW_CFG_FILTER   0x01u   /* deliver only frames whose payload starts with the filter */

/* srp_espnow_sent_t.status */
#define SRP_ESPNOW_SENT_OK      0u      /* delivered and acknowledged (broadcast: sent) */
#define SRP_ESPNOW_SENT_FAILED  1u

typedef struct {
    uint8_t channel;
    uint8_t flags;                              /* SRP_ESPNOW_CFG_* */
    uint8_t filter_len;                         /* 0-8 */
    uint8_t filter[SRP_ESPNOW_FILTER_MAX];      /* used only with SRP_ESPNOW_CFG_FILTER */
} srp_espnow_config_t;
#define SRP_ESPNOW_CONFIG_HDR_LEN 3u            /* channel, flags, filter length */

typedef struct {
    uint8_t dest[SRP_ESPNOW_MAC_LEN];           /* ff:ff:ff:ff:ff:ff is a broadcast */
    uint8_t len;                                /* 1-250 */
    const uint8_t *data;                        /* from get(): points into the payload it was read from */
} srp_espnow_send_t;
#define SRP_ESPNOW_SEND_HDR_LEN 6u              /* the MAC address */
#define SRP_ESPNOW_SEND_REPLY_LEN 2u            /* u16 send ID */

typedef struct {
    uint16_t send_id;
    uint8_t status;                             /* SRP_ESPNOW_SENT_* */
} srp_espnow_sent_t;
#define SRP_ESPNOW_SENT_LEN 3u

typedef struct {
    uint8_t src[SRP_ESPNOW_MAC_LEN];
    int8_t rssi;                                /* dBm */
    uint8_t channel;
    uint32_t t_ms;                              /* the C5's uptime in ms when the frame arrived; wraps */
    uint8_t len;                                /* 1-250 */
    const uint8_t *data;                        /* from get(): points into the payload it was read from */
} srp_espnow_rx_t;
#define SRP_ESPNOW_RX_HDR_LEN 12u               /* up to the payload */

typedef struct {
    uint32_t rx;
    uint32_t rx_dropped;
    uint32_t rx_filtered;
    uint32_t tx;
    uint32_t tx_fail;
    uint8_t channel;
    uint8_t own_mac[SRP_ESPNOW_MAC_LEN];
} srp_espnow_stat_t;
#define SRP_ESPNOW_STAT_LEN 27u

/* Every put returns the bytes written, or 0 when a field is out of range or cap is too small.
 * Every get returns false for a payload that is too short or has a field out of range; a longer
 * payload than the layout needs is read the same, except where the payload's own length is the
 * data (send and rx), which must stay within its bounds. */
size_t srp_espnow_config_put(uint8_t *out, size_t cap, const srp_espnow_config_t *c);
bool srp_espnow_config_get(const uint8_t *in, size_t len, srp_espnow_config_t *c);
size_t srp_espnow_send_put(uint8_t *out, size_t cap, const srp_espnow_send_t *s);
bool srp_espnow_send_get(const uint8_t *in, size_t len, srp_espnow_send_t *s);
size_t srp_espnow_send_id_put(uint8_t *out, size_t cap, uint16_t send_id);
bool srp_espnow_send_id_get(const uint8_t *in, size_t len, uint16_t *send_id);
size_t srp_espnow_sent_put(uint8_t *out, size_t cap, const srp_espnow_sent_t *s);
bool srp_espnow_sent_get(const uint8_t *in, size_t len, srp_espnow_sent_t *s);
size_t srp_espnow_rx_put(uint8_t *out, size_t cap, const srp_espnow_rx_t *r);
bool srp_espnow_rx_get(const uint8_t *in, size_t len, srp_espnow_rx_t *r);
size_t srp_espnow_stat_put(uint8_t *out, size_t cap, const srp_espnow_stat_t *s);
bool srp_espnow_stat_get(const uint8_t *in, size_t len, srp_espnow_stat_t *s);

/* True when `channel` may be used in `region` (srp_region_t; anything but Licensed Laboratory is
 * treated as US/Canada). */
bool srp_espnow_channel_ok(uint8_t region, uint8_t channel);
/* True when the frame passes the receive filter in `c`: no filter flag, or the first
 * filter_len bytes of data equal the filter. */
bool srp_espnow_filter_match(const srp_espnow_config_t *c, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
