/*
 * fpv_air: the over-the-air format of ESP32 camera FPV air units in raw broadcast mode, as sent by
 * hx-esp32-cam-fpv (packet version 5), and a receiver for it. Plain C with no ESP-IDF dependency:
 * the C5 radio service's FPV mode (firmware/c5_radio/main/mode_fpv.c) receives with it, the FPV
 * app's bench transmitter sends with it, and tests/host checks it on the PC.
 *
 * Written for Sentinel from the format description in the FPV app's docs/protocol.md; no code
 * from the air unit's project is used. The erasure code follows the published construction of
 * Rizzo's Vandermonde code (the one zfec also uses), so its packets match the air unit's.
 *
 * Layers, outermost first (all multi-byte fields little-endian):
 *
 * 1. An 802.11 data frame, 24-byte header: frame control 08 00, duration 00 00, address 1
 *    ff:ff:ff:ff:ff:ff, addresses 2 and 3 11:22:33:44:55:66 from the air unit (66:55:44:33:22:11
 *    from a ground station), sequence control. The receiver looks at the frame type and address 2.
 *
 * 2. A 12-byte packet header, then `size` bytes of data:
 *      0  u8  version (5)            1  u8  signature (56)
 *      2  u16 from device ID         4  u16 to device ID (0: not addressed)
 *      6  u16 size                   8  u32 block index (bits 0-23), packet index (bits 24-31)
 *    Packets form blocks of n: indices 0..k-1 carry data, k..n-1 parity, each parity packet the
 *    sum over GF(2^8) of the k data packets times one row of the code's matrix. Parity is only
 *    sent when all k data packets of a block have the same size; it then has that size too. Air
 *    units use k = 6 and n = 8, 10 or 12.
 *
 * 3. In the data of each packet, one air-to-ground message (the rest of the packet is padding):
 *      0  u8  type (fpv_a2g_type_t)  1  u32 size, header included
 *      5  u8  pong                   6  u8  version (5)
 *      7  u8  CRC-8 (poly 0x07, init 0) over the message's fixed header with this byte zero
 *      8  u16 air unit ID            10 u16 ground station ID that owns the air unit (0: none)
 *    A video message adds: 12 u8 resolution, 13 u8 part index (bits 0-6) and last part (bit 7),
 *    14 u32 frame index, then a piece of the JPEG frame (fixed header 18 bytes). The parts of a
 *    frame come in order from 0; the frame is complete when the part with the last bit arrives.
 *    An OSD message carries the air unit's statistics (32 bytes at 12) and its on-screen display;
 *    a config message its camera and channel settings.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FPV_WLAN_HDR_LEN    24u
#define FPV_PKT_HDR_LEN     12u
#define FPV_PKT_VERSION     5u
#define FPV_PKT_SIGNATURE   56u
#define FPV_WLAN_MAX        1500u                                   /* 802.11 header + payload */
#define FPV_MTU_MAX         (FPV_WLAN_MAX - FPV_WLAN_HDR_LEN - FPV_PKT_HDR_LEN)    /* 1464 */
#define FPV_FEC_K_MAX       16u
#define FPV_FEC_N_MAX       32u
#define FPV_FEC_K_DEFAULT   6u

extern const uint8_t fpv_air_mac[6];        /* 11:22:33:44:55:66, the air unit's address 2 and 3 */
extern const uint8_t fpv_gs_mac[6];         /* 66:55:44:33:22:11, a ground station's */

/* --- CRC-8, polynomial 0x07, initial value 0, no reflection --- */
uint8_t fpv_crc8(uint8_t crc, const void *data, size_t len);

/* --- GF(2^8) erasure code (polynomial 0x11D) --- */

/* Coefficients of packet `index` of a block with k data packets: coef[0..k-1]. Data packets
 * (index < k) give a unit row. False when k or index is out of range. */
bool fpv_fec_row(uint8_t k, uint8_t index, uint8_t *coef);
/* Parity packet `index` (k <= index < FPV_FEC_N_MAX) from the k data packets, each `len` bytes. */
bool fpv_fec_encode(uint8_t k, uint8_t index, const uint8_t *const *data, uint8_t *out, size_t len);
/*
 * Recover lost data packets. pkt[i] (i < k) is a received packet whose index is idx[i]; the k
 * indices are distinct. For every data index m < k that is not among idx, out[m] receives that
 * packet (`len` bytes); out[m] for the others is not touched (may be NULL). False when the
 * indices are invalid.
 */
