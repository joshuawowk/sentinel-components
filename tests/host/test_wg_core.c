/* sapp_wg: wg_core.c (keys, addresses, routes, wg-quick files) and the ciphers under it. The
 * cipher vectors are RFC 7748's, or made by wg_vectors.py with Python's own crypto. */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "crypto.h"
#include "t.h"
#include "wg_core.h"
#include "wg_vectors.h"

static void test_x25519(void)
{
    const uint8_t *k[] = {WGV_X25519_0_K, WGV_X25519_1_K, WGV_X25519_2_K};
    const uint8_t *u[] = {WGV_X25519_0_U, WGV_X25519_1_U, WGV_X25519_2_U};
    const uint8_t *o[] = {WGV_X25519_0_OUT, WGV_X25519_1_OUT, WGV_X25519_2_OUT};
    for (int i = 0; i < 3; i++) {
        uint8_t out[32];
        CHECK(wireguard_x25519(out, k[i], u[i]) == 0 && !memcmp(out, o[i], 32));
    }
    uint8_t pub[32];
    CHECK(wgc_key_public(WGV_ALICE, pub) && !memcmp(pub, WGV_ALICE_PUB, 32));

    /* RFC 7748 5.2: 1000 iterations from k = u = 9 */
    uint8_t kk[32] = {9}, uu[32] = {9}, r[32];
    for (int i = 0; i < 1000; i++) {
        wireguard_x25519(r, kk, uu);
        memcpy(uu, kk, 32);
        memcpy(kk, r, 32);
    }
    CHECK(!memcmp(kk, WGV_X1000, 32));

    /* a point of small order gives zero: refused */
    uint8_t zero_point[32] = {0};
    CHECK(wireguard_x25519(r, WGV_ALICE, zero_point) != 0);

    /* clamping */
    uint8_t c[32];
    memset(c, 0xFF, sizeof(c));
    wgc_key_clamp(c);
    CHECK(c[0] == 0xF8 && c[31] == 0x7F);
    memset(c, 0, sizeof(c));
    wgc_key_clamp(c);
    CHECK(c[0] == 0 && c[31] == 0x40);
}

static void test_ciphers(void)
{
    uint8_t out[sizeof(WGV_AEAD_PLAIN) + 16], back[sizeof(WGV_AEAD_PLAIN)];
    wireguard_aead_encrypt(out, WGV_AEAD_PLAIN, sizeof(WGV_AEAD_PLAIN), WGV_AEAD_AD, sizeof(WGV_AEAD_AD),
                           WGV_AEAD_CTR, WGV_AEAD_KEY);
    CHECK(sizeof(out) == sizeof(WGV_AEAD_OUT) && !memcmp(out, WGV_AEAD_OUT, sizeof(out)));
    CHECK(wireguard_aead_decrypt(back, out, sizeof(out), WGV_AEAD_AD, sizeof(WGV_AEAD_AD), WGV_AEAD_CTR,
                                 WGV_AEAD_KEY) &&
          !memcmp(back, WGV_AEAD_PLAIN, sizeof(back)));
    out[5] ^= 0x40;
    CHECK(!wireguard_aead_decrypt(back, out, sizeof(out), WGV_AEAD_AD, sizeof(WGV_AEAD_AD), WGV_AEAD_CTR,
                                  WGV_AEAD_KEY));
    out[5] ^= 0x40;
    CHECK(!wireguard_aead_decrypt(back, out, sizeof(out), WGV_AEAD_AD, sizeof(WGV_AEAD_AD), WGV_AEAD_CTR + 1,
                                  WGV_AEAD_KEY));

    uint8_t xo[16 + 16], xb[16];
    wireguard_xaead_encrypt(xo, WGV_AEAD_PLAIN, 16, WGV_AEAD_AD, sizeof(WGV_AEAD_AD), WGV_XAEAD_NONCE, WGV_AEAD_KEY);
    CHECK(sizeof(xo) == sizeof(WGV_XAEAD_OUT) && !memcmp(xo, WGV_XAEAD_OUT, sizeof(xo)));
    CHECK(wireguard_xaead_decrypt(xb, xo, sizeof(xo), WGV_AEAD_AD, sizeof(WGV_AEAD_AD), WGV_XAEAD_NONCE,
                                  WGV_AEAD_KEY) &&
          !memcmp(xb, WGV_AEAD_PLAIN, 16));

    static const uint8_t abc[32] = {0x50, 0x8c, 0x5e, 0x8c, 0x32, 0x7c, 0x14, 0xe2, 0xe1, 0xa7, 0x2b,
                                    0xa3, 0x4e, 0xeb, 0x45, 0x2f, 0x37, 0x45, 0x8b, 0x20, 0x9e, 0xd6,
                                    0x3a, 0x29, 0x4d, 0x99, 0x9b, 0x4c, 0x86, 0x67, 0x59, 0x82};
    uint8_t h[32];
    wireguard_blake2s(h, 32, NULL, 0, "abc", 3);
    CHECK(!memcmp(h, abc, 32));
}

