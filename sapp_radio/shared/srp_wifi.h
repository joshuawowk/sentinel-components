/*
 * Sentinel radio protocol: the Wi-Fi mode (SRP_MODE_WIFI), message types 0x20-0x29.
 *
 * The C5 is a dual-band (2.4 and 5 GHz) Wi-Fi 6 station. It scans, joins one network, and then
 * works in one of two ways, chosen when it joins:
 *
 *   local   the C5 runs its own IP stack (DHCP). It can ping (the walk test), drive CSI by
 *           pinging the gateway (presence sensing), and measure FTM distances.
 *   bridge  the C5 has no IP address: it passes Ethernet frames between the network and the
 *           Tab5 (SRP_T_WIFI_DATA), so the Tab5 is a host on that network with the C5's MAC
 *           (a second network interface beside the Tab5's own Wi-Fi).
 *
 * The requests, replies and events are listed in srp_msg.h; this file has the structs and the
 * codecs. Enumerated fields carry ESP-IDF v6.1's own numbers where it has them
 * (wifi_auth_mode_t, wifi_cipher_type_t, wifi_bandwidth_t, wifi_err_reason_t), so the Tab5 can
 * name them; values it does not know it shows as numbers.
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
    SRP_T_WIFI_SCAN       = 0x20,
    SRP_T_WIFI_SCAN_GET   = 0x21,
    SRP_T_WIFI_CONNECT    = 0x22,
    SRP_T_WIFI_DISCONNECT = 0x23,
    SRP_T_WIFI_STATE      = 0x24,
    SRP_T_WIFI_DATA       = 0x25,
    SRP_T_WIFI_FTM        = 0x26,
    SRP_T_WIFI_CSI        = 0x27,
    SRP_T_WIFI_PING       = 0x28,
    SRP_T_WIFI_CONFIG     = 0x29,
};

#define SRP_WIFI_SSID_MAX   32u
#define SRP_WIFI_PASS_MAX   64u
#define SRP_WIFI_ETH_MIN    14u     /* an Ethernet II header */
#define SRP_WIFI_ETH_MAX    1514u   /* header + 1500-byte payload, no FCS */

/* Bands (scan request, connect flags) */
#define SRP_WIFI_BAND_2G    0x01u
#define SRP_WIFI_BAND_5G    0x02u

/* PHY bits (AP record, state) */
#define SRP_WIFI_PHY_11B    0x01u
#define SRP_WIFI_PHY_11G    0x02u
#define SRP_WIFI_PHY_11N    0x04u
#define SRP_WIFI_PHY_11A    0x08u
#define SRP_WIFI_PHY_11AC   0x10u
#define SRP_WIFI_PHY_11AX   0x20u
#define SRP_WIFI_PHY_LR     0x40u

/* --- 0x20 SCAN --- */
#define SRP_WIFI_SCAN_PASSIVE 0x01u     /* listen only; no probe requests */
#define SRP_WIFI_SCAN_HIDDEN  0x02u     /* also list networks that hide their name */

typedef struct {
    uint8_t bands;          /* SRP_WIFI_BAND_*; 0 means both */
    uint8_t flags;          /* SRP_WIFI_SCAN_* */
    uint16_t dwell_ms;      /* per channel; 0: the C5's default */
    uint8_t channel;        /* 0: every channel of the bands */
} srp_wifi_scan_req_t;
#define SRP_WIFI_SCAN_REQ_LEN 5u

typedef struct {
    uint16_t count;         /* networks found */
    uint8_t status;         /* 0 done, 1 failed */
} srp_wifi_scan_done_t;
#define SRP_WIFI_SCAN_DONE_LEN 3u

/* --- 0x21 SCAN_GET --- */
#define SRP_WIFI_AP_CAP_WPS     0x01u
#define SRP_WIFI_AP_CAP_FTM_RSP 0x02u   /* answers FTM (802.11mc): distance can be measured */
#define SRP_WIFI_AP_CAP_FTM_INI 0x04u
#define SRP_WIFI_AP_CAP_DPP     0x08u

