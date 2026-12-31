/*
 * USB Ethernet (CDC-ECM and CDC-NCM) without the USB stack: descriptor parsing and NCM
 * transfer blocks. Pure C, so the host test of the driver (tests/host/test_eth_usb.c) runs it.
 *
 * References: USB CDC 1.2 (ECM120, Ethernet Control Model), USB CDC NCM 1.0 (Network
 * Control Model: NTB16, NTH16, NDP16).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ETHP_ECM 1
#define ETHP_NCM 2

/* What a configuration descriptor says about its USB Ethernet function. */
typedef struct {
    uint8_t proto;          /* ETHP_ECM, ETHP_NCM, or 0: none in this configuration */
    uint8_t config_value;   /* bConfigurationValue */
    uint8_t ctrl_if;        /* communications interface (notifications, class requests) */
    uint8_t data_if;        /* data interface */
    uint8_t data_alt;       /* its alternate setting with the bulk endpoints (usually 1) */
    uint8_t in_ep, out_ep;  /* bulk endpoints */
    uint16_t in_mps, out_mps;
    uint8_t notify_ep;      /* interrupt IN on the communications interface; 0 if none */
    uint16_t notify_mps;
    uint8_t mac_str;        /* string index of the MAC address (iMACAddress); 0 if none */
    uint16_t max_segment;   /* wMaxSegmentSize (1514 when the descriptor has none) */
    uint8_t ncm_caps;       /* bmNetworkCapabilities (NCM) */
} ethp_func_t;

/* Find the first CDC-ECM or CDC-NCM function in a configuration descriptor (the whole
 * wTotalLength). True when one with a usable data interface was found. */
bool ethp_find_function(const uint8_t *cfg, size_t len, ethp_func_t *out);

/* iMACAddress: a string descriptor of 12 hex digits ("0050B6123456"). */
bool ethp_parse_mac(const uint8_t *str_desc, size_t len, uint8_t mac[6]);

/* NCM GET_NTB_PARAMETERS reply (28 bytes). */
typedef struct {
    uint16_t formats;           /* bmNtbFormatsSupported: bit 0 NTB16, bit 1 NTB32 */
    uint32_t in_max;            /* dwNtbInMaxSize */
    uint16_t in_divisor, in_remainder, in_align;
    uint32_t out_max;           /* dwNtbOutMaxSize */
    uint16_t out_divisor, out_remainder, out_align;
    uint16_t out_max_datagrams; /* 0: no limit */
} ethp_ntb_params_t;

bool ethp_parse_ntb_params(const uint8_t *p, size_t len, ethp_ntb_params_t *out);

/* Build an NTB16 holding one Ethernet frame: NTH16, NDP16, then the frame at an offset the
 * device's divisor/remainder asks for. Returns the block length, or 0 if it does not fit
 * in cap or in the device's dwNtbOutMaxSize. */
size_t ethp_ncm_build(uint8_t *out, size_t cap, const uint8_t *frame, size_t len, uint16_t seq,
                      const ethp_ntb_params_t *prm);

/* Walk an NTB16 from the device and call cb for every datagram in it. Returns the number of
 * datagrams, or -1 if the block is malformed (nothing is delivered from a bad header). */
typedef void (*ethp_dgram_cb_t)(const uint8_t *frame, size_t len, void *ctx);
int ethp_ncm_parse(const uint8_t *ntb, size_t len, ethp_dgram_cb_t cb, void *ctx);
