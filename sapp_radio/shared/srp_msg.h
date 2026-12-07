/*
 * Sentinel radio protocol: message types and payloads (framing in srp.h).
 *
 * Every request from the Tab5 gets exactly one reply with the same type and seq: SRP_F_REPLY
 * with the payload below, or SRP_F_REPLY | SRP_F_ERROR with an error payload (srp_err_t, then
 * optional text). A payload may grow at the end in a later minor version: a reader accepts a
 * payload longer than it knows and ignores the rest, and rejects a shorter one.
 *
 * Type ranges: 0x01-0x0F link and service; 0x10-0x1F IEEE 802.15.4; 0x20-0x2F Wi-Fi;
 * 0x30-0x3F BLE; 0x40-0x4F ESP-NOW; the SPI modules 0x50-0x57 CC1101, 0x58-0x5F nRF24,
 * 0x60-0x6F LoRa (SX1262 or LR2021); 0x70-0x7F service events; 0x80-0x8F FPV video. A mode's or module's events use
 * its own types with SRP_F_EVENT. The C5 runs one 2.4 GHz job at a time (SRP_T_SET_MODE): Wi-Fi
 * traffic makes it drop 802.15.4 frames.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "srp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SRP_PROTO_MAJOR 1u
#define SRP_PROTO_MINOR 0u

/* The link rate both ends start at, after a restart and after a failed rate change. */
#define SRP_BOOT_BAUD        115200u
/* After a rate change the C5 goes back to the old rate unless a good frame arrives this soon. */
#define SRP_BAUD_CONFIRM_MS  1000u
/* Off the boot rate, the C5 goes back to it after this long without a good frame, so an app
 * that starts later (each app opens the link anew) finds it there. The Tab5 keeps a faster link
 * busy with a ping when it has sent nothing for SRP_KEEPALIVE_MS. */
#define SRP_IDLE_REVERT_MS   3000u
#define SRP_KEEPALIVE_MS     1000u

enum {
    /* request: empty, or u8 major, u8 minor of the Tab5's side. reply: srp_hello_t.
     * Also sent by the C5 as an event when it starts, so the Tab5 sees a restart. */
    SRP_T_HELLO      = 0x01,
    /* request: any bytes. reply: the same bytes. */
    SRP_T_PING       = 0x02,
    /* request: empty. reply: srp_status_t. */
    SRP_T_STATUS     = 0x03,
    /* request: u32 baud, u8 flags (SRP_BAUD_RTSCTS). reply: empty, at the old rate; both ends
     * then switch, and the C5 reverts unless a good frame arrives within SRP_BAUD_CONFIRM_MS. */
    SRP_T_SET_BAUD   = 0x04,
    /* request: empty. reply: empty, then the C5 restarts and sends a hello event. */
    SRP_T_REBOOT     = 0x05,
    /* request: u8 region (srp_region_t), u8 flags (SRP_REGION_SOLD). reply: u8 region now.
     * Licensed Laboratory is refused with SRP_ERR_DENIED when the flags mark a sold unit. */
    SRP_T_SET_REGION = 0x06,
    /* request: u8 mode (srp_mode_t). reply: u8 mode now. Stops the previous mode first. */
    SRP_T_SET_MODE   = 0x07,
    /* event: u8 level (1 error, 2 warning, 3 info), then text. */
    SRP_T_LOG        = 0x7F,
};

