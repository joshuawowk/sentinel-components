/*
 * A fixed IPv4 address for one saved network: its text, what makes it valid, and when to stop using a wrong one
 * (docs/shared-settings.md, "Fixed address"). Plain C: the launcher compiles it too, and tests/host checks it.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Addresses as numbers: 192.168.1.50 is 0xC0A80132. */
typedef struct {
    uint32_t addr, gw;
    uint32_t dns[2];        /* 0: none; without any the gateway is asked */
    uint8_t bits;           /* of the network, 24 for 255.255.255.0; 0: no fixed address */
} sn_ip4_t;

typedef enum {
    SN_IP4_OK = 0,
    SN_IP4_TEXT,            /* not "address/bits gateway [dns [dns]]" */
    SN_IP4_ADDR,            /* not an address a device can have, or its network's first or last */
    SN_IP4_MASK,            /* bits not from 8 to 30, or a mask with holes */
    SN_IP4_GATEWAY,         /* not another device's address in the same network */
    SN_IP4_DNS,
} sn_ip4_err_t;

#define SN_IP4_TEXT_LEN 68  /* the longest text with its NUL, as sn_ip4_format() writes it */
#define SN_IP4_IN_LEN   100 /* ... and as it is taken from a person: longer is refused, never cut */

/* "192.168.1.50/24 192.168.1.1 1.1.1.1"; the mask also as 255.255.255.0. out is all zero unless it returns SN_IP4_OK. */
sn_ip4_err_t sn_ip4_parse(const char *text, sn_ip4_t *out);
/* One address. False when it is not exactly that. */
bool sn_ip4_addr(const char *text, uint32_t *out);
/* "24", "/24" or "255.255.255.0" to 24; 0 when it is neither. */
uint8_t sn_ip4_mask(const char *text);
sn_ip4_err_t sn_ip4_check(const sn_ip4_t *ip);
/* Returns out, "" without a fixed address. */
const char *sn_ip4_format(const sn_ip4_t *ip, char out[SN_IP4_TEXT_LEN]);
const char *sn_ip4_dotted(uint32_t a, char out[16]);
/* A sentence for the person who entered it. */
const char *sn_ip4_why(sn_ip4_err_t e);

/* While a network with a fixed address is connected, asked every few seconds. */
#define SN_ADDR_NOTICE_MS 15000
#define SN_ADDR_AUTO_MS   60000
#define SN_ADDR_LEASE_MS  10000     /* under SN_WIFI_STUCK_MS: the address is back before the network is left for another */

typedef enum {
    SN_ADDR_NONE = 0,
    SN_ADDR_NOTICE,         /* the gateway does not answer: say so */
    SN_ADDR_GO_AUTO,        /* switch this connection to DHCP */
    SN_ADDR_GO_FIXED,       /* no DHCP server either: back */
} sn_addr_act_t;

typedef enum {
    SN_ADDR_OFF = 0,        /* no fixed address, or not connected */
    SN_ADDR_CHECKING,
    SN_ADDR_GOOD,           /* the gateway answered */
    SN_ADDR_NO_GATEWAY,     /* said so, still asking */
    SN_ADDR_TRYING_AUTO,
    SN_ADDR_AUTO,           /* an automatic one instead, until the next connection */
    SN_ADDR_ALONE,          /* the fixed one stays, without a gateway (no DHCP either, or to be kept); still asking */
} sn_addr_phase_t;

typedef struct {
    int64_t since;
    sn_addr_phase_t phase;
    bool keep;              /* a person said to keep it: no notice, and never DHCP */
} sn_addr_watch_t;

/* The fixed address was set just now. */
void sn_addr_start(sn_addr_watch_t *w, int64_t now_ms, bool keep);
sn_addr_act_t sn_addr_step(sn_addr_watch_t *w, int64_t now_ms, bool gateway_answers, bool have_lease);

#ifdef __cplusplus
}
#endif
