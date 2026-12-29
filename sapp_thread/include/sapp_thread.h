/*
 * sapp_thread: an OpenThread host on the Tab5's ESP32-P4 that drives the C5's `thread-rcp` image (an
 * IEEE 802.15.4 radio co-processor) over Spinel. The P4 runs the whole Thread stack; the C5 is the radio.
 *
 * The link (Kconfig "Sentinel Thread host"):
 * - USB serial (default): the C5 on the Tab5's USB-A port, through sapp_usbserial: a CH34x or CP210x
 *   bridge board on the `uart` image at 460800, or a C5's own USB-Serial-JTAG on the `usb` image.
 * - Native UART: UART2 on the M-Bus pins (TX GPIO37, RX GPIO38) at 460800, ESP-IDF's own interface.
 * No pin resets the C5: sapp_thread resets it in band (Spinel CMD_RESET) and never touches DTR/RTS.
 *
 * The app sets CONFIG_LWIP_IPV6=y, CONFIG_OPENTHREAD_ENABLED=y, CONFIG_OPENTHREAD_FTD=y and
 * CONFIG_OPENTHREAD_RADIO_SPINEL_UART=y (see README.md), calls nvs_flash_init() and, for the USB link,
 * board_init() and usbser_start() first. ESP-IDF 6.1 or later; without OpenThread only the plain-C
 * codecs (thread_codec.h) are built.
 *
 * Every call blocks its caller (never call from an OpenThread callback) and takes the OpenThread lock
 * itself. The network key is never logged or returned in text.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "sapp_usbserial.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const usbser_port_t *port;  /* USB link: the adapter; NULL takes the first one listed */
    uint32_t baud;              /* 0: CONFIG_SAPP_THREAD_BAUD (460800, the image's rate) */
} sth_cfg_t;

/*
 * Opens the link, resets the RCP in band, checks it (Spinel protocol, radio co-processor, RCP API
 * range, radio capabilities, and that it is built from the same OpenThread as this app, a refusal
 * with CONFIG_SAPP_THREAD_STRICT_BUILD and a warning without), then starts OpenThread and its network
 * interface. Thread itself is not started: join or form does that.
 * ESP_ERR_NOT_FOUND: no adapter. ESP_ERR_TIMEOUT: no answer. ESP_ERR_NOT_SUPPORTED: a mismatch.
 * msg (may be NULL) says what happened in a sentence for the user.
 */
esp_err_t sth_start(const sth_cfg_t *cfg, char *msg, size_t cap);
/* Leaves the network, stops OpenThread and closes the link. sth_start may be called again after. */
esp_err_t sth_stop(void);
bool sth_running(void);
/* The RCP's version string as it answered at start ("" before). */
const char *sth_rcp_version(void);

/* ---- scans (OpenThread must be started; Thread may be off) ---- */

typedef struct {
    char name[17];
    uint8_t channel;
    uint16_t pan_id;
    uint8_t ext_pan_id[8];
    uint8_t ext_addr[8];
    int8_t rssi;
    uint8_t lqi;
    bool joinable;
} sth_scan_result_t;

/* MAC active scan (beacon requests). mask: bit n = channel n, 0 for 11 to 26; ms per channel, 0 for
 * OpenThread's default. Returns the number of networks heard (up to max), or -1. */
int sth_active_scan(uint32_t mask, uint16_t ms, sth_scan_result_t *out, int max, uint32_t timeout_ms);

typedef struct {
    uint8_t channel;
    int8_t max_rssi;
} sth_energy_t;

/* Energy scan: the highest RSSI heard on each channel. mask: bit n = channel n, 0 for 11 to 26; ms per
 * channel, 0 for 300. Returns the number of channels (up to max), or -1. */
int sth_energy_scan(uint32_t mask, uint16_t ms, sth_energy_t *out, int max, uint32_t timeout_ms);

/* ---- datasets and joining ---- */

/* A new random dataset (OpenThread's otDatasetCreateNewNetwork: random keys, PAN, extended PAN,
 * mesh-local prefix, PSKc). name NULL keeps the random one, channel 0 keeps OpenThread's pick.
 * The TLVs go to tlvs (254 bytes is enough); *len is their length. */