/*
 * IEEE 802.15.4 mode (SRP_MODE_802154), 0x10-0x14. Types, structs and codecs: srp_154.h.
 * The C5 receives every frame on one channel (promiscuous: no address filter, no acks).
 *
 *   0x10 154_CONFIG   req: srp_154_config_t, 8 bytes: u8 channel (11-26), i8 tx dBm, u8 flags
 *                     (0x01 deliver frames with a bad FCS), u8 0, u16 PAN ID, u16 short address.
 *                     reply: the same, as applied (tx dBm capped for the region; flags reduced
 *                     to what the radio can do: the ESP32-C5 clears 0x01, it drops bad frames).
 *   0x11 154_RX       req: u8 on (1 start, 0 stop). reply: empty.
 *                     event, one per frame: u32 timestamp us (the C5's clock, wraps), i8 RSSI
 *                     dBm, u8 LQI, u8 channel, u8 flags (0x01 bad FCS), u8 PSDU length, then
 *                     the PSDU, FCS included (1-127 bytes; the C5 appends the FCS it checked).
 *   0x12 154_ED_SCAN  req: u32 channel mask (bit n = channel n), u16 dwell ms per channel
 *                     (1-1000). reply: empty. event when done: u8 count, then count pairs of
 *                     u8 channel, i8 highest dBm. A capture pauses during the scan.
 *   0x13 154_TX       req: u8 flags (0x01 CCA first), then the MAC frame without its FCS
 *                     (3-125 bytes; the radio adds the FCS). reply: u8 result (0 sent, 1 no
 *                     ack, 2 channel busy, 3 aborted, 4 timeout), once the radio is done.
 *   0x14 154_STATS    req: empty. reply: srp_154_stats_t, 22 bytes: u32 frames sent to the
 *                     Tab5, u32 dropped (queue full), u32 bad FCS, u32 frames sent, u32 send
 *                     failures, u8 channel, u8 receiving.
 *
 * Wi-Fi mode (SRP_MODE_WIFI), 0x20-0x29. Types, structs and codecs: srp_wifi.h. The C5 joins
 * one network either with its own IP stack ("local") or as a bridge that passes Ethernet frames
 * to the Tab5 ("bridge"). IP addresses are 4 bytes in network order.
 *
 *   0x20 SCAN       req: u8 bands (1 2.4 GHz, 2 5 GHz, 0 both), u8 flags (1 passive, 2 hidden
 *                   too), u16 dwell ms per channel (0 default), u8 channel (0 all). reply: empty.
 *                   event when done: u16 networks found, u8 status (0 done, 1 failed).
 *   0x21 SCAN_GET   req: u16 offset, u8 max (0 as many as fit). reply: u16 total, u8 n, then n
 *                   52-byte records: bssid[6], u8 ssid length, ssid[32], u8 channel, u8 second
 *                   (0 none, 1 above, 2 below), i8 RSSI, u8 authmode, u8 pairwise cipher, u8
 *                   group cipher, u8 PHY bits, u8 bandwidth, u8 caps (1 WPS, 2 FTM responder,
 *                   4 FTM initiator, 8 DPP), char country[2], u8 BSS color, u8 centre channel.
 *   0x22 CONNECT    req, 106 bytes: u8 flags (1 BSSID only, 2 bridge, 4 5 GHz only, 8 2.4 GHz
 *                   only, 0x10 802.11k/v, 0x20 802.11r, 0x40 PMF required), u8 channel hint,
 *                   bssid[6], u8 ssid length, ssid[32], u8 passphrase length (0, 8-64),
 *                   passphrase[64]. reply: empty; progress comes as STATE events.
 *   0x23 DISCONNECT req: empty. reply: empty.
 *   0x24 STATE      req: empty. reply and event (on every change, roams included), 74 bytes:
 *                   u8 state (0 idle, 1 connecting, 2 connected, 3 got IP, 4 disconnected), u8
 *                   reason, u8 flags (1 bridge, 2 802.11k, 4 802.11v, 8 802.11r asked for, 0x10 PMF), u8
 *                   channel, u8 second, i8 RSSI, u8 PHY bits, u8 bandwidth, u8 authmode,
 *                   bssid[6], u8 ssid length, ssid[32], ip[4], netmask[4], gateway[4], dns[4],
 *                   u32 ms since boot when this state began, mac[6] (the C5's station MAC).
 *   0x25 DATA       bridge mode. req: one Ethernet II frame, 14-1514 bytes, no FCS. reply:
 *                   empty, or SRP_ERR_BUSY when the C5 could not queue it. event: one frame
 *                   received from the network for the Tab5.
 *   0x26 FTM        req: bssid[6], u8 channel, u8 frames (8-64, 0 for 32), u8 burst period
 *                   (100 ms units, 0 for 2). reply: empty. event: bssid[6], u8 status (0 ok,
 *                   1 unsupported, 2 rejected, 3 no response, 4 failed), u8 entries, u32 raw
 *                   RTT ns, u32 estimated RTT ns, u32 distance cm.
 *   0x27 CSI        req: u8 on, u8 LTFs (1 legacy, 2 HT, 4 HE SU; 0 legacy), u16 rate Hz (local
 *                   mode pings the gateway this often; 0 none). reply: empty. event per frame
 *                   from the joined AP: u32 timestamp us, i8 RSSI, i8 noise floor, u8 channel,
 *                   u8 second, u8 rate, u8 flags (1 first four bytes invalid), u16 length, then
 *                   int8 imaginary/real pairs.
 *   0x28 PING       local mode. req: target[4] (0.0.0.0 the gateway), u16 interval ms (0
 *                   stops), u16 payload bytes, u16 count (0 until stopped), u16 timeout ms (0
 *                   for 1000). reply: empty. event per probe: u16 seq, u8 status (0 reply,
 *                   1 timeout, 2 send failed), u8 TTL, u32 RTT us, i8 RSSI, u8 channel.
 *   0x29 CONFIG     req: i8 max tx dBm (2-20, 0 for the C5's cap), u8 flags (1 allow power save),
 *                   char[2] ignored.
 *                   reply: the same as applied, with the country code in use.
 */

