/*
 * Sentinel radio protocol: the Wi-Fi promiscuous (monitor) mode (SRP_MODE_WIFI_PROMISC),
 * message types 0x2A-0x2C. The C5 goes into monitor mode (unassociated), captures raw 802.11
 * frames on one channel or while hopping, and sends each to the Tab5 as an event. It is a
 * receive-only Wi-Fi capture (promiscuous/monitor) mode, separate from SRP_MODE_WIFI, which runs
 * a connect/netif state machine that would fight unassociated operation. The 802.11 decoding
 * happens on the Tab5.
 *
 * The requests, replies and events are listed in srp_msg.h; this file has the structs and the
 * codecs. Payloads are little-endian and grow only at the end (srp_msg.h). Plain C, no ESP-IDF:
 * the C5 firmware and the Tab5 both compile this file, and tests/host checks it on the PC.
 *
 * What the ESP32-C5 fills into the PROMISC_RX metadata (its radio's receive-control header does
 * not carry the legacy sig_mode/MCS/cwb fields that older Espressif parts do):
 *   - rate        the PHY rate index the radio reports (for an 11b frame, its data rate; for
 *                 other formats, the L-SIG rate field).
 *   - sig_mode    the reception format the radio reports (wifi_rx_bb_format_t): 0 11b, 1 11g/a,
 *                 2 HT (11n), 3 VHT (11ac), 4-7 HE (11ax), 11 VHT MU.
 *   - mcs         0: the ESP32-C5's receive-control header exposes no per-frame MCS.
 *   - bandwidth   0 for a 20 MHz capture, 1 when the frame used a secondary channel (40 MHz),
 *                 following the legacy cwb meaning.
 * A client that only needs the raw frame, RSSI and channel can ignore the three derived fields.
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
    SRP_T_WIFI_PROMISC_CONFIG = 0x2A,
    SRP_T_WIFI_PROMISC_RX     = 0x2B,
    SRP_T_WIFI_PROMISC_STATS  = 0x2C,
};

/* Default and hard limits on how much of each frame is kept (srp_wifi_promisc_config_t.snaplen). */
#define SRP_WIFI_PROMISC_SNAP_DEFAULT 512u
#define SRP_WIFI_PROMISC_SNAP_MAX     1500u
#define SRP_WIFI_PROMISC_HOP_DEFAULT  250u      /* dwell ms per channel when hopping, if 0 is asked */

/* Bands (config_t.band) */
#define SRP_WIFI_PROMISC_BAND_AUTO 0u
#define SRP_WIFI_PROMISC_BAND_2G   1u
#define SRP_WIFI_PROMISC_BAND_5G   2u

/* Secondary channel (config_t.secondary, rx_t.secondary) */
#define SRP_WIFI_PROMISC_SEC_NONE  0u
#define SRP_WIFI_PROMISC_SEC_ABOVE 1u
#define SRP_WIFI_PROMISC_SEC_BELOW 2u

/* config_t.filter_mask: which frame types the radio hands over. Bit positions match ESP-IDF's
 * WIFI_PROMIS_FILTER_MASK_* so the C5 passes the mask through to the driver; 0 means the C5's
 * default (management frames only). */
#define SRP_WIFI_PROMISC_F_MGMT       (1u << 0)
#define SRP_WIFI_PROMISC_F_CTRL       (1u << 1)
#define SRP_WIFI_PROMISC_F_DATA       (1u << 2)
#define SRP_WIFI_PROMISC_F_MISC       (1u << 3)
#define SRP_WIFI_PROMISC_F_DATA_MPDU  (1u << 4)
#define SRP_WIFI_PROMISC_F_DATA_AMPDU (1u << 5)
#define SRP_WIFI_PROMISC_F_FCSFAIL    (1u << 6)
#define SRP_WIFI_PROMISC_F_ALL        0x7Fu      /* every bit this protocol names */

