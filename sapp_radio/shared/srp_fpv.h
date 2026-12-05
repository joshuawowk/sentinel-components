/*
 * FPV video mode (SRP_MODE_FPV), message types 0x80-0x84: payloads, codecs and the Tab5's frame
 * assembler. Plain C; the C5 (firmware/c5_radio/main/mode_fpv.c) and the Tab5
 * (sapp_radio/radio_fpv.c) both compile it, and tests/host checks it.
 *
 * The C5 listens on one Wi-Fi channel for an ESP32 camera FPV air unit (hx-esp32-cam-fpv raw
 * broadcast, packet version 5; the format is in fpv_air.h), puts its packets back together with
 * the erasure code, and sends the video on as JPEG frames, part by part. It never transmits: no
 * probe requests, no acknowledgements, nothing to the air unit (a "spectator" in the air unit's
 * terms). The link is slower than the air (about 180 KB/s on the 2 Mbit/s UART), so the C5 only
 * starts sending a frame when the previous one has left, and drops the frames in between: the
 * Tab5 always gets the newest whole frame the link can carry.
 *
 *   0x80 CONFIG  req, 8 bytes: u8 channel, u8 flags (SRP_FPV_F_*), u16 air unit ID (0: any; with
 *                SRP_FPV_F_LOCK, the first one heard), u8 max frames/s sent on (0: no cap),
 *                u8 0 x3. reply: the same as applied (air ID = the one locked to, 0 for none yet).
 *                Channels: 2.4 GHz 1-11, 5 GHz 36-64, 100-144 and 149-165 (receive only, so DFS
 *                channels are allowed); another channel answers SRP_ERR_BAD_PAYLOAD. The mode starts
 *                on channel 7 (the air units' default), flags SRP_FPV_F_AIR, any air unit, no cap.
 *   0x81 STAT    req: empty. reply srp_fpv_stat_t, SRP_FPV_STAT_LEN bytes.
 *   0x82 FRAME   event only: one part of a JPEG frame, srp_fpv_part_t: u32 frame index, u8 part
 *                index, u8 flags (SRP_FPV_P_*), u8 resolution (fpv_res_t), i8 RSSI dBm, then the
 *                part's bytes (0-1446). Parts of one frame come in order from 0; the one with
 *                SRP_FPV_P_LAST ends it. SRP_FPV_P_ABORT (no bytes): the frame is incomplete, drop
 *                it. Sent only while SRP_FPV_F_VIDEO is set. A request of this type is SRP_ERR_UNKNOWN.
 *   0x83 AIR     event only, srp_fpv_air_t, SRP_FPV_AIR_LEN bytes: what the air unit says about
 *                itself, when it changes and at most twice a second, while SRP_FPV_F_AIR is set.
 *   0x84 SCAN    req, 4 bytes: u8 bands (1 2.4 GHz, 2 5 GHz, 3 both), u8 0, u16 dwell ms per
 *                channel (50-2000; 0 for 250). reply: u8 channels to visit. The C5 listens on each
 *                allowed channel in turn (video paused), then goes back to the configured channel.
 *                event when done: u8 count, then count srp_fpv_found_t (SRP_FPV_FOUND_LEN bytes
 *                each): u8 channel, u16 air unit ID, u16 owner (ground station ID, 0 none),
 *                u16 packets heard, i8 best RSSI dBm, u8 resolution (0xFF unknown). At most
 *                SRP_FPV_FOUND_MAX entries, strongest first. SRP_ERR_BUSY while a scan runs.
 *
 * Every request answers SRP_ERR_MODE unless the mode runs.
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
    SRP_T_FPV_CONFIG = 0x80,
    SRP_T_FPV_STAT   = 0x81,
    SRP_T_FPV_FRAME  = 0x82,
    SRP_T_FPV_AIR    = 0x83,
    SRP_T_FPV_SCAN   = 0x84,
};

#define SRP_FPV_F_VIDEO     0x01u   /* send video frames */
#define SRP_FPV_F_AIR       0x02u   /* send AIR events */
#define SRP_FPV_F_LOCK      0x04u   /* only one air unit: the ID given, or the first heard */
#define SRP_FPV_F_ALL       0x07u

#define SRP_FPV_P_LAST      0x01u   /* the frame's last part */
#define SRP_FPV_P_RESTORED  0x02u   /* this part came back through the erasure code */
#define SRP_FPV_P_ABORT     0x04u   /* drop the frame: a part went missing */

#define SRP_FPV_CHANNEL_DEFAULT 7u
#define SRP_FPV_PART_MAX        1446u
#define SRP_FPV_SCAN_DWELL_DEFAULT 250u

typedef struct {
    uint8_t channel;
    uint8_t flags;          /* SRP_FPV_F_* */
    uint16_t air_id;
    uint8_t max_fps;
} srp_fpv_config_t;
#define SRP_FPV_CONFIG_LEN 8u

typedef struct {
    uint32_t frames;        /* 802.11 frames from air units */
    uint32_t bad;           /* air unit frames or messages with a bad header, size or CRC */
    uint32_t other_version; /* air unit frames with another packet version */
    uint32_t dropped;       /* frames the C5 had no room for (receive queue full) */
    uint32_t blocks_ok;
    uint32_t blocks_fec;    /* some packets restored */
    uint32_t blocks_lost;
    uint32_t vframes_seen;
    uint32_t vframes_sent;
    uint32_t vframes_skipped;   /* not sent: the link was busy or the cap reached */
    uint32_t vframes_broken;    /* lost a part */
    uint32_t bytes_sent;        /* video bytes sent on to the Tab5 */
    uint16_t air_id;            /* locked to, or the last heard */
    uint16_t gs_id;             /* the air unit's owner, 0 none */
    int8_t rssi;                /* average of the last air unit frames, dBm (0 none yet) */
    uint8_t channel;
    uint8_t version_seen;       /* last packet version heard (for "air unit too old/new") */
    uint8_t fec_k;              /* data packets per block in use; 0: the air unit's k is above what the
                                 * C5 build restores (CONFIG_C5R_FPV_K_MAX), so its data packets
                                 * pass through and lost ones stay lost */
    uint8_t scanning;
    uint8_t flags;              /* SRP_FPV_F_* in force */
    uint16_t queue_kb;          /* C5 send buffer size, KB */
} srp_fpv_stat_t;
#define SRP_FPV_STAT_LEN 60u