/*
 * BLE mode (SRP_MODE_BLE), 0x30-0x3F. Layouts, codecs and the rules are in srp_ble.h; in short:
 *   0x30 SRP_T_BLE_SCAN       request srp_ble_scan_t (5); reply empty; events srp_ble_scan_ev_t
 *   0x31 SRP_T_BLE_CONNECT    request srp_ble_connect_t (11); reply empty; events srp_ble_conn_t (13)
 *   0x32 SRP_T_BLE_DISCONNECT request empty; reply empty
 *   0x33 SRP_T_BLE_DISCOVER   request empty; reply empty; events srp_ble_attr_t (24)
 *   0x34 SRP_T_BLE_READ       request u16 handle; reply empty; event handle, status, value
 *   0x35 SRP_T_BLE_WRITE      request handle, flags, value; reply empty; event handle, status
 *   0x36 SRP_T_BLE_NOTIFY     event only: handle, kind, value
 *   0x37 SRP_T_BLE_INFO       request empty or i8 tx dBm; reply srp_ble_info_t (27)
 *   0x38 SRP_T_MESH_START     request srp_mesh_start_t (3); reply srp_mesh_started_t (8)
 *   0x39 SRP_T_MESH_STOP      request u8 flags; reply empty
 *   0x3A SRP_T_MESH_UNPROV    event only: srp_mesh_unprov_t (27)
 *   0x3B SRP_T_MESH_PROV      request srp_mesh_prov_t (28); reply empty; event srp_mesh_prov_ev_t (20)
 *   0x3C SRP_T_MESH_NODES     request u16 first; reply total, count, srp_mesh_node_t records (24)
 *   0x3D SRP_T_MESH_CFG       request op, destination, params; reply empty; event srp_mesh_ev_t
 *   0x3E SRP_T_MESH_MSG       request op, destination, app key index, params; reply empty; event
 *   0x3F SRP_T_MESH_ADMIN     request op, params; reply inline (KEYS: srp_mesh_keys_t, 38)
 */

/*
 * ESP-NOW mode (SRP_MODE_ESPNOW), 0x40-0x43. Types, structs and codecs: srp_espnow.h. A plain pipe
 * for ESP-NOW frames: the C5 sends the bytes it is given and passes on what it hears; the peers
 * encrypt their own payloads, so the C5 keeps no keys and does no crypto. MAC addresses are 6
 * bytes in transmit order. Every request answers SRP_ERR_MODE unless the mode runs.
 *
 *   0x40 CONFIG   req: u8 channel, u8 flags (0x01 deliver only frames whose payload starts with the
 *                 filter; the other bits must be 0), u8 filter length (0-8), filter[length].
 *                 reply: empty. The channel may change while running. US/Canada: 2.4 GHz 1-11 and
 *                 5 GHz 36, 40, 44, 48, 149, 153, 157, 161, 165; Licensed Laboratory: any channel
 *                 the chip accepts. A channel the region does not allow gets SRP_ERR_DENIED; a
 *                 channel that does not exist, or a reserved flag bit, SRP_ERR_BAD_PAYLOAD.
 *                 The mode starts on channel 1 with no filter.
 *   0x41 SEND     req: dest[6] (ff:ff:ff:ff:ff:ff is a broadcast), then the payload, 1-250 bytes.
 *                 reply: u16 send ID, assigned by the C5 and counting up from 1. SRP_ERR_BUSY when
 *                 too many sends wait, SRP_ERR_DENIED when the channel is not allowed in the
 *                 region now in force. Unicast frames use an unencrypted peer that the C5 adds
 *                 itself (16 at most, the least recently used makes room).
 *                 event, when the radio driver reports the frame: u16 send ID, u8 status (0
 *                 delivered and acknowledged, for a broadcast just sent; 1 failed).
 *   0x42 RX       event only, one per received frame that passes the filter: src[6], i8 RSSI dBm,
 *                 u8 channel, u32 C5 uptime ms, then the payload, 1-250 bytes. A request of this
 *                 type gets SRP_ERR_UNKNOWN.
 *   0x43 STAT     req: empty. reply, 27 bytes: u32 frames sent on to the Tab5, u32 dropped (queue
 *                 full), u32 held back by the filter, u32 sends delivered, u32 sends failed,
 *                 u8 channel, own MAC[6] (the C5's station address).
 */