typedef struct {
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[SRP_WIFI_SSID_MAX];    /* not NUL-terminated; ssid_len bytes */
    uint8_t channel;        /* primary */
    uint8_t second;         /* 0 none, 1 above, 2 below */
    int8_t rssi;
    uint8_t authmode;       /* wifi_auth_mode_t */
    uint8_t pairwise;       /* wifi_cipher_type_t */
    uint8_t group;
    uint8_t phy;            /* SRP_WIFI_PHY_* */
    uint8_t bandwidth;      /* wifi_bandwidth_t: 1 20 MHz, 2 40, 3 80, 4 160, 5 80+80 */
    uint8_t caps;           /* SRP_WIFI_AP_CAP_* */
    char country[2];        /* from the beacon; 0 0 when none */
    uint8_t bss_color;      /* bits 0-5 the HE BSS color, bit 7 set when color is disabled */
    uint8_t center1;        /* 80/160 MHz centre channel, else 0 */
} srp_wifi_ap_t;
#define SRP_WIFI_AP_LEN 52u

typedef struct {
    uint16_t offset;
    uint8_t max;            /* 0: as many as fit */
} srp_wifi_scan_get_req_t;
#define SRP_WIFI_SCAN_GET_REQ_LEN 3u
/* Reply: u16 total, u8 n, then n records of SRP_WIFI_AP_LEN bytes. */
#define SRP_WIFI_SCAN_GET_HDR_LEN 3u
#define SRP_WIFI_SCAN_GET_MAX ((SRP_MAX_PAYLOAD - SRP_WIFI_SCAN_GET_HDR_LEN) / SRP_WIFI_AP_LEN)

/* --- 0x22 CONNECT --- */
#define SRP_WIFI_CONN_BSSID   0x01u     /* join this BSSID only */
#define SRP_WIFI_CONN_BRIDGE  0x02u     /* bridge to the Tab5; else a local IP stack */
#define SRP_WIFI_CONN_ONLY_5G 0x04u
#define SRP_WIFI_CONN_ONLY_2G 0x08u
#define SRP_WIFI_CONN_ROAM_KV 0x10u     /* use 802.11k neighbour reports and 802.11v BSS transition */
#define SRP_WIFI_CONN_FT      0x20u     /* 802.11r fast transition when the network offers it */
#define SRP_WIFI_CONN_PMF_REQ 0x40u     /* require protected management frames */

typedef struct {
    uint8_t flags;          /* SRP_WIFI_CONN_* */
    uint8_t channel;        /* hint; 0: any */
    uint8_t bssid[6];
    uint8_t ssid_len;       /* 1-32 */
    uint8_t ssid[SRP_WIFI_SSID_MAX];
    uint8_t pass_len;       /* 0 open; 8-63 a passphrase; 64 a hex PSK */
    uint8_t pass[SRP_WIFI_PASS_MAX];
} srp_wifi_connect_t;
#define SRP_WIFI_CONNECT_LEN 106u

/* --- 0x24 STATE --- */
typedef enum {
    SRP_WIFI_ST_IDLE         = 0,   /* not connected and not trying */
    SRP_WIFI_ST_CONNECTING   = 1,
    SRP_WIFI_ST_CONNECTED    = 2,   /* associated: bridge mode can pass frames now */
    SRP_WIFI_ST_GOT_IP       = 3,   /* local mode has an address */
    SRP_WIFI_ST_DISCONNECTED = 4,   /* lost or refused; reason says why; it retries */
} srp_wifi_state_t;

#define SRP_WIFI_STF_BRIDGE 0x01u
#define SRP_WIFI_STF_RRM    0x02u   /* this connection uses 802.11k */
#define SRP_WIFI_STF_BTM    0x04u   /* this connection uses 802.11v BSS transition */
#define SRP_WIFI_STF_FT     0x08u   /* 802.11r was asked for (ESP-IDF cannot say whether the AP used it) */
#define SRP_WIFI_STF_PMF    0x10u

