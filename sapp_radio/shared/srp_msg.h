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
 * 0x60-0x6F LoRa (SX1262 or LR2021); 0x70-0x7F service events; 0x80-0x8F FPV video; 0x90-0x9F Zigbee. A mode's or module's events use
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
    /* request: empty. reply: srp_status_t, 33 bytes (31 from a C5 older than the fpv_queue_kb field). */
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
 *
 * Wi-Fi promiscuous mode (SRP_MODE_WIFI_PROMISC), 0x2A-0x2C. Types, structs and codecs:
 * srp_wifi_promisc.h. A separate mode from SRP_MODE_WIFI: a receive-only Wi-Fi capture
 * (promiscuous/monitor) mode. The C5 goes into monitor mode (unassociated), captures raw 802.11
 * frames on one channel (or hops channels), and sends each to the Tab5 as an event. It runs no
 * connect/netif state machine; SET_MODE stops whichever mode was running first. Every request
 * answers SRP_ERR_MODE unless the mode runs. The Tab5 does the 802.11 decoding. Capture does not
 * start on SET_MODE: the mode comes up quiet and begins only when the Tab5 sends a CONFIG, so a
 * freshly selected mode does not flood the link; a CONFIG with the off bit, or leaving the mode,
 * stops it. Channels are limited to what the C5's fixed US country allows.
 *
 *   0x2A PROMISC_CONFIG req: u8 channel (2.4 GHz 1-11 or a US 5 GHz channel), u8 secondary (0
 *                     none, 1 above, 2 below), u8 band (0 auto, 1 2.4 GHz, 2 5 GHz), u16
 *                     filter_mask (SRP_WIFI_PROMISC_F_*; 0: management frames only), u16 snaplen
 *                     (bytes kept per frame; 0: the C5's default, capped to 1500 and to what one
 *                     frame can carry), u8 flags (bit 0: hop channels; bit 1: stop capturing and
 *                     quiet the link), u16 hop_dwell_ms (per channel while hopping; 0: 250).
 *                     reply: the same, as applied (flags bit 1 set when capture is off). A channel
 *                     the country does not allow is refused with SRP_ERR_BAD_PAYLOAD; nothing is
 *                     applied.
 *   0x2B PROMISC_RX   event only, one per captured frame: u32 timestamp us (the C5's clock, wraps),
 *                     i8 RSSI dBm, i8 noise floor dBm, u8 channel, u8 secondary, u8 rate (the PHY
 *                     rate index the C5 reports), u8 sig_mode, u8 mcs (0xFF: the C5 does not report
 *                     a per-frame MCS), u8 bandwidth (the receiver's width, not the frame's), u8
 *                     pkt_type (0 mgmt, 1 ctrl, 2 data), u8 flags (bit 0: the radio flagged the
 *                     frame as damaged/bad FCS), u16 orig_len (the frame's length on air, FCS
 *                     included), u16 cap_len, then cap_len bytes of the 802.11 frame. cap_len is at
 *                     most snaplen and at most orig_len; see srp_wifi_promisc.h for the metadata.
 *   0x2C PROMISC_STATS req: empty. reply: u32 rx_frames (sent to the Tab5), u32 rx_dropped (queue
 *                     full or low heap), u32 filtered (not used by the C5's hardware filter; 0),
 *                     u8 channel, u8 receiving (1 while capture is on).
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
 * Zigbee mode (SRP_MODE_ZIGBEE), 0x90-0x9F (SRP_CAP_ZIGBEE), in its own C5 image (firmware/c5_zigbee, the
 * launcher's image id `sentinel-zigbee`): the C5 runs Espressif's Zigbee stack, which cannot be stopped and started
 * again, so SET_MODE(ZIGBEE) works once per start, and leaving the mode (SET_MODE to another mode or to idle)
 * makes the C5 restart a moment after its reply, with a hello event. Before SET_MODE(ZIGBEE) every type here answers
 * SRP_ERR_MODE. Layouts and codecs of the types marked "codec" are in srp_zigbee.h; ZB_ZCL_WRITE and ZB_OTA are
 * listed so that the range is settled, and the C5 image answers them SRP_ERR_UNSUPPORTED until they are built (their
 * payloads are fixed when they are: only the fields named here are decided). A scan, a discovery or a ZCL request
 * answers at once and its result comes later as an event; a 16-bit token in the request, echoed in the event,
 * matches the two. One request that waits on air (PERMIT or MGMT_LQI to another device, LEAVE, DISCOVER, ZCL_READ)
 * runs at a time: another gets SRP_ERR_BUSY. When no answer comes the C5 gives up after 20 s with a ZB_RESULT event
 * (class stack, SRP_ZB_STK_NO_ANSWER) carrying the token. Tokens are not 0 (0 marks a result nobody asked for); a
 * request that needs a network while the C5 is on none answers SRP_ERR_NO_NETWORK.
 *
 * The network key. No SRP message, log line or call returns the network key of a network the C5 forms or joins.
 * It is not secret from everything, though: the stack keeps a copy in the C5's flash (its zb_storage partition, NVS,
 * not encrypted) until the next mode start or leave erases it, and with install codes off (as here) the trust centre
 * sends it to each joining device encrypted with the well-known default trust centre link key, so anyone listening
 * on the channel while a permit-join window is open can read it.
 * Little-endian; IEEE addresses and extended PAN IDs are 8 bytes, the u64 in little-endian (srp_zigbee.h).
 *
 *   0x90 ZB_NET       codec. req: u8 op (0 stop, 1 join as router, 2 form as coordinator), u32 channel mask (0 =
 *                     all, 11 to 26), u8 flags (1 factory new first, 2 keep a stored network), i8 tx dBm (capped for the
 *                     region), optional ext PAN[8] (0 = any; all ones refused). reply: empty; progress comes as STATE
 *                     events. Every mode start erases the stack's stored network, so the C5 is on no network until
 *                     this request, and a mode start sends nothing but what a scan sends. Op 0 also cancels a join or
 *                     form in progress. Flag 1 forgets a held network first (alone, with op 0, when there is one),
 *                     flag 2 is reserved (SRP_ERR_UNSUPPORTED): srp_zigbee.h. Op 2 forms a network with a random
 *                     PAN ID, the given or a random extended PAN ID and a fresh random network key (see "The network
 *                     key" above) on the quietest channel of the mask (mask 0: 15, 20 and 25). Op 1 joins only a
 *                     network that permits joining (steering, no install codes), with that extended PAN ID if given.
 *   0x91 ZB_STATE     codec. req: empty. reply and event (on every change), 26 bytes: u8 state (0 idle, 1 searching,
 *                     2 joined, 3 forming, 4 formed, 5 detached/healing, 6 error), u8 role (the stack's device type:
 *                     0 coordinator, 1 router, 2 end device, 3 none), u8 channel, u16 PAN, u16 short, ext PAN[8],
 *                     IEEE[8] (its own), u8 update id, u8 children, u8 fresh routers.
 *   0x92 ZB_PERMIT    codec. req, 5 bytes: u8 seconds (0 closes, 1-254, 0xFF open until closed), u16 target short
 *                     (0xFFFE = this C5, 0 the coordinator, 0xFFFC all routers), u16 token. Only on a network this C5
 *                     formed, else SRP_ERR_DENIED. reply: empty (for this C5 the reply is the result). Another
 *                     target: result event 0x9F with the token. event 0x92 (1 byte): u8 seconds left, sent
 *                     when the stack reports the window of this C5's network opened or closed.
 *   0x93 ZB_LEAVE     codec. req, 5 bytes: u16 target (0xFFFE = this C5; anything else, broadcasts included, answers
 *                     SRP_ERR_DENIED: removing other devices is for later), u8 flags (must be 0 for now; 1 rejoin and 2 remove children are reserved),
 *                     u16 token. This C5 leaves its network and forgets it (from the error state too); result event
 *                     0x9F, then a STATE event.
 *   0x94 ZB_NBR       codec. req: u16 first index, u8 max (0: as many as fit, at most 64). reply: u16 total, u8 n, then n
 *                     18-byte records: u16 short, IEEE[8], u8 relationship (0 parent, 1 child, 2 sibling, 3 other), u8
 *                     flags (1 rx on when idle, 2 fresh link), u8 LQI, i8 RSSI, u8 outgoing cost, u8 age, u16 child
 *                     timeout counter (seconds, 0xFFFF when more; 0 for a neighbour that is not a child).
 *   0x95 ZB_ROUTE     codec. req: u16 first, u8 max. reply: u16 total, u8 n, then n 6-byte records: u16 destination,
 *                     u16 next hop, u8 status (0 active, 1 discovering, 2 failed, 3 inactive), u8 flags (1 many-to-one,
 *                     2 route record required, 4 no route cache).
 *   0x96 ZB_MGMT_LQI  codec. req, 5 bytes: u16 target short, u8 start index, u16 token; event: u16 token, u8 ZDO status,
 *                     u16 target, u8 total, u8 start, u8 count, u8 record length (16), then the records of the remote
 *                     device's neighbour table: u16 short, IEEE[8], then raw Zigbee values: u8 device type, u8 rx on
 *                     when idle (0-2), u8 relationship (0-4), u8 permit joining (0-2), u8 depth, u8 LQI. One page per
 *                     request.
 *   0x97 ZB_LINK      codec. req: u8 on, u16 interval s (5 to 60). reply: empty. event, one per neighbour whose
 *                     reading changed since the last sample (the first sample sends all): u16 short, u8 LQI, i8 RSSI,
 *                     u8 fresh, u32 C5 uptime ms.
 *   0x98 ZB_DEVICES   codec. req: u16 first, u8 max (as ZB_NBR); reply: u16 total, u8 n, u8 record length (17), then n
 *                     records of the devices the C5 knows: u16 short, IEEE[8], u8 node type (0 coordinator, 1 router,
 *                     2 end device, 3 unknown), u8 flags (1 not a neighbour: no LQI), u8 LQI, u16 parent short
 *                     (0xFFFF unknown), u16 last seen (seconds, saturating at 0xFFFE; 0xFFFF unknown; what counts is
 *                     in srp_zigbee.h).
 *   0x99 ZB_DISCOVER  codec. req, 8 bytes: u16 short, u8 what (1 active endpoints, 2 simple descriptor, 3 attributes of a
 *                     cluster: reserved, SRP_ERR_UNSUPPORTED), u8 endpoint, u16 cluster, u16 token; event: u16 token, u8
 *                     what, u8 ZDO status, u16 short, then the endpoint list or the simple descriptor, with a flag
 *                     for a cluster list cut to 32 (srp_zigbee.h).
 *   0x9A ZB_ZCL_READ  codec. req: u16 short, u8 endpoint, u16 cluster, u8 n (1-16), u16 attribute ids[n], u16 manufacturer
 *                     code (0 none), u16 token; event: u16 token, u16 short, u8 endpoint, u16 cluster, u8 count, then per
 *                     attribute u16 id, u8 ZCL status, u8 type, u8 flags (1 cut, 2 left out), u8 length,
 *                     value[length] (ZCL wire form, cut to 64). A default response or no answer: a result event.
 *   0x9B ZB_ZCL_WRITE no codec. As ZB_ZCL_READ, with a type and a value per attribute; event: token, a status per attribute.
 *   0x9C ZB_SCAN      codec. req: u8 kind (1 energy, 2 beacon), u32 channel mask, u16 dwell ms per channel (0 for 250,
 *                     at most 1000; the stack rounds up to (2^n + 1) * 15.36 ms), optional u16 token (0 or left out:
 *                     none). reply: empty. event when done: u8 kind,
 *                     u8 status (0 done, 1 failed, 2 done but cut: more beacons than fit), u8 count, then count records:
 *                     energy 2 bytes (u8 channel, i8 highest dBm); beacon 16 bytes (u8 channel, u16 PAN, ext PAN[8], u16
 *                     short, u8 LQI, i8 RSSI, u8 flags: 1 permits joining, 2 room for routers, 4 room for end devices),
 *                     at most 64, then a tail: u16 token and u32 channel mask (the request's, echoed), u16 generation
 *                     (the C5's scan number). A client takes an end event only when the tail names its request
 *                     (srp_zb_scan_ev_match); an event without the tail is from an image built before 2026-12-08 (#103).
 *                     The C5 sends a beacon request on each channel and nothing else. SRP_ERR_BUSY while a scan runs,
 *                     until its end event has been sent; a scan with no end after 30 s is forgotten, and anything
 *                     its stack callbacks report later is dropped. The stack reports no per-channel failure: a channel
 *                     whose beacon request could not go out reads as one with no beacons.
 *   0x9D ZB_OTA       no codec. req: u8 op (1 begin, 2 data, 3 abort), begin: u16 target, u8 endpoint, image header
 *                     fields, u16 token; the C5 asks the Tab5 for the bytes with OTA_NEED events (offset, length).
 *   0x9E ZB_STATS     codec. req: empty. reply, 28 bytes, u32 each: tx, rx, retries, no-ack, route discoveries, heap
 *                     free, minimum heap free. A counter the stack does not report is 0xFFFFFFFF.
 *   0x9F ZB_RESULT    codec. event only: u16 token, u8 status class (0 ok, 1 ZDO, 2 APS, 3 ZCL, 4 stack), u8 status,
 *                     then optional text. Also carries failures that come later than the request.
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
    SRP_ERR_NO_NETWORK  = 9,    /* the mode runs but is on no network (Zigbee: join or form first) */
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
    SRP_MODE_ZIGBEE = 7,        /* the Zigbee stack, in its own C5 image (srp_zigbee.h) */
    SRP_MODE_WIFI_PROMISC = 8,  /* Wi-Fi monitor mode: raw 802.11 frame capture (srp_wifi_promisc.h) */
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
#define SRP_CAP_ZIGBEE  (1u << 12)  /* the Zigbee mode (firmware/c5_zigbee only) */
#define SRP_CAP_MESH_MODELS (1u << 13)  /* with SRP_CAP_BLE_MESH: MESH_CFG MODEL_SUB_GET, MESH_MSG
                                         * HEALTH_FAULT_TEST / _CLEAR and HEALTH_CURRENT events (srp_ble.h) */
#define SRP_CAP_WIFI_PROMISC (1u << 14) /* the Wi-Fi promiscuous (monitor) mode (srp_wifi_promisc.h) */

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
    /* Added after v0.27.1, at the end so older clients ignore it: the FPV mode's send queue in KB
     * (it steps down from C5R_FPV_TXBUF_KB when the heap is short), 0 when FPV is not running. A
     * 31-byte reply from an older C5 reads as 0. */
    uint16_t fpv_queue_kb;
} srp_status_t;
#define SRP_STATUS_LEN 31u          /* the smallest reply a client accepts (the original layout) */
#define SRP_STATUS_LEN_FULL 33u     /* what the C5 sends now */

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