/* config_t.flags */
#define SRP_WIFI_PROMISC_CF_HOP 0x01u   /* hop across the band's channels, hop_dwell_ms on each */

/* rx_t.pkt_type: the 802.11 frame class the driver reported. */
#define SRP_WIFI_PROMISC_PKT_MGMT 0u
#define SRP_WIFI_PROMISC_PKT_CTRL 1u
#define SRP_WIFI_PROMISC_PKT_DATA 2u
#define SRP_WIFI_PROMISC_PKT_MISC 3u

/* --- 0x2A PROMISC_CONFIG --- */
typedef struct {
    uint8_t channel;        /* 1-14 or 36-177 */
    uint8_t secondary;      /* SRP_WIFI_PROMISC_SEC_* */
    uint8_t band;           /* SRP_WIFI_PROMISC_BAND_* */
    uint16_t filter_mask;   /* SRP_WIFI_PROMISC_F_*; 0: management only */
    uint16_t snaplen;       /* bytes kept per frame; 0: the C5's default */
    uint8_t flags;          /* SRP_WIFI_PROMISC_CF_* */
    uint16_t hop_dwell_ms;  /* per channel while hopping; 0: SRP_WIFI_PROMISC_HOP_DEFAULT */
} srp_wifi_promisc_config_t;
#define SRP_WIFI_PROMISC_CONFIG_LEN 10u

/* --- 0x2B PROMISC_RX (event only) --- */
typedef struct {
    uint32_t timestamp_us;  /* C5 clock, wraps */
    int8_t rssi;
    int8_t noise_floor;
    uint8_t channel;
    uint8_t secondary;      /* SRP_WIFI_PROMISC_SEC_* */
    uint8_t rate;
    uint8_t sig_mode;
    uint8_t mcs;
    uint8_t bandwidth;
    uint8_t pkt_type;       /* SRP_WIFI_PROMISC_PKT_* */
    uint16_t orig_len;      /* the frame's length on air, FCS included */
    uint16_t cap_len;       /* bytes that follow; <= orig_len and <= snaplen */
    const uint8_t *bytes;   /* points into the payload it was read from */
} srp_wifi_promisc_rx_t;
#define SRP_WIFI_PROMISC_RX_HDR_LEN 17u

/* --- 0x2C PROMISC_STATS --- */
typedef struct {
    uint32_t rx_frames;     /* frames sent to the Tab5 */
    uint32_t rx_dropped;    /* lost: the queue to the link was full, or the heap was low */
    uint32_t filtered;      /* held back on the C5 (0: the hardware filter does the filtering) */
    uint8_t channel;
    uint8_t receiving;
} srp_wifi_promisc_stats_t;
#define SRP_WIFI_PROMISC_STATS_LEN 14u

size_t srp_wifi_promisc_config_put(uint8_t *out, size_t cap, const srp_wifi_promisc_config_t *c);
bool srp_wifi_promisc_config_get(const uint8_t *in, size_t len, srp_wifi_promisc_config_t *c);
/* An event: the header, then cap_len frame bytes. 0 when cap_len is 0, over SRP_WIFI_PROMISC_SNAP_MAX,
 * larger than what one frame can carry, or there is no room. */
size_t srp_wifi_promisc_rx_put(uint8_t *out, size_t cap, const srp_wifi_promisc_rx_t *r);
bool srp_wifi_promisc_rx_get(const uint8_t *in, size_t len, srp_wifi_promisc_rx_t *r);
size_t srp_wifi_promisc_stats_put(uint8_t *out, size_t cap, const srp_wifi_promisc_stats_t *s);
bool srp_wifi_promisc_stats_get(const uint8_t *in, size_t len, srp_wifi_promisc_stats_t *s);

/* True for a channel this protocol allows (2.4 GHz 1-14 or 5 GHz 36-177). */
bool srp_wifi_promisc_channel_ok(uint8_t channel);

#ifdef __cplusplus
}
#endif