typedef struct {
    uint8_t state;          /* srp_wifi_state_t */
    uint8_t reason;         /* wifi_err_reason_t of the last disconnect, 0 none */
    uint8_t flags;          /* SRP_WIFI_STF_* */
    uint8_t channel;
    uint8_t second;
    int8_t rssi;
    uint8_t phy;            /* SRP_WIFI_PHY_* of the association */
    uint8_t bandwidth;
    uint8_t authmode;
    uint8_t bssid[6];
    uint8_t ssid_len;
    uint8_t ssid[SRP_WIFI_SSID_MAX];
    uint8_t ip[4];          /* local mode; 0.0.0.0 otherwise */
    uint8_t netmask[4];
    uint8_t gateway[4];
    uint8_t dns[4];
    uint32_t since_ms;      /* C5 clock: when this state began (roam timing) */
    uint8_t mac[6];         /* the C5's station MAC: the Tab5's MAC on a bridged network */
} srp_wifi_status_t;
#define SRP_WIFI_STATUS_LEN 74u

/* --- 0x26 FTM --- */
typedef struct {
    uint8_t bssid[6];
    uint8_t channel;
    uint8_t frames;         /* 8, 16, 24, 32 or 64; 0: 32 */
    uint8_t burst_period;   /* units of 100 ms; 0: 2 */
} srp_wifi_ftm_req_t;
#define SRP_WIFI_FTM_REQ_LEN 9u

typedef enum {
    SRP_WIFI_FTM_OK          = 0,
    SRP_WIFI_FTM_UNSUPPORTED = 1,
    SRP_WIFI_FTM_REJECTED    = 2,
    SRP_WIFI_FTM_NO_RESPONSE = 3,
    SRP_WIFI_FTM_FAILED      = 4,
} srp_wifi_ftm_status_t;

typedef struct {
    uint8_t bssid[6];
    uint8_t status;         /* srp_wifi_ftm_status_t */
    uint8_t entries;        /* exchanges that went into the estimate */
    uint32_t rtt_raw_ns;
    uint32_t rtt_est_ns;
    uint32_t dist_cm;
} srp_wifi_ftm_t;
#define SRP_WIFI_FTM_LEN 20u

/* --- 0x27 CSI --- */
/* The C5 reports one LTF for each frame. LLTF alone gives the L-LTF of every frame; with HT or HE
 * also set, those frames give their own LTF instead, and only 11a/g frames give the L-LTF. */
#define SRP_WIFI_CSI_LLTF 0x01u     /* legacy long training field (any 802.11a/g/n/ac/ax frame) */
#define SRP_WIFI_CSI_HT   0x02u     /* HT-LTF of HT20/HT40 frames */
#define SRP_WIFI_CSI_HE   0x04u     /* HE-LTF of HE20 SU frames */

typedef struct {
    uint8_t on;
    uint8_t ltf;            /* SRP_WIFI_CSI_*; 0: LLTF */
    uint16_t rate_hz;       /* local mode: ping the gateway this often to make traffic; 0 none */
} srp_wifi_csi_req_t;
#define SRP_WIFI_CSI_REQ_LEN 4u

typedef struct {
    uint32_t timestamp_us;  /* C5 clock, wraps */
    int8_t rssi;
    int8_t noise_floor;
    uint8_t channel;
    uint8_t second;
    uint8_t rate;           /* the frame's rate/MCS as the C5 reports it */
    uint8_t flags;          /* bit 0: the first four bytes are invalid (the C5 marks them) */
    uint16_t len;           /* bytes of CSI that follow: int8 imaginary, real pairs */
    const int8_t *data;     /* points into the payload it was read from */
} srp_wifi_csi_t;
#define SRP_WIFI_CSI_HDR_LEN 12u

/* --- 0x28 PING (local mode) --- */
typedef struct {
    uint8_t target[4];      /* 0.0.0.0: the gateway */
    uint16_t interval_ms;   /* 0 stops */
    uint16_t size;          /* ICMP payload bytes, 0-1400 */
    uint16_t count;         /* 0: until stopped */
    uint16_t timeout_ms;    /* 0: 1000 */
} srp_wifi_ping_req_t;
#define SRP_WIFI_PING_REQ_LEN 12u

typedef struct {
    uint16_t seq;
    uint8_t status;         /* 0 reply, 1 timeout, 2 send failed */
    uint8_t ttl;
    uint32_t rtt_us;
    int8_t rssi;            /* the station's RSSI when the reply came */
    uint8_t channel;
} srp_wifi_ping_t;
#define SRP_WIFI_PING_LEN 10u