/*
 * CC1101 module, 0x50-0x57 (SRP_CAP_CC1101). Field-by-field layouts, codecs and the transmit
 * rules are in srp_cc1101.h; in short:
 *   0x50 SRP_T_CC_INFO     request empty; reply srp_cc_info_t (28 bytes)
 *   0x51 SRP_T_CC_CONFIG   request srp_cc_cfg_t (26); reply the values the chip uses (26)
 *   0x52 SRP_T_CC_SWEEP    request srp_cc_sweep_t (18); reply empty; events srp_cc_row_t
 *   0x53 SRP_T_CC_PACKETS  request u8 on; reply empty; events srp_cc_packet_t
 *   0x54 SRP_T_CC_PULSES   request srp_cc_pulses_req_t (16); reply empty; events srp_cc_pulses_t
 *   0x55 SRP_T_CC_RSSI     request srp_cc_rssi_req_t (12); reply empty; events srp_cc_rssi_t
 *   0x56 SRP_T_CC_TX       request srp_cc_tx_t; reply empty, or SRP_ERR_DENIED with the reason;
 *                          event srp_cc_txdone_t (8)
 *   0x57 SRP_T_CC_STOP     request empty; reply empty
 */

/*
 * nRF24 module, 0x58-0x5F (SRP_CAP_NRF24). Field-by-field layouts, codecs, the register builder and
 * the transmit rules are in srp_nrf24.h; in short:
 *   0x58 SRP_T_NRF_INFO    request empty; reply srp_nrf_info_t (18 bytes)
 *   0x59 SRP_T_NRF_CONFIG  request srp_nrf_cfg_t (20); reply the values in use (20)
 *   0x5A SRP_T_NRF_SCAN    request srp_nrf_scan_t (7); reply empty; events srp_nrf_row_t
 *   0x5B SRP_T_NRF_PACKETS request u8 on; reply empty; events srp_nrf_packet_t
 *   0x5C SRP_T_NRF_CARRIER request srp_nrf_carrier_req_t (6); reply empty; events srp_nrf_carrier_t
 *   0x5D SRP_T_NRF_TX      request srp_nrf_tx_t; reply empty, or SRP_ERR_DENIED with the reason;
 *                          event srp_nrf_txdone_t (8)
 *   0x5E SRP_T_NRF_STOP    request empty; reply empty
 *   0x5F SRP_T_NRF_LINK    request u8 op (stop, start srp_nrf_link_t (8), send u8 len + packet);
 *                          reply empty (send: u8 free slots); events srp_nrf_link_ev_t (16) + records
 */

/*
 * FPV video mode (SRP_MODE_FPV), 0x80-0x84 (SRP_CAP_FPV). Receive only: the C5 listens on one
 * channel for an ESP32 camera FPV air unit and sends its video on as JPEG frames, part by part,
 * dropping frames the link cannot carry. Field-by-field layouts and codecs: srp_fpv.h; in short:
 *   0x80 SRP_T_FPV_CONFIG  request srp_fpv_config_t (8: channel, flags, air ID, max frames/s);
 *                          reply the same as applied
 *   0x81 SRP_T_FPV_STAT    request empty; reply srp_fpv_stat_t (60)
 *   0x82 SRP_T_FPV_FRAME   event only: srp_fpv_part_t (8-byte header, then 0-1446 bytes of JPEG)
 *   0x83 SRP_T_FPV_AIR     event only: srp_fpv_air_t (46), the air unit's settings and statistics
 *   0x84 SRP_T_FPV_SCAN    request srp_fpv_scan_t (4); reply u8 channels to visit; event when done:
 *                          u8 count, then srp_fpv_found_t (10 each)
 */