bool fpv_fec_decode(uint8_t k, const uint8_t *idx, const uint8_t *const *pkt, uint8_t *const *out, size_t len);
/* dst[i] ^= c * src[i] over GF(2^8), for i < len. */
void fpv_gf_addmul(uint8_t *dst, const uint8_t *src, uint8_t c, size_t len);
uint8_t fpv_gf_mul(uint8_t a, uint8_t b);

/* --- 802.11 frame and packet header --- */

typedef struct {
    uint8_t version;
    uint8_t signature;
    uint16_t from_id;
    uint16_t to_id;
    uint16_t size;
    uint32_t block;         /* 24 bits */
    uint8_t index;
} fpv_pkt_hdr_t;

typedef enum {
    FPV_FRAME_OK = 0,
    FPV_FRAME_NOT_AIR,      /* not an air unit's frame (another frame type or address) */
    FPV_FRAME_SHORT,        /* shorter than its headers say */
    FPV_FRAME_SIGNATURE,    /* the packet header's signature is wrong */
    FPV_FRAME_VERSION,      /* an air unit with another packet version */
    FPV_FRAME_SIZE,         /* data size over FPV_MTU_MAX */
} fpv_frame_result_t;

/*
 * Check a received 802.11 frame (MAC header first; a trailing FCS, if the radio leaves one, is
 * harmless) and find its packet. On FPV_FRAME_OK *h is the packet header and *data its `size`
 * bytes. On FPV_FRAME_VERSION, h->version holds the version found.
 */
fpv_frame_result_t fpv_frame_parse(const uint8_t *frame, size_t len, fpv_pkt_hdr_t *h, const uint8_t **data);

/* Build an air unit's 802.11 frame around `size` bytes of packet data. Returns its length, or 0
 * when it does not fit in cap or size is over FPV_MTU_MAX. seq goes into sequence control. */
size_t fpv_frame_build(uint8_t *out, size_t cap, const fpv_pkt_hdr_t *h, const uint8_t *data, uint16_t seq);

/* --- air-to-ground messages --- */

typedef enum {
    FPV_A2G_VIDEO = 0,
    FPV_A2G_TELEMETRY = 1,
    FPV_A2G_OSD = 2,
    FPV_A2G_CONFIG = 3,
} fpv_a2g_type_t;

#define FPV_A2G_HDR_LEN         12u
#define FPV_A2G_VIDEO_HDR_LEN   18u
#define FPV_A2G_OSD_FIXED_LEN   45u     /* header, statistics and the first OSD byte */
#define FPV_A2G_CONFIG_LEN      100u
#define FPV_AIRSTATS_LEN        32u
#define FPV_A2G_STATS_OFF       12u
#define FPV_VIDEO_PART_MAX      (FPV_MTU_MAX - FPV_A2G_VIDEO_HDR_LEN)  /* 1446 */

typedef struct {
    uint8_t type;           /* fpv_a2g_type_t */
    uint32_t size;          /* message size, header included */
    uint8_t pong;
    uint8_t version;
    uint16_t air_id;
    uint16_t gs_id;
    /* video only */
    uint8_t resolution;     /* fpv_res_t */
    uint8_t part;
    bool last;
    uint32_t frame;
    const uint8_t *body;    /* after the fixed header (video: the JPEG piece) */
    size_t body_len;
} fpv_a2g_t;

typedef enum {
    FPV_A2G_OK = 0,
    FPV_A2G_SHORT,          /* shorter than its header, or size over the packet */
    FPV_A2G_VERSION,        /* message version is not 5 */
    FPV_A2G_CRC,            /* header CRC wrong */
    FPV_A2G_UNKNOWN,        /* type this code does not know: m->type and size are set */
} fpv_a2g_result_t;

/* Parse the message at the start of a packet's data (len = the packet's size). */
fpv_a2g_result_t fpv_a2g_parse(const uint8_t *p, size_t len, fpv_a2g_t *m);