/* --- 0x29 CONFIG --- */
#define SRP_WIFI_CFG_PS 0x01u       /* allow modem power save (off by default: steadier timing) */

typedef struct {
    int8_t max_tx_dbm;      /* asked for, 2-20; 0: the C5's cap. The reply carries what it applied */
    uint8_t flags;          /* SRP_WIFI_CFG_* */
    char country[2];        /* reply only: the country code in use ("US") */
} srp_wifi_config_t;
#define SRP_WIFI_CONFIG_LEN 4u

size_t srp_wifi_scan_req_put(uint8_t *out, size_t cap, const srp_wifi_scan_req_t *r);
bool srp_wifi_scan_req_get(const uint8_t *in, size_t len, srp_wifi_scan_req_t *r);
size_t srp_wifi_scan_done_put(uint8_t *out, size_t cap, const srp_wifi_scan_done_t *d);
bool srp_wifi_scan_done_get(const uint8_t *in, size_t len, srp_wifi_scan_done_t *d);
size_t srp_wifi_scan_get_req_put(uint8_t *out, size_t cap, const srp_wifi_scan_get_req_t *r);
bool srp_wifi_scan_get_req_get(const uint8_t *in, size_t len, srp_wifi_scan_get_req_t *r);
size_t srp_wifi_ap_put(uint8_t *out, size_t cap, const srp_wifi_ap_t *a);
bool srp_wifi_ap_get(const uint8_t *in, size_t len, srp_wifi_ap_t *a);
size_t srp_wifi_connect_put(uint8_t *out, size_t cap, const srp_wifi_connect_t *c);
/* Also checks ssid_len 1-32 and pass_len 0 or 8-64. */
bool srp_wifi_connect_get(const uint8_t *in, size_t len, srp_wifi_connect_t *c);
size_t srp_wifi_status_put(uint8_t *out, size_t cap, const srp_wifi_status_t *s);
bool srp_wifi_status_get(const uint8_t *in, size_t len, srp_wifi_status_t *s);
size_t srp_wifi_ftm_req_put(uint8_t *out, size_t cap, const srp_wifi_ftm_req_t *r);
bool srp_wifi_ftm_req_get(const uint8_t *in, size_t len, srp_wifi_ftm_req_t *r);
size_t srp_wifi_ftm_put(uint8_t *out, size_t cap, const srp_wifi_ftm_t *f);
bool srp_wifi_ftm_get(const uint8_t *in, size_t len, srp_wifi_ftm_t *f);
size_t srp_wifi_csi_req_put(uint8_t *out, size_t cap, const srp_wifi_csi_req_t *r);
bool srp_wifi_csi_req_get(const uint8_t *in, size_t len, srp_wifi_csi_req_t *r);
/* An event: the header, then len CSI bytes. 0 when they do not fit. */
size_t srp_wifi_csi_put(uint8_t *out, size_t cap, const srp_wifi_csi_t *c);
bool srp_wifi_csi_get(const uint8_t *in, size_t len, srp_wifi_csi_t *c);
size_t srp_wifi_ping_req_put(uint8_t *out, size_t cap, const srp_wifi_ping_req_t *r);
bool srp_wifi_ping_req_get(const uint8_t *in, size_t len, srp_wifi_ping_req_t *r);
size_t srp_wifi_ping_put(uint8_t *out, size_t cap, const srp_wifi_ping_t *p);
bool srp_wifi_ping_get(const uint8_t *in, size_t len, srp_wifi_ping_t *p);
size_t srp_wifi_config_put(uint8_t *out, size_t cap, const srp_wifi_config_t *c);
bool srp_wifi_config_get(const uint8_t *in, size_t len, srp_wifi_config_t *c);

/* "5 GHz" when the channel is above 14, else "2.4 GHz". */
const char *srp_wifi_band_str(uint8_t channel);
/* Short names: "open", "WPA2-PSK", "WPA3-SAE" ... ; "?" for numbers it does not know. */
const char *srp_wifi_auth_str(uint8_t authmode);
/* "802.11ax" style: the newest standard in a SRP_WIFI_PHY_* set. */
const char *srp_wifi_phy_str(uint8_t phy);

#ifdef __cplusplus
}
#endif
