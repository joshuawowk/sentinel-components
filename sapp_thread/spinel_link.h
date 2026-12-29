/*
 * The byte layers of the link to an OpenThread radio co-processor (RCP), in plain C so the host tests
 * build them for the PC (tests/host/test_thread.c):
 *
 * - HDLC-lite framing and its FCS, as OpenThread's lib/hdlc (hdlc.cpp) builds and reads them. The same
 *   framer runs on the Tab5 in the USB-serial Spinel interface (usb_spinel.cpp): what the tests cover is
 *   what runs.
 * - The few Spinel messages sapp_thread itself sends before it hands the link to OpenThread: the reset
 *   command and property reads, and the answers to them.
 * - The start check: protocol version, co-processor kind, RCP API range, radio capabilities and the
 *   build of the RCP against the host's own. OpenThread stops the program (DieNow) on the first four;
 *   sapp_thread checks them first and returns an error instead.
 *
 * The framing follows sentinel-bootloader's Spinel check (c5img.c, PR 165) and reuses its test vectors.
 * Its code is static and in another repository, so it is written again here, not shared.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- HDLC-lite ---- */

#define STL_HDLC_FLAG 0x7E
#define STL_HDLC_ESC 0x7D
#define STL_FCS_INIT 0xFFFFu
#define STL_FCS_GOOD 0xF0B8u

/* CRC-16, reflected polynomial 0x8408, no final inversion (that is done when the FCS is written). */
uint16_t stl_fcs(uint16_t fcs, const uint8_t *p, size_t n);

/* The largest encoding of an n-byte frame: two flags, and every byte of the frame and FCS escaped. */
#define STL_HDLC_MAX(n) (2 * ((size_t)(n) + 2) + 2)

