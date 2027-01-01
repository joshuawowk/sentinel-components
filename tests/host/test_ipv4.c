/* The fixed address of a saved network: text, checks, and the watch over a wrong one. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sn_ipv4.h"
#include "t.h"

static sn_ip4_err_t err(const char *t) { sn_ip4_t ip; return sn_ip4_parse(t, &ip); }

static void test_text(void)
{
    sn_ip4_t ip;
    char t[SN_IP4_TEXT_LEN];
    CHECK(sn_ip4_parse("192.168.1.50/24 192.168.1.1 1.1.1.1 8.8.8.8", &ip) == SN_IP4_OK);
    CHECK(ip.addr == 0xC0A80132 && ip.gw == 0xC0A80101 && ip.dns[0] == 0x01010101 && ip.dns[1] == 0x08080808 && ip.bits == 24);
    CHECK(!strcmp(sn_ip4_format(&ip, t), "192.168.1.50/24 192.168.1.1 1.1.1.1 8.8.8.8"));
    CHECK(sn_ip4_parse("  10.0.0.2/255.255.0.0   10.0.255.1 ", &ip) == SN_IP4_OK && ip.bits == 16 && !ip.dns[0]);
    CHECK(!strcmp(sn_ip4_format(&ip, t), "10.0.0.2/16 10.0.255.1"));
    CHECK(sn_ip4_parse("223.255.255.250/30 223.255.255.249 223.255.255.251 223.255.255.252", &ip) == SN_IP4_OK &&
          strlen(sn_ip4_format(&ip, t)) == SN_IP4_TEXT_LEN - 2);
    static const char *const bad[] = {"", "192.168.1.50", "192.168.1.50/24", "192.168.1.50/24 ", "192.168.1/24 192.168.1.1", "192.168.1.256/24 192.168.1.1",
        "192.168.1.50/24 192.168.1.1 1.1.1.1 8.8.8.8 9.9.9.9", "192.168.1.50/24 router", "192.168.1.50/24 192.168.1.1x",
        "192.168.1.50 /24 192.168.1.1", "1921.168.1.50/24 192.168.1.1", "192.168.1.50/24,192.168.1.1", "-1.2.3.4/24 1.2.3.1"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(sn_ip4_parse(bad[i], &ip) == SN_IP4_TEXT && !ip.bits && !ip.addr);
    }
    CHECK(err(NULL) == SN_IP4_TEXT);
    sn_ip4_format(&(sn_ip4_t){0}, t);
    CHECK(!t[0]);
}

static void test_check(void)
{
    CHECK(err("192.168.1.0/24 192.168.1.1") == SN_IP4_ADDR);            /* the network itself */
    CHECK(err("192.168.1.255/24 192.168.1.1") == SN_IP4_ADDR);          /* everybody in it */
    CHECK(err("127.0.0.2/8 127.0.0.1") == SN_IP4_ADDR && err("224.0.0.5/24 224.0.0.1") == SN_IP4_ADDR);
    CHECK(err("0.0.0.5/24 0.0.0.1") == SN_IP4_ADDR);
    CHECK(err("192.168.1.50/24 192.168.2.1") == SN_IP4_GATEWAY);        /* another network */
    CHECK(err("192.168.1.50/24 192.168.1.50") == SN_IP4_GATEWAY);       /* itself */
    CHECK(err("192.168.1.50/24 192.168.1.255") == SN_IP4_GATEWAY && err("192.168.1.50/24 0.0.0.0") == SN_IP4_GATEWAY);
    CHECK(err("192.168.1.50/31 192.168.1.51") == SN_IP4_MASK && err("192.168.1.50/7 192.168.1.1") == SN_IP4_MASK);
    CHECK(err("192.168.1.50/0 192.168.1.1") == SN_IP4_MASK && err("192.168.1.50/ 192.168.1.1") == SN_IP4_MASK);
    CHECK(err("192.168.1.50/255.0.255.0 192.168.1.1") == SN_IP4_MASK);
    CHECK(err("192.168.1.50/24 192.168.1.1 0.0.0.0 1.1.1.1") == SN_IP4_DNS && err("192.168.1.50/24 192.168.1.1 255.1.1.1") == SN_IP4_DNS);
    CHECK(sn_ip4_mask("255.255.255.0") == 24 && sn_ip4_mask("/24") == 24 && sn_ip4_mask("30") == 30 && sn_ip4_mask("255.255.255.255") == 32);
    CHECK(!sn_ip4_mask("255.255.255.1") && !sn_ip4_mask("0.0.0.0") && !sn_ip4_mask("33") && !sn_ip4_mask("x") && !sn_ip4_mask(NULL));
    for (int e = SN_IP4_TEXT; e <= SN_IP4_DNS; e++) {
        CHECK(sn_ip4_why((sn_ip4_err_t)e)[0]);
    }
}