typedef enum {
    SRP_OK              = 0,
    SRP_ERR_UNKNOWN     = 1,    /* the C5 does not know this message type */
    SRP_ERR_BAD_PAYLOAD = 2,    /* payload too short or a value out of range */
    SRP_ERR_BUSY        = 3,
    SRP_ERR_DENIED      = 4,    /* not allowed in this region or on this unit */
    SRP_ERR_UNSUPPORTED = 5,    /* known, but not built into this C5 firmware */
    SRP_ERR_NO_MODULE   = 6,    /* the module it needs is not fitted */
    SRP_ERR_INTERNAL    = 7,
    SRP_ERR_MODE        = 8,    /* needs a radio mode that is not running (SRP_T_SET_MODE) */
} srp_err_t;

/* Failures on the Tab5's side of the link (negative, never sent). */
#define SRP_E_TIMEOUT   (-1)    /* no reply in time */
#define SRP_E_IO        (-2)    /* the transport failed */
#define SRP_E_TOO_BIG   (-3)    /* request longer than SRP_MAX_PAYLOAD */
#define SRP_E_REPLY     (-4)    /* reply too short to decode */
#define SRP_E_BAUD      (-5)    /* the new rate did not work; the link is back on the old one */
#define SRP_E_BUSY      (-6)    /* called from an event callback, or the link is not open */

typedef enum {
    SRP_REGION_NONE    = 0,
    SRP_REGION_US_CA   = 1,     /* default: FCC Part 15 and ISED limits */
    SRP_REGION_LAB     = 2,     /* Licensed Laboratory: no power limits; never on a sold unit */
} srp_region_t;
#define SRP_REGION_SOLD 0x01u   /* SET_REGION flag: the unit was prepared for sale */

typedef enum {
    SRP_MODE_IDLE   = 0,
    SRP_MODE_802154 = 1,        /* raw IEEE 802.15.4: energy scan, frame capture */
    SRP_MODE_OT_RCP = 2,        /* OpenThread radio co-processor (Spinel) */
    SRP_MODE_WIFI   = 3,
    SRP_MODE_BLE    = 4,
    SRP_MODE_ESPNOW = 5,
    SRP_MODE_FPV    = 6,        /* receive an ESP32 camera FPV air unit's video (srp_fpv.h) */
} srp_mode_t;

#define SRP_BAUD_RTSCTS 0x01u

/* What the C5 firmware can do (srp_hello_t.caps). */
#define SRP_CAP_802154  (1u << 0)
#define SRP_CAP_OT_RCP  (1u << 1)
#define SRP_CAP_WIFI    (1u << 2)
#define SRP_CAP_BLE     (1u << 3)
#define SRP_CAP_ESPNOW  (1u << 4)
#define SRP_CAP_PPP     (1u << 5)
#define SRP_CAP_FPV     (1u << 6)
#define SRP_CAP_BLE_MESH (1u << 7)  /* BLE mode with the mesh provisioner (sdkconfig.mesh) */
#define SRP_CAP_CC1101  (1u << 8)   /* fitted and answering */
#define SRP_CAP_NRF24   (1u << 9)
#define SRP_CAP_SX1262  (1u << 10)
#define SRP_CAP_LR2021  (1u << 11)

typedef struct {
    uint8_t proto_major;
    uint8_t proto_minor;
    uint8_t mac[6];             /* the C5's base MAC */
    uint32_t caps;
    uint16_t max_payload;
    uint32_t max_baud;
    uint8_t region;
    uint8_t mode;
    char fw_version[32];        /* NUL-terminated */
} srp_hello_t;
#define SRP_HELLO_LEN 52u

typedef struct {
    uint32_t uptime_ms;
    uint32_t free_heap;
    uint32_t min_free_heap;
    uint32_t rx_frames;         /* good frames the C5 received */
    uint32_t rx_bad;            /* bad headers and CRCs */
    uint32_t rx_skipped;        /* bytes it dropped looking for frames */
    uint32_t baud;
    uint8_t mode;
    uint8_t region;
    uint8_t reset_reason;       /* ESP-IDF esp_reset_reason_t */
} srp_status_t;
#define SRP_STATUS_LEN 31u

size_t srp_hello_put(uint8_t *out, size_t cap, const srp_hello_t *h);
bool srp_hello_get(const uint8_t *in, size_t len, srp_hello_t *h);
size_t srp_status_put(uint8_t *out, size_t cap, const srp_status_t *s);
bool srp_status_get(const uint8_t *in, size_t len, srp_status_t *s);

const char *srp_err_str(int code);      /* also the client's negative codes (srp_client.h) */
const char *srp_mode_str(uint8_t mode);
const char *srp_region_str(uint8_t region);

#ifdef __cplusplus
}
#endif