/* Flag, the escaped frame and FCS (low byte first), flag. Returns the length, 0 if cap is too small. */
size_t stl_hdlc_encode(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

typedef struct {
    uint8_t *buf;           /* the frame being decoded, FCS included until it ends */
    size_t cap, len;
    uint16_t fcs;
    bool inside, esc, over;
    uint32_t frames;        /* good frames */
    uint32_t bad;           /* frames dropped: wrong FCS, too short, a flag after an escape */
    uint32_t too_long;      /* frames dropped: longer than buf */
} stl_hdlc_dec_t;

typedef void (*stl_frame_fn)(void *arg, const uint8_t *frame, size_t len);

void stl_hdlc_dec_init(stl_hdlc_dec_t *d, uint8_t *buf, size_t cap);
/* Feeds received bytes. Each good frame (FCS checked and removed) goes to fn as it ends. Bytes before
 * the first flag (the ROM's boot banner, say) are skipped. Returns the number of good frames. */
int stl_hdlc_dec_feed(stl_hdlc_dec_t *d, const uint8_t *in, size_t n, stl_frame_fn fn, void *arg);

/* ---- Spinel ---- */

/* The ids used here (OpenThread lib/spinel/spinel.h; usb_spinel.cpp checks them against it). */
enum {
    STL_CMD_RESET = 1,
    STL_CMD_PROP_VALUE_GET = 2,
    STL_CMD_PROP_VALUE_IS = 6,
    STL_PROP_LAST_STATUS = 0,
    STL_PROP_PROTOCOL_VERSION = 1,
    STL_PROP_NCP_VERSION = 2,
    STL_PROP_CAPS = 5,
    STL_PROP_RCP_API_VERSION = 0xB0,
    STL_PROP_RCP_MIN_HOST_API_VERSION = 0xB1,
    STL_PROP_RADIO_CAPS = 0x120B,
    STL_CAP_CONFIG_RADIO = 34,
    STL_CAP_RCP_API_VERSION = 64,
    STL_CAP_RCP_MIN_HOST_API_VERSION = 65,
    STL_STATUS_RESET_FIRST = 112,
    STL_STATUS_RESET_LAST = 127,
    STL_RESET_PLATFORM = 1,
    STL_RESET_STACK = 2,
};

/* What this host speaks (OpenThread in ESP-IDF 6.1; usb_spinel.cpp checks them against spinel.h). */
#define STL_HOST_PROTOCOL_MAJOR 4
#define STL_HOST_PROTOCOL_MINOR 3
#define STL_HOST_RCP_API 11         /* SPINEL_RCP_API_VERSION */
#define STL_HOST_MIN_RCP_API 4      /* SPINEL_MIN_HOST_SUPPORTED_RCP_API_VERSION */

/* Packed unsigned integer: 7 bits a byte, low first, top bit set when more follow. */
size_t stl_pack_uint(uint8_t *out, size_t cap, uint32_t v);
bool stl_unpack_uint(const uint8_t *p, size_t len, size_t *at, uint32_t *v);

/* A Spinel frame (before HDLC): header (flag 0b10, interface 0, tid), command, then arguments.
 * tid 1..15; the reset takes 0 as well, as OpenThread sends it. Return the length, 0 on a bad tid or too small a buffer. */
size_t stl_msg_reset(uint8_t *out, size_t cap, uint8_t tid, uint8_t reset_type);
size_t stl_msg_prop_get(uint8_t *out, size_t cap, uint8_t tid, uint32_t prop);

typedef struct {
    uint8_t tid;
    uint32_t cmd, prop;
    const uint8_t *val;     /* points into the frame */
    size_t val_len;
} stl_msg_t;

/* A frame from interface 0 with a command and property: PROP_VALUE_IS and its kin. */
bool stl_msg_parse(const uint8_t *f, size_t len, stl_msg_t *m);
/* An unsolicited LAST_STATUS with a reset status (112..127): the RCP has just started. */
bool stl_msg_is_reset(const stl_msg_t *m, uint32_t *status);

/* ---- the start check ---- */

typedef struct {
    bool reset_seen;
    bool have_proto, have_ncp, have_caps, have_api, have_min_host, have_radio_caps;
    uint32_t proto_major, proto_minor;
    char ncp[100];          /* "openthread-esp32/fff9895c-b678a4f; esp32c5;  2026-12-07 23:51:27 UTC" */
    bool cap_radio, cap_api, cap_min_host;
    uint32_t api, min_host, radio_caps;
} stl_rcp_info_t;

/* Takes what a PROP_VALUE_IS answer says into info. Returns true when the property was one of ours. */
bool stl_rcp_take(stl_rcp_info_t *info, const stl_msg_t *m);

typedef enum {
    STL_RCP_OK = 0,
    STL_RCP_NO_ANSWER,      /* no protocol version: nothing, or not Spinel, on the link */
    STL_RCP_PROTOCOL,       /* Spinel protocol version differs from the host's */
    STL_RCP_NOT_RCP,        /* answers, but is not a radio co-processor (an NCP, say) */
    STL_RCP_API_OLD,        /* RCP API older than this host accepts */
    STL_RCP_HOST_OLD,       /* RCP wants a newer host */
    STL_RCP_RADIO_CAPS,     /* lacks radio capabilities the host needs */
    STL_RCP_BUILD,          /* built from another OpenThread than the host (strict check only) */
} stl_rcp_verdict_t;

/*
 * The verdict, in OpenThread's order, with a sentence for the user in msg. host_version is the host's
 * own otGetVersionString(); required_radio_caps the otRadioCaps mask the host's radio driver asks for.
 * The build check compares the OpenThread commit of the two version strings ("<idf>-<ot>" after the
 * package name): with strict, a different commit is STL_RCP_BUILD; without, OK with a warning in msg.
 */
stl_rcp_verdict_t stl_rcp_check(const stl_rcp_info_t *info, const char *host_version, uint32_t required_radio_caps,
                                bool strict, char *msg, size_t cap);

/* The two commits of an OpenThread version string: "openthread-esp32/fff9895c-b678a4f; ..." gives
 * "fff9895c" and "b678a4f". False if it has no such part. */
bool stl_version_commits(const char *ver, char *idf, size_t idf_cap, char *ot, size_t ot_cap);
/* Two short hashes of one commit: the shorter (7 or more) is the start of the longer. */
bool stl_same_commit(const char *a, const char *b);

#ifdef __cplusplus
}
#endif
