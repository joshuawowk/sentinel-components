/*
 * sapp_wg: the parts with no ESP-IDF in them (tests/host builds them on a PC): keys, addresses,
 * routes, and the wg-quick configuration file.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WGC_KEY_LEN     32
#define WGC_KEY_B64     45      /* 44 base64 characters and the NUL */
#define WGC_ROUTES_MAX  8       /* allowed IPs; the same as CONFIG_WIREGUARD_MAX_SRC_IPS */
#define WGC_HOST_MAX    64
#define WGC_PORT        51820

typedef struct {
    uint32_t net;               /* host byte order, already masked */
    uint8_t prefix;             /* 0..32 */
} wgc_route_t;

/* One tunnel to one peer, as read from a wg-quick file or the settings. */
typedef struct {
    char priv[WGC_KEY_B64];     /* this Tab5's private key */
    char peer[WGC_KEY_B64];     /* the peer's public key */
    char psk[WGC_KEY_B64];      /* preshared key, "" without */
    uint32_t addr;              /* tunnel address, host byte order */
    uint8_t prefix;             /* its prefix length */
    char host[WGC_HOST_MAX];    /* endpoint host name or address */
    uint16_t port;
    uint16_t keepalive;         /* seconds, 0 = off */
    bool keepalive_set;         /* the file has PersistentKeepalive */
    wgc_route_t routes[WGC_ROUTES_MAX];
    int nroutes;
    int skipped;                /* IPv6 addresses and routes left out */
    bool dns;                   /* the file names a DNS server (not used) */
} wgc_t;

/* A WireGuard key: 44 base64 characters ending in '=', decoding to 32 bytes. */
bool wgc_key_decode(const char *b64, uint8_t out[WGC_KEY_LEN]);
void wgc_key_encode(const uint8_t key[WGC_KEY_LEN], char out[WGC_KEY_B64]);
bool wgc_key_valid(const char *b64);

/* Curve25519: clamp a random private key; its public key. False for an unusable key. */
void wgc_key_clamp(uint8_t key[WGC_KEY_LEN]);
bool wgc_key_public(const uint8_t priv[WGC_KEY_LEN], uint8_t pub[WGC_KEY_LEN]);

/* "10.8.0.2" (strict dotted quad, no leading zeros), host byte order. */
bool wgc_ip4(const char *s, uint32_t *out);
void wgc_ip4_str(uint32_t ip, char out[16]);
uint32_t wgc_mask(uint8_t prefix);
/* "10.8.0.2/24" or "10.8.0.2" (= /32). The address is kept as written (not masked). */
bool wgc_cidr(const char *s, uint32_t *ip, uint8_t *prefix);
/* "host:port" or "host" (port 51820). IPv6 "[...]" is refused. */
bool wgc_endpoint(const char *s, char *host, size_t cap, uint16_t *port);

/*
 * A comma-separated route list ("10.8.0.0/24, 192.168.10.0/24", spaces allowed). IPv6 entries
 * are skipped and counted in *skipped (may be NULL). Duplicates are dropped. Returns the number
 * of routes, -1 for a malformed entry, -2 for more than max.
 */
int wgc_routes(const char *list, wgc_route_t *out, int max, int *skipped);
bool wgc_route_match(const wgc_route_t *r, int n, uint32_t ip);
/* Back to "a/b,c/d"; false if cap is too small. */
bool wgc_routes_str(const wgc_route_t *r, int n, char *out, size_t cap);

/*
 * A wg-quick file: [Interface] PrivateKey, Address, DNS, ListenPort (ignored), MTU (ignored);
 * [Peer] PublicKey, PresharedKey, Endpoint, AllowedIPs, PersistentKeepalive. One peer.
 * Key names are not case-sensitive. On failure err gets a short reason (with the line number).
 */
bool wgc_parse_conf(const char *text, wgc_t *out, char *err, size_t errcap);

/* Overwrite the values of PrivateKey and PresharedKey in a wg-quick file's text with spaces
 * (the length stays the same). Returns how many it blanked. */
int wgc_blank_secrets(char *text);

/* Writes text over the start of an existing file, in the same place on the card (a new file would leave the old
 * content behind), and has it written out. False when any of that failed. */
bool wgc_overwrite(const char *path, const char *text, size_t n);

/* A DNS question for host's IPv4 address; its length, 0 when host is no host name. */
#define WGC_DNS_QUERY_MAX (12 + WGC_HOST_MAX + 2 + 4)
size_t wgc_dns_query(const char *host, uint16_t id, uint8_t *out, size_t cap);
/* The first address in an answer to that question. False for anything else. */
bool wgc_dns_answer(const uint8_t *r, size_t n, const uint8_t *q, size_t qn, uint32_t *ip);

#ifdef __cplusplus
}
#endif