/* Whatever it takes, it writes in a form that it takes again. */
static void test_fuzz(void)
{
    static const char set[] = "0123456789./ 255";
    int ok = 0;
    srand(1);
    for (int i = 0; i < 200000; i++) {
        char t[80] = "192.168.1.50/24 192.168.1.1 1.1.1.1", u[SN_IP4_TEXT_LEN], w[SN_IP4_TEXT_LEN];
        for (int k = rand() % 4; k >= 0; k--) {
            t[rand() % 36] = set[rand() % (sizeof(set) - 1)];
        }
        sn_ip4_t a, b;
        if (sn_ip4_parse(t, &a) == SN_IP4_OK) {
            ok++;
            CHECK(sn_ip4_parse(sn_ip4_format(&a, u), &b) == SN_IP4_OK && !strcmp(u, sn_ip4_format(&b, w)) && sn_ip4_check(&a) == SN_IP4_OK);
        }
    }
    CHECK(ok > 1000);
}

/* Steps of 5 s; the gateway answers from gw_at, a DHCP server dhcp_ms after the switch (-1: never). What happened, as letters. */
static const char *run(int gw_at, int dhcp_ms, int keep_at, int *auto_at)
{
    static char log[64];
    sn_addr_watch_t w;
    int n = 0, switched = -1;
    sn_addr_start(&w, 1000, false);
    *auto_at = -1;
    for (int t = 0; t <= 300000; t += 5000) {
        if (keep_at >= 0 && t >= keep_at && (w.phase == SN_ADDR_NO_GATEWAY)) {
            w.keep = true;
        }
        bool lease = switched >= 0 && dhcp_ms >= 0 && t - switched >= dhcp_ms;
        switch (sn_addr_step(&w, 1000 + t, gw_at >= 0 && t >= gw_at, lease)) {
        case SN_ADDR_NOTICE: log[n++] = 'n'; break;
        case SN_ADDR_GO_AUTO: log[n++] = 'a'; switched = *auto_at = t; break;
        case SN_ADDR_GO_FIXED: log[n++] = 'f'; break;
        default: break;
        }
    }
    log[n++] = w.phase == SN_ADDR_GOOD ? 'G' : w.phase == SN_ADDR_AUTO ? 'A' : w.phase == SN_ADDR_ALONE ? 'L' : '?';
    log[n] = 0;
    return log;
}

static void test_watch(void)
{
    int at;
    CHECK(!strcmp(run(0, -1, -1, &at), "G"));
    CHECK(!strcmp(run(10000, -1, -1, &at), "G"));           /* slow, but no word about it */
    CHECK(!strcmp(run(30000, -1, -1, &at), "nG"));          /* said so, and then it came */
    CHECK(!strcmp(run(-1, 5000, -1, &at), "naA") && at == 60000);
    CHECK(!strcmp(run(-1, -1, -1, &at), "nafL") && at == 60000);
    CHECK(!strcmp(run(-1, -1, 20000, &at), "nL"));          /* a person said to keep it */
    CHECK(!strcmp(run(100000, -1, -1, &at), "nafG"));       /* the router is back, long after both failed */
    sn_addr_watch_t k;                                      /* kept from before: no notice, no DHCP */
    sn_addr_start(&k, 0, true);
    for (int t = 0; t < 300000; t += 5000) {
        CHECK(sn_addr_step(&k, t, false, false) == SN_ADDR_NONE);
    }
    CHECK(k.phase == SN_ADDR_ALONE && sn_addr_step(&k, 300000, true, false) == SN_ADDR_NONE && k.phase == SN_ADDR_GOOD);
    /* A longer text is refused, never cut: 192.168.1.253 must not become .25. */
    char l[140];
    sn_ip4_t a;
    snprintf(l, sizeof(l), "192.168.1.50/24 192.168.1.1 %*s", SN_IP4_IN_LEN - 28 - 1, "192.168.1.253");
    CHECK(strlen(l) == SN_IP4_IN_LEN - 1 && sn_ip4_parse(l, &a) == SN_IP4_OK && a.dns[0] == 0xC0A801FD);
    snprintf(l, sizeof(l), "192.168.1.50/24 192.168.1.1 %*s", SN_IP4_IN_LEN - 28, "192.168.1.253");
    CHECK(sn_ip4_parse(l, &a) == SN_IP4_TEXT && !a.bits);
    sn_addr_watch_t off = {0};
    CHECK(sn_addr_step(&off, 999999, false, false) == SN_ADDR_NONE);
}

int main(void)
{
    test_text();
    test_check();
    test_fuzz();
    test_watch();
    return DONE();
}