typedef struct {
    uint32_t frame;
    uint8_t part;
    uint8_t flags;          /* SRP_FPV_P_* */
    uint8_t resolution;
    int8_t rssi;
    uint16_t len;
    const uint8_t *data;    /* from get(): points into the payload it was read from */
} srp_fpv_part_t;
#define SRP_FPV_PART_HDR_LEN 8u

typedef struct {
    uint16_t air_id;
    uint16_t gs_id;
    uint8_t version;
    uint8_t flags;          /* SRP_FPV_AIR_HAS_* */
    /* from the air unit's config message (SRP_FPV_AIR_HAS_CONFIG) */
    uint8_t resolution;
    uint8_t fps_limit;
    uint8_t quality;
    int8_t wifi_power;
    uint8_t wifi_rate;
    uint8_t wifi_channel;
    uint8_t fec_k;
    uint8_t fec_n;
    /* its statistics (SRP_FPV_AIR_HAS_STATS): decode with fpv_airstats_get() (fpv_air.h) */
    uint8_t stats[32];
} srp_fpv_air_t;
#define SRP_FPV_AIR_LEN 46u
#define SRP_FPV_AIR_HAS_CONFIG 0x01u
#define SRP_FPV_AIR_HAS_STATS  0x02u

typedef struct {
    uint8_t bands;          /* 1 2.4 GHz, 2 5 GHz */
    uint16_t dwell_ms;
} srp_fpv_scan_t;
#define SRP_FPV_SCAN_LEN 4u

typedef struct {
    uint8_t channel;
    uint16_t air_id;
    uint16_t gs_id;
    uint16_t packets;
    int8_t rssi;
    uint8_t resolution;
} srp_fpv_found_t;
#define SRP_FPV_FOUND_LEN 10u
#define SRP_FPV_FOUND_MAX 16u

/* Channels the mode accepts (receive only, so the region does not narrow them). */
bool srp_fpv_channel_ok(uint8_t channel);
/* The channels a scan of `bands` visits, in order, into out (room for 64). Returns how many. */
size_t srp_fpv_scan_channels(uint8_t bands, uint8_t *out, size_t cap);

size_t srp_fpv_config_put(uint8_t *out, size_t cap, const srp_fpv_config_t *c);
bool srp_fpv_config_get(const uint8_t *in, size_t len, srp_fpv_config_t *c);
size_t srp_fpv_stat_put(uint8_t *out, size_t cap, const srp_fpv_stat_t *s);
bool srp_fpv_stat_get(const uint8_t *in, size_t len, srp_fpv_stat_t *s);
size_t srp_fpv_part_put(uint8_t *out, size_t cap, const srp_fpv_part_t *p);
bool srp_fpv_part_get(const uint8_t *in, size_t len, srp_fpv_part_t *p);
size_t srp_fpv_air_put(uint8_t *out, size_t cap, const srp_fpv_air_t *a);
bool srp_fpv_air_get(const uint8_t *in, size_t len, srp_fpv_air_t *a);
size_t srp_fpv_scan_put(uint8_t *out, size_t cap, const srp_fpv_scan_t *s);
bool srp_fpv_scan_get(const uint8_t *in, size_t len, srp_fpv_scan_t *s);
/* The scan-done event: count, then the entries (at most SRP_FPV_FOUND_MAX). */
size_t srp_fpv_found_put(uint8_t *out, size_t cap, const srp_fpv_found_t *f, size_t n);
/* Returns the number of entries read into f (room for max), or -1 when the payload is malformed. */
int srp_fpv_found_get(const uint8_t *in, size_t len, srp_fpv_found_t *f, size_t max);

/*
 * The Tab5's frame assembler: parts in, whole JPEG frames out, into a buffer the caller owns.
 *
 *   srp_fpv_asm_t a;
 *   srp_fpv_asm_init(&a, buf, cap);
 *   ...for each FRAME event: if (srp_fpv_asm_feed(&a, &part) == SRP_FPV_ASM_DONE) use buf[0..a.len)
 *
 * A frame that misses a part, comes with ABORT, or outgrows the buffer is dropped (counted), and
 * the assembler waits for the next part 0.
 */
typedef enum {
    SRP_FPV_ASM_MORE = 0,   /* part taken, frame not complete yet */
    SRP_FPV_ASM_DONE,       /* a whole frame is in buf[0..len) */
    SRP_FPV_ASM_DROP,       /* the part was dropped (out of order, aborted, too big) */
} srp_fpv_asm_result_t;

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool active;
    uint32_t frame;
    uint8_t next_part;
    uint8_t resolution;
    bool restored;          /* some part of the frame came through the erasure code */
    uint32_t done;
    uint32_t dropped;
    uint32_t too_big;
} srp_fpv_asm_t;

void srp_fpv_asm_init(srp_fpv_asm_t *a, uint8_t *buf, size_t cap);
srp_fpv_asm_result_t srp_fpv_asm_feed(srp_fpv_asm_t *a, const srp_fpv_part_t *p);

#ifdef __cplusplus
}
#endif