static void test_keys(void)
{
    char b64[WGC_KEY_B64];
    uint8_t k[32];
    wgc_key_encode(WGV_ALICE_PUB, b64);
    CHECK(!strcmp(b64, "hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo="));
    CHECK(wgc_key_decode(b64, k) && !memcmp(k, WGV_ALICE_PUB, 32));
    uint8_t all[32];
    for (int i = 0; i < 32; i++) {
        all[i] = (uint8_t)(i * 37 + 11);
    }
    wgc_key_encode(all, b64);
    CHECK(strlen(b64) == 44 && wgc_key_decode(b64, k) && !memcmp(k, all, 32));
    CHECK(!wgc_key_decode("hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo", k));      /* no '=' */
    CHECK(!wgc_key_decode("hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo==", k));    /* 45 */
    CHECK(!wgc_key_decode("hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTm*=", k));     /* bad char */
    CHECK(!wgc_key_decode("hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmp=", k));     /* stray low bits */
    CHECK(!wgc_key_decode("", k));
    CHECK(!wgc_key_decode(NULL, k));
    CHECK(wgc_key_valid("hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo="));
    CHECK(!wgc_key_valid("hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo= "));
}

static void test_addresses(void)
{
    uint32_t ip;
    uint8_t p;
    char s[16];
    CHECK(wgc_ip4("10.8.0.2", &ip) && ip == 0x0A080002);
    CHECK(wgc_ip4("255.255.255.255", &ip) && ip == 0xFFFFFFFF);
    CHECK(wgc_ip4("0.0.0.0", &ip) && ip == 0);
    CHECK(!wgc_ip4("256.1.1.1", &ip));
    CHECK(!wgc_ip4("1.2.3", &ip));
    CHECK(!wgc_ip4("1.2.3.4.5", &ip));
    CHECK(!wgc_ip4("01.2.3.4", &ip));
    CHECK(!wgc_ip4("1.2.3.4 ", &ip));
    CHECK(!wgc_ip4("-1.2.3.4", &ip));
    CHECK(!wgc_ip4("", &ip));
    CHECK(!wgc_ip4(NULL, &ip));
    wgc_ip4_str(0xC0A80A01, s);
    CHECK(!strcmp(s, "192.168.10.1"));

    CHECK(wgc_mask(0) == 0 && wgc_mask(8) == 0xFF000000 && wgc_mask(24) == 0xFFFFFF00 && wgc_mask(32) == 0xFFFFFFFF);
    CHECK(wgc_cidr("10.8.0.2/24", &ip, &p) && ip == 0x0A080002 && p == 24);
    CHECK(wgc_cidr("10.8.0.2", &ip, &p) && p == 32);
    CHECK(wgc_cidr("0.0.0.0/0", &ip, &p) && ip == 0 && p == 0);
    CHECK(!wgc_cidr("10.8.0.2/33", &ip, &p));
    CHECK(!wgc_cidr("10.8.0.2/", &ip, &p));
    CHECK(!wgc_cidr("10.8.0.2/024", &ip, &p));
    CHECK(!wgc_cidr("10.8.0.2/24x", &ip, &p));
    CHECK(!wgc_cidr("fd00::2/64", &ip, &p));

    char host[64];
    uint16_t port;
    CHECK(wgc_endpoint("vpn.example.net:51821", host, sizeof(host), &port) && !strcmp(host, "vpn.example.net") &&
          port == 51821);
    CHECK(wgc_endpoint("203.0.113.5", host, sizeof(host), &port) && !strcmp(host, "203.0.113.5") && port == 51820);
    CHECK(wgc_endpoint("lab-gw_1:1", host, sizeof(host), &port) && port == 1);
    CHECK(!wgc_endpoint("host:0", host, sizeof(host), &port));
    CHECK(!wgc_endpoint("host:65536", host, sizeof(host), &port));
    CHECK(!wgc_endpoint("host:", host, sizeof(host), &port));
    CHECK(!wgc_endpoint(":51820", host, sizeof(host), &port));
    CHECK(!wgc_endpoint("[2001:db8::1]:51820", host, sizeof(host), &port));
    CHECK(!wgc_endpoint("2001:db8::1", host, sizeof(host), &port));
    CHECK(!wgc_endpoint("ho st:1", host, sizeof(host), &port));
    CHECK(!wgc_endpoint("abcdef:1", host, 6, &port));      /* does not fit */
    CHECK(wgc_endpoint("abcde:1", host, 6, &port));
    CHECK(!wgc_endpoint("", host, sizeof(host), &port));
}