/* Build a video message (header + piece) into out. Returns its size, or 0 when it does not fit. */
size_t fpv_a2g_video_build(uint8_t *out, size_t cap, const fpv_a2g_t *m, const uint8_t *piece, size_t piece_len);
/* Build a config message with the given resolution, fps limit, quality, channel and k/n (the rest
 * default). Returns FPV_A2G_CONFIG_LEN, or 0 when cap is too small. For the bench transmitter. */
size_t fpv_a2g_config_build(uint8_t *out, size_t cap, uint16_t air_id, uint8_t resolution, uint8_t fps_limit,
                            uint8_t quality, int8_t wifi_power, uint8_t wifi_rate, uint8_t channel, uint8_t k,
                            uint8_t n);

/* What a config message says (the part a receiver needs). */
typedef struct {
    uint8_t resolution;
    uint8_t fps_limit;
    uint8_t quality;
    int8_t wifi_power;
    uint8_t wifi_rate;      /* fpv_rate_t */
    uint8_t wifi_channel;
    uint8_t fec_k;
    uint8_t fec_n;
} fpv_air_config_t;
bool fpv_a2g_config_get(const fpv_a2g_t *m, const uint8_t *msg, fpv_air_config_t *out);

/* Resolutions an air unit names (video messages and its config). */
typedef enum {
    FPV_RES_QVGA, FPV_RES_CIF, FPV_RES_HVGA, FPV_RES_VGA, FPV_RES_VGA16, FPV_RES_SVGA, FPV_RES_SVGA16,
    FPV_RES_XGA, FPV_RES_XGA16, FPV_RES_SXGA, FPV_RES_HD, FPV_RES_UXGA, FPV_RES_COUNT
} fpv_res_t;
/* Width and height of a resolution; false for an unknown one. */
bool fpv_res_size(uint8_t res, uint16_t *w, uint16_t *h);
const char *fpv_res_name(uint8_t res);  /* "640x360", or "?" */

/* --- receiver: blocks to messages --- */

/* One message (the data of one packet, in order), and whether erasure decoding restored it. */
typedef void (*fpv_rx_packet_cb_t)(void *ctx, const uint8_t *data, size_t len, bool restored);

typedef struct {
    uint32_t packets;       /* packets taken */
    uint32_t duplicates;
    uint32_t late;          /* for a block already finished or given up */
    uint32_t blocks_ok;     /* every data packet arrived */
    uint32_t blocks_fec;    /* some restored from parity */
    uint32_t blocks_lost;   /* some data packets never arrived or restored */
    uint32_t packets_lost;  /* data packets of those blocks that were never handed on */
    uint32_t restarts;      /* the block count went far back (the air unit restarted) */
} fpv_rx_stats_t;

typedef struct {
    uint8_t k;                      /* data packets per block now */
    uint8_t k_pending;              /* fpv_rx_set_k() mid-block: used from the next block (0: none) */
    uint8_t k_max;                  /* storage was made for this */
    bool have_block;
    bool done;                      /* the current block has been handed on in full */
    bool restored_any;
    uint32_t block;
    uint8_t next;                   /* next data index to hand on */
    uint32_t have_data;             /* bit i: data packet i is stored */
    uint8_t n_par;                  /* parity packets stored */
    uint8_t par_idx[FPV_FEC_K_MAX];
    uint16_t size[FPV_FEC_K_MAX];   /* data packet sizes */
    uint16_t par_size;
    uint8_t *data_buf[FPV_FEC_K_MAX];   /* FPV_MTU_MAX bytes each */
    uint8_t *par_buf[FPV_FEC_K_MAX];
    fpv_rx_packet_cb_t cb;
    void *ctx;
    fpv_rx_stats_t st;
} fpv_rx_t;

/* Bytes of storage fpv_rx_init() needs for blocks of up to k_max data packets. */
size_t fpv_rx_mem_size(uint8_t k_max);
/* mem: fpv_rx_mem_size(k_max) bytes, kept by the receiver until it is dropped. k starts at
 * FPV_FEC_K_DEFAULT (or k_max if smaller). False when k_max is 0 or over FPV_FEC_K_MAX. */
bool fpv_rx_init(fpv_rx_t *rx, uint8_t k_max, void *mem, fpv_rx_packet_cb_t cb, void *ctx);
/* Data packets per block, from the air unit's config. Takes effect at the next block. False when
 * k is 0 or over k_max. */
