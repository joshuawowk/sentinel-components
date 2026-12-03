#include <string.h>
#include "sn_handoff.h"
#include "t.h"

static uint8_t b[SN_HANDOFF_SIZE];

static void test_request(void)
{
    sn_handoff_t h;
    int n = sn_handoff_request("sentinel-kvm", "10.0.0.5", b, sizeof(b));
    CHECK(n > (int)SN_SHARED_HDR);
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_REQUEST);
    CHECK(h.kind == SN_HANDOFF_REQUEST && !strcmp(h.app, "sentinel-kvm") && !strcmp(h.arg, "10.0.0.5"));
    CHECK(h.from[0] == 0);
    CHECK(sn_handoff_parse(b, sizeof(b), NULL) == SN_HANDOFF_REQUEST);   /* trailing bytes are fine */

    /* No argument: NULL and "" both leave the key out. */
    n = sn_handoff_request("Serial console", NULL, b, sizeof(b));
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_REQUEST && !strcmp(h.app, "Serial console") && !h.arg[0]);
    int m = sn_handoff_request("Serial console", "", b, sizeof(b));
    CHECK(m == n);
    char v[8];
    CHECK(!sn_shared_get(b, (size_t)m, "arg", v, sizeof(v)));

    /* An argument with spaces, quotes, '=' and UTF-8 survives as it is. */
    const char *odd = "open \"a b\" k=v \xC3\xA9";
    n = sn_handoff_request("x", odd, b, sizeof(b));
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_REQUEST && !strcmp(h.arg, odd));
}

static void test_delivery(void)
{
    sn_handoff_t h;
    int n = sn_handoff_delivery("sentinel-kvm", "sentinel-dashboard", "10.0.0.5", b, sizeof(b));
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_DELIVERY);
    CHECK(!strcmp(h.app, "sentinel-kvm") && !strcmp(h.from, "sentinel-dashboard") && !strcmp(h.arg, "10.0.0.5"));
    n = sn_handoff_delivery("sentinel-kvm", NULL, "", b, sizeof(b));
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_DELIVERY && !h.from[0] && !h.arg[0]);
}

static void test_refuses(void)
{
    char longval[SN_SHARED_VAL_MAX + 2];
    memset(longval, 'x', sizeof(longval) - 1);
    longval[sizeof(longval) - 1] = 0;
    CHECK(sn_handoff_request(NULL, "a", b, sizeof(b)) == -1);
    CHECK(sn_handoff_request("", "a", b, sizeof(b)) == -1);
    CHECK(sn_handoff_request("a", longval, b, sizeof(b)) == -1);
    CHECK(sn_handoff_request(longval, NULL, b, sizeof(b)) == -1);
    CHECK(sn_handoff_delivery("", "a", "b", b, sizeof(b)) == -1);
    CHECK(sn_handoff_delivery("a", longval, NULL, b, sizeof(b)) == -1);
    CHECK(sn_handoff_request("a", "b", b, SN_SHARED_HDR + 4) == -1);   /* does not fit */
    longval[SN_SHARED_VAL_MAX] = 0;                                      /* exactly the maximum */
    int n = sn_handoff_request(longval, longval, b, sizeof(b));
    sn_handoff_t h;
    CHECK(n > 0 && sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_REQUEST && strlen(h.app) == SN_SHARED_VAL_MAX &&
          strlen(h.arg) == SN_SHARED_VAL_MAX);
}

static void test_parse_none(void)
{
    sn_handoff_t h;
    memset(b, 0xFF, sizeof(b));
    CHECK(sn_handoff_blank(b, SN_SHARED_HDR));
    CHECK(sn_handoff_parse(b, sizeof(b), &h) == SN_HANDOFF_NONE && h.kind == SN_HANDOFF_NONE && !h.app[0]);
    CHECK(sn_handoff_parse(NULL, 10, &h) == SN_HANDOFF_NONE);

    /* Valid blocks that are neither message, or both. */
    sn_shared_kv_t both[] = {{"to", "a"}, {"for", "b"}};
    int n = sn_shared_encode(both, 2, b, sizeof(b));
    CHECK(!sn_handoff_blank(b, SN_SHARED_HDR));
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_NONE);
    sn_shared_kv_t neither[] = {{"arg", "x"}};
    n = sn_shared_encode(neither, 1, b, sizeof(b));
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_NONE);
    sn_shared_kv_t empty_to[] = {{"to", ""}, {"arg", "x"}};
    n = sn_shared_encode(empty_to, 2, b, sizeof(b));
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_NONE);

    /* A damaged block (one body byte flipped) is nothing. */
    n = sn_handoff_request("sentinel-kvm", "10.0.0.5", b, sizeof(b));
    b[SN_SHARED_HDR + 1] ^= 1;
    CHECK(sn_handoff_parse(b, (size_t)n, &h) == SN_HANDOFF_NONE);

    /* Partly programmed flash is not blank. */
    memset(b, 0xFF, sizeof(b));
    b[3] = 0xFE;
    CHECK(!sn_handoff_blank(b, SN_SHARED_HDR));
    CHECK(!sn_handoff_blank(NULL, 4));
}

static void test_layout(void)
{
    /* The mailbox sits after the shared settings and before the boot log at 0xD000. */
    CHECK(SN_HANDOFF_OFFSET >= SN_SHARED_OFFSET + SN_SHARED_SIZE);
    CHECK(SN_HANDOFF_OFFSET + SN_HANDOFF_SIZE <= 0xD000u);
    CHECK(SN_HANDOFF_SIZE == SN_SHARED_SIZE);
    CHECK(strlen(SN_HANDOFF_LABEL) < 16);
    CHECK(SN_HANDOFF_SUBTYPE != SN_SHARED_SUBTYPE);
}

int main(void)
{
    test_request();
    test_delivery();
    test_refuses();
    test_parse_none();
    test_layout();
    return DONE();
}