static void test_routes(void)
{
    wgc_route_t r[WGC_ROUTES_MAX];
    int skipped = 0;
    char s[200];
    CHECK(wgc_routes("10.8.0.0/24, 192.168.10.7/24 ,fd00::/64,::/0", r, WGC_ROUTES_MAX, &skipped) == 2);
    CHECK(skipped == 2);
    CHECK(r[0].net == 0x0A080000 && r[0].prefix == 24 && r[1].net == 0xC0A80A00 && r[1].prefix == 24);
    CHECK(wgc_route_match(r, 2, 0x0A0800FE) && wgc_route_match(r, 2, 0xC0A80A01));
    CHECK(!wgc_route_match(r, 2, 0x0A080100) && !wgc_route_match(r, 2, 0xC0A80B01));
    CHECK(wgc_routes_str(r, 2, s, sizeof(s)) && !strcmp(s, "10.8.0.0/24,192.168.10.0/24"));
    CHECK(!wgc_routes_str(r, 2, s, 12));
    CHECK(wgc_routes("0.0.0.0/0", r, WGC_ROUTES_MAX, NULL) == 1 && wgc_route_match(r, 1, 0x08080808));
    CHECK(wgc_routes("10.0.0.0/8,10.0.0.0/8", r, WGC_ROUTES_MAX, NULL) == 1);          /* duplicate */
    CHECK(wgc_routes("10.1.2.3", r, WGC_ROUTES_MAX, NULL) == 1 && r[0].prefix == 32);
    CHECK(wgc_routes("", r, WGC_ROUTES_MAX, NULL) == 0);
    CHECK(wgc_routes("10.0.0.0/8,", r, WGC_ROUTES_MAX, NULL) == 1);
    CHECK(wgc_routes("10.0.0.0/8,bogus", r, WGC_ROUTES_MAX, NULL) == -1);
    CHECK(wgc_routes("1.0.0.0/8,2.0.0.0/8,3.0.0.0/8", r, 2, NULL) == -2);
    CHECK(wgc_routes(NULL, r, WGC_ROUTES_MAX, NULL) == -1);
}

static const char CONF[] =
    "# lab tunnel\r\n"
    "[Interface]\r\n"
    "PrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\r\n"
    "Address = 10.8.0.2/24, fd00::2/64\r\n"
    "DNS = 10.8.0.1\r\n"
    "ListenPort = 51820\r\n"
    "\r\n"
    "[Peer]\r\n"
    "PublicKey = hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo=\r\n"
    "PresharedKey = hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo= # same as the key, for the test\r\n"
    "Endpoint = lab.example.net:51821\r\n"
    "AllowedIPs = 10.8.0.0/24\r\n"
    "AllowedIPs = 192.168.10.0/24, ::/0\r\n"
    "PersistentKeepalive = 25\r\n";