bool fpv_rx_set_k(fpv_rx_t *rx, uint8_t k);
/* One packet (header and data from fpv_frame_parse). Hands on messages through the callback. */
void fpv_rx_feed(fpv_rx_t *rx, const fpv_pkt_hdr_t *h, const uint8_t *data);
/* Forget the block in progress (a channel change), counting it lost if it was incomplete. */
void fpv_rx_reset(fpv_rx_t *rx);

/* --- video sequencing: which frames to send on, part by part --- */

typedef enum {
    FPV_SEQ_SKIP = 0,       /* not sent on: drop the part */
    FPV_SEQ_SEND,           /* send this part on (the first, a middle or the last) */
    FPV_SEQ_ABORT,          /* the frame being sent lost a part: tell the far end to drop it */
} fpv_seq_action_t;

typedef struct {
    uint32_t seen;          /* frames with a first part */
    uint32_t sent;          /* frames sent on to the end */
    uint32_t skipped;       /* frames not started (link busy or rate cap) */
    uint32_t broken;        /* frames that lost a part (sent or not) */
} fpv_seq_stats_t;

typedef struct {
    bool sending;           /* a frame is being sent on */
    uint32_t frame;         /* the frame being sent on, or last seen */
    uint8_t next_part;
    bool have_frame;
    bool tracking;          /* following a frame's parts (sent or not) */
    uint32_t track_frame;
    uint8_t track_next;
    fpv_seq_stats_t st;
} fpv_seq_t;

void fpv_seq_init(fpv_seq_t *s);
/*
 * One video part. may_start says whether a new frame may be sent on now (the link has room, the
 * rate cap allows it); it is used only on a frame's first part. When the result is FPV_SEQ_ABORT
 * the part itself is dropped; *abort_frame is the frame to drop. A part that starts a new frame
 * while another was being sent aborts that one first: then the result is FPV_SEQ_ABORT and the
 * caller calls again with the same part (fpv_seq_part notes this in *again).
 */
fpv_seq_action_t fpv_seq_part(fpv_seq_t *s, uint32_t frame, uint8_t part, bool last, bool may_start,
                              uint32_t *abort_frame, bool *again);
/* The frame being sent could not be finished (no room to send a part): stop sending it and count
 * it broken. The caller tells the far end to drop it. */
void fpv_seq_cancel(fpv_seq_t *s);
/* Forget the frame in progress (another channel or air unit), keeping the counts. */
void fpv_seq_restart(fpv_seq_t *s);

/* --- the air unit's statistics (32 bytes in each OSD message) --- */
typedef struct {
    bool sd_detected, sd_slow, sd_error;
    uint8_t wifi_rate;          /* fpv_rate_t in use */
    uint8_t wifi_queue_min, wifi_queue_max;
    bool recording;
    uint16_t sd_free_gb16, sd_total_gb16;   /* GB * 16 */
    uint8_t quality;            /* JPEG quality in use */
    bool wifi_overflow;
    bool ov5640, ov3660, esp32;
    uint16_t out_pps, in_pps, in_rejected_pps;
    int16_t rssi_dbm;           /* as the air unit hears the ground station */
    int16_t noise_dbm;
    uint8_t capture_fps;
    uint8_t cam_overflows;
    uint16_t frame_min, frame_max;  /* bytes */
    uint8_t wifi_channel;       /* 1-14 (4 bits on the air unit) */
    uint8_t resolution;
    uint8_t temperature_c;      /* 0: no sensor */
    bool overheat;
    bool suspended;
    uint8_t fec_k;
    bool in_session;
} fpv_airstats_t;
bool fpv_airstats_get(const uint8_t *raw, size_t len, fpv_airstats_t *out);

/* Names of the air unit's Wi-Fi rates (fpv_rate_t values 0-29): "MCS3", "54M"... */
const char *fpv_rate_name(uint8_t rate);

/* The send queue sizes the C5 tries, largest first: `kb` is the first (the configured size), then 4 KB
 * less each time down to 8 KB. Returns the next size to try after `kb` failed to allocate, or 0 when
 * 8 KB was the last. Also 0 for a `kb` below 8, so a loop on it ends. */
size_t fpv_txq_next_kb(size_t kb);

#ifdef __cplusplus
}
#endif