esp_err_t sth_dataset_new(const char *name, uint8_t channel, uint8_t *tlvs, size_t *len);
/* The active dataset as TLVs (to show as hex or a QR code: it holds the network key). */
esp_err_t sth_dataset_active(uint8_t *tlvs, size_t *len);
/* Sets the active dataset and starts Thread on it: attaches as a child, then may become a router. */
esp_err_t sth_join(const uint8_t *tlvs, size_t len);
esp_err_t sth_join_hex(const char *hex);
/* sth_dataset_new and sth_join: a network of its own, becomes leader if no other partition is heard. */
esp_err_t sth_form(const char *name, uint8_t channel);
/* Stops Thread and the interface; the dataset stays in NVS. */
esp_err_t sth_leave(void);

/* ---- state and tables ---- */

typedef enum { STH_DISABLED = 0, STH_DETACHED, STH_CHILD, STH_ROUTER, STH_LEADER } sth_role_t;

typedef struct {
    sth_role_t role;
    uint32_t partition_id;
    uint16_t rloc16;
    uint8_t leader_router_id;
    uint8_t channel;
    uint16_t pan_id;
    char name[17];
} sth_state_t;

esp_err_t sth_state(sth_state_t *st);
const char *sth_role_str(sth_role_t r);

typedef struct {
    uint8_t ext_addr[8];
    uint16_t rloc16;
    int8_t avg_rssi, last_rssi;
    uint8_t lq_in;          /* 0..3 */
    uint8_t link_margin;    /* dB */
    uint32_t age_s;
    bool is_child, rx_on, ftd;
} sth_neighbor_t;

typedef struct {
    uint8_t ext_addr[8];
    uint16_t rloc16, child_id;
    int8_t avg_rssi;
    uint8_t lq_in;
    uint32_t timeout_s, age_s;
    bool rx_on, ftd;
} sth_child_t;

typedef struct {
    uint8_t router_id;
    uint16_t rloc16;
    uint8_t ext_addr[8];
    uint8_t next_hop;       /* 63: none */
    uint8_t path_cost;
    uint8_t lq_in, lq_out;
    uint8_t age_s;
    bool link;              /* a direct link to this router */
} sth_router_t;

/* Own tables. Each returns the number of rows (up to max), or -1. */
int sth_neighbors(sth_neighbor_t *out, int max);
int sth_children(sth_child_t *out, int max);
int sth_routers(sth_router_t *out, int max);

/* ---- Network Diagnostic get to one node ---- */

#define STH_DIAG_MAX_ROUTES 63
#define STH_DIAG_MAX_CHILDREN 64

typedef struct {
    uint16_t rloc16;                /* the node that answered */
    bool have_route, have_children, have_conn;
    int route_n;
    struct {
        uint8_t router_id, lq_in, lq_out, cost;     /* cost 0: no route */
    } route[STH_DIAG_MAX_ROUTES];
    int child_n;
    struct {
        uint16_t child_id;
        uint8_t lq;                 /* 0: the node cannot tell */
        uint8_t timeout_exp;        /* poll timeout 2^(n-4) s */
        bool rx_on, ftd;
    } child[STH_DIAG_MAX_CHILDREN];
    /* Connectivity: the node's link quality counts and its view of the leader. */
    uint8_t lq3, lq2, lq1, leader_cost, active_routers;
    int8_t parent_priority;
} sth_diag_t;

/* Asks the node at rloc16 (its RLOC address in the mesh-local prefix) for its Route64, Child Table and
 * Connectivity TLVs, and waits for the answer. Needs CONFIG_SAPP_THREAD_NETDIAG (see its help):
 * ESP_ERR_NOT_SUPPORTED without it. */
esp_err_t sth_diag_get(uint16_t rloc16, sth_diag_t *out, uint32_t timeout_ms);

/* ---- ping ---- */

typedef struct {
    uint16_t sent, received;
    uint16_t min_ms, max_ms;
    uint32_t avg_ms;
} sth_ping_t;

/* ICMPv6 echo from OpenThread's own stack on the Thread interface. addr: an IPv6 address
 * ("fdde:ad00:beef:0:0:ff:fe00:fc00", say). size 0, count 0: OpenThread's defaults. */
esp_err_t sth_ping(const char *addr, uint16_t size, uint16_t count, uint32_t timeout_ms, sth_ping_t *out);

#ifdef __cplusplus
}
#endif