static void test_conf(void)
{
    wgc_t c;
    char err[96];
    CHECK(wgc_parse_conf(CONF, &c, err, sizeof(err)));
    CHECK(!strcmp(c.priv, "dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo="));
    CHECK(!strcmp(c.peer, "hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo="));
    CHECK(!strcmp(c.psk, c.peer));
    CHECK(c.addr == 0x0A080002 && c.prefix == 24);
    CHECK(!strcmp(c.host, "lab.example.net") && c.port == 51821);
    CHECK(c.keepalive == 25 && c.keepalive_set);
    CHECK(c.nroutes == 2 && c.routes[1].net == 0xC0A80A00);
    CHECK(c.skipped == 2 && c.dns);

    /* lower-case keys, no keepalive, no preshared key */
    CHECK(wgc_parse_conf("[interface]\nprivatekey=dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\naddress=10.9.0.5/32\n"
                         "[peer]\npublickey=hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo=\nendpoint=1.2.3.4:5\n"
                         "allowedips=0.0.0.0/0",
                         &c, err, sizeof(err)));
    CHECK(!c.psk[0] && !c.keepalive_set && c.keepalive == 0 && c.nroutes == 1 && c.routes[0].prefix == 0);

    struct {
        const char *text, *want;
    } bad[] = {
        {"PrivateKey = x\n", "line 1: PrivateKey outside a section"},
        {"[Interface]\nPrivateKey = nope\n", "line 2: PrivateKey is not a WireGuard key"},
        {"[Interface]\nFoo = 1\n", "line 2: unknown setting Foo"},
        {"[Wat]\n", "line 1: unknown section [Wat]"},
        {"[Interface]\nno equals\n", "line 2: no '='"},
        {"[Interface]\n[Peer]\n[Peer]\n", "line 3: only one [Peer] is supported"},
        {"[Interface]\nAddress = 10.0.0.1/40\n", "line 2: Address 10.0.0.1/40"},
        {"[Interface]\nPrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\n", "no IPv4 Address"},
        {"[Interface]\nPrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\nAddress = fd00::2/64\n",
         "no IPv4 Address"},
        {"[Interface]\nPrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\nAddress = 10.0.0.2/24\n",
         "no [Peer] with a PublicKey"},
        {"[Interface]\nPrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\nAddress = 10.0.0.2/24\n[Peer]\n"
         "PublicKey = hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo=\nAllowedIPs = 10.0.0.0/24\n",
         "no Endpoint"},
        {"[Interface]\nPrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\nAddress = 10.0.0.2/24\n[Peer]\n"
         "PublicKey = hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo=\nEndpoint = a:1\n",
         "no AllowedIPs"},
        {"[Interface]\nPrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\nAddress = 10.0.0.2/24\n[Peer]\n"
         "PublicKey = hSDwCYkwp1R0i33ctD73Wg2/Og0mOBr066SpjqqbTmo=\nEndpoint = a:1\nAllowedIPs = ::/0\n",
         "AllowedIPs has no IPv4 route"},
        {"[Peer]\nEndpoint = [::1]:1\n", "line 2: Endpoint must be host:port (IPv4 or a name)"},
        {"[Peer]\nPersistentKeepalive = 70000\n", "line 2: PersistentKeepalive"},
        {"[Peer]\nAllowedIPs = 1.0.0.0/8,2.0.0.0/8,3.0.0.0/8,4.0.0.0/8,5.0.0.0/8,6.0.0.0/8,7.0.0.0/8,8.0.0.0/8,"
         "9.0.0.0/8\n",
         "line 2: more than 8 allowed IPs"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        bool ok = wgc_parse_conf(bad[i].text, &c, err, sizeof(err));
        CHECK(!ok && !strcmp(err, bad[i].want));
        if (ok || strcmp(err, bad[i].want)) {
            printf("  case %zu: got \"%s\"\n", i, ok ? "(ok)" : err);
        }
    }
    char longline[700];
    memset(longline, 'a', sizeof(longline) - 1);
    longline[sizeof(longline) - 1] = 0;
    CHECK(!wgc_parse_conf(longline, &c, err, sizeof(err)) && !strcmp(err, "line 1: too long"));
    CHECK(!wgc_parse_conf(NULL, &c, err, sizeof(err)));
}

static void test_blank(void)
{
    char *t = strdup(CONF);
    size_t n = strlen(t);
    CHECK(wgc_blank_secrets(t) == 2);
    CHECK(strlen(t) == n);
    CHECK(!strstr(t, "dwdtCnMYpX08") && strstr(t, "PrivateKey =") && strstr(t, "PublicKey = hSDwCYkw"));
    CHECK(strstr(t, "# same as the key"));          /* a comment after the value stays */
    CHECK(strstr(t, "Address = 10.8.0.2/24"));
    wgc_t c;
    char err[96];
    CHECK(!wgc_parse_conf(t, &c, err, sizeof(err)));    /* the blanked file no longer has a key */
    free(t);
    char old[] = "# PrivateKey = abc=\n;#presharedkey=def # why\n# a note = 1\n";
    CHECK(wgc_blank_secrets(old) == 2 && !strstr(old, "abc") && !strstr(old, "def") && strstr(old, "# why") && strstr(old, "note = 1"));
    char none[] = "[Peer]\nEndpoint = a:1\n";
    CHECK(wgc_blank_secrets(none) == 0);
}

static void test_overwrite(void)
{
    char path[] = "/tmp/wg_core_XXXXXX", got[64] = "";
    int fd = mkstemp(path);
    CHECK(fd >= 0 && write(fd, "PrivateKey = secret\nrest", 24) == 24);
    struct stat a, b;
    CHECK(fstat(fd, &a) == 0);
    CHECK(wgc_overwrite(path, "PrivateKey =       \nrest", 24));
    CHECK(stat(path, &b) == 0 && a.st_ino == b.st_ino && b.st_size == 24);         /* in place */
    CHECK(pread(fd, got, sizeof(got), 0) == 24 && !strcmp(got, "PrivateKey =       \nrest"));
    close(fd);
    unlink(path);
    CHECK(!wgc_overwrite(path, "x", 1));                                            /* not there: no new file */
    CHECK(stat(path, &b) != 0);
    CHECK(!wgc_overwrite("/dev/full", "x", 1));                                     /* a write that fails */
}

static void test_dns(void)
{
    uint8_t q[WGC_DNS_QUERY_MAX], r[512];
    uint32_t ip = 0;
    size_t qn = wgc_dns_query("vpn.example.org", 0x1234, q, sizeof(q));
    CHECK(qn == 12 + 17 + 4 && !memcmp(q + 12, "\3vpn\7example\3org\0\0\1\0\1", 21));
    CHECK(!wgc_dns_query("", 1, q, sizeof(q)) && !wgc_dns_query("a..b", 1, q, sizeof(q)) && !wgc_dns_query("a.b", 1, q, 8));
    char most[WGC_HOST_MAX];
    memset(most, 'a', sizeof(most));
    most[30] = '.';
    most[sizeof(most) - 1] = 0;
    CHECK(wgc_dns_query(most, 1, r, WGC_DNS_QUERY_MAX) == 12 + 63 + 2 + 4 - 0);

    /* an alias, then the address */
    static const uint8_t tail[] = {0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 9, 0, 4, 1, 'x', 0xc0, 16,
                                   0xc0, 33, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 192, 0, 2, 7};
    qn = wgc_dns_query("vpn.example.org", 0x1234, q, sizeof(q));
    memcpy(r, q, qn);
    r[2] |= 0x80;
    r[7] = 2;
    r[13] = 'V';                                                                    /* the case may differ */
    memcpy(r + qn, tail, sizeof(tail));
    size_t n = qn + sizeof(tail);
    CHECK(wgc_dns_answer(r, n, q, qn, &ip) && ip == 0xc0000207u);
    for (size_t cut = 0; cut < n; cut++) {
        uint8_t *exact = malloc(cut ? cut : 1);                                     /* ASan sees a read behind it */
        memcpy(exact, r, cut);
        CHECK(!wgc_dns_answer(exact, cut, q, qn, &ip));
        free(exact);
    }
    r[1] ^= 1;
    CHECK(!wgc_dns_answer(r, n, q, qn, &ip));                                       /* another question's */
    r[1] ^= 1;
    r[3] = 3;
    CHECK(!wgc_dns_answer(r, n, q, qn, &ip));                                       /* no such name */
    r[3] = 0;
    r[14] = 'x';
    CHECK(!wgc_dns_answer(r, n, q, qn, &ip));                                       /* another name */
    r[14] = 'p';
    srand(7);
    for (int i = 0; i < 200000; i++) {                                              /* damaged ones: no read outside */
        uint8_t *d = malloc(n);
        memcpy(d, r, n);
        for (int k = rand() % 6; k >= 0; k--) {
            d[(size_t)rand() % n] = (uint8_t)rand();
        }
        wgc_dns_answer(d, n, q, qn, &ip);
        free(d);
    }
}

int main(void)
{
    test_x25519();
    test_ciphers();
    test_keys();
    test_addresses();
    test_routes();
    test_conf();
    test_blank();
    test_overwrite();
    test_dns();
    return DONE();
}
