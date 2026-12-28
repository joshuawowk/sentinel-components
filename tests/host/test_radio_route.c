/* sapp_radio/radio_route.c: which route to the C5 is in force, where it is looked for and what is
 * said when no C5 answers (sapp_radio.h, "The route"). */
#include <string.h>
#include "radio_route.h"
#include "radio_share.h"
#include "t.h"

#define ANY 0xffff

/* The C5 is at `at` (RADIO_ROUTE_AUTO: nowhere); the places asked are recorded. */
typedef struct {
    radio_route_t at, asked[8];
    int n;
} world_t;

static bool try_place(void *ctx, radio_route_t p)
{
    world_t *w = ctx;
    w->asked[w->n++] = p;
    return p == w->at;
}

static radio_route_t look(const rroute_in_t *in, radio_route_t at, world_t *w, unsigned *tried)
{
    *w = (world_t){.at = at};
    return rroute_search(in, try_place, w, tried);
}

static rroute_in_t fresh(void)
{
    return (rroute_in_t){.setting = RADIO_ROUTE_AUTO, .last = RADIO_ROUTE_AUTO, .usb = true, .mbus = true,
                         .grove_in_auto = true, .want_vid = ANY, .want_pid = ANY};
}

static void test_answers(void)
{
    rroute_in_t in = fresh();
    world_t w;
    unsigned tried;
    CHECK(look(&in, RADIO_ROUTE_USB, &w, &tried) == RADIO_ROUTE_USB && w.n == 1);
    CHECK(look(&in, RADIO_ROUTE_MBUS, &w, &tried) == RADIO_ROUTE_MBUS && w.n == 2 && w.asked[0] == RADIO_ROUTE_USB);
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.n == 3 && w.asked[1] == RADIO_ROUTE_MBUS);
    /* nowhere */
    CHECK(look(&in, RADIO_ROUTE_AUTO, &w, &tried) == RADIO_ROUTE_AUTO && w.n == 3);
    CHECK(tried == (RROUTE_BIT(RADIO_ROUTE_USB) | RROUTE_BIT(RADIO_ROUTE_MBUS) | RROUTE_BIT(RADIO_ROUTE_GROVE)));
}

static void test_grove_not_allowed(void)
{
    rroute_in_t in = fresh();
    in.grove_in_auto = false;
    world_t w;
    unsigned tried;
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_AUTO && w.n == 2);
    CHECK(!(tried & RROUTE_BIT(RADIO_ROUTE_GROVE)));
    in.last = RADIO_ROUTE_GROVE;    /* a stored Grove does not bring it back into Auto */
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_AUTO && w.n == 2);
    in.setting = RADIO_ROUTE_GROVE; /* but the user may choose it */
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.n == 1);
}

static void test_user_choice(void)
{
    static const radio_route_t chosen[] = {RADIO_ROUTE_USB, RADIO_ROUTE_MBUS, RADIO_ROUTE_GROVE};
    for (int i = 0; i < 3; i++) {
        rroute_in_t in = fresh();
        in.setting = chosen[i];
        in.last = RADIO_ROUTE_USB;          /* neither of these moves a chosen route */
        in.flashed_vid = 0x303a;
        in.flashed_pid = 0x1001;
        world_t w;
        unsigned tried;
        radio_route_t other = chosen[i] == RADIO_ROUTE_USB ? RADIO_ROUTE_MBUS : RADIO_ROUTE_USB;
        CHECK(look(&in, other, &w, &tried) == RADIO_ROUTE_AUTO);
        CHECK(w.n == 1 && w.asked[0] == chosen[i] && tried == RROUTE_BIT(chosen[i]));
    }
    bool store = true;
    CHECK(rroute_setting("mbus", NULL, RADIO_ROUTE_USB, &store) == RADIO_ROUTE_MBUS && !store);
    CHECK(rroute_setting("auto", NULL, RADIO_ROUTE_USB, &store) == RADIO_ROUTE_AUTO && !store);  /* Auto chosen later */
    CHECK(rroute_setting("junk", NULL, RADIO_ROUTE_USB, &store) == RADIO_ROUTE_AUTO && !store);
    CHECK(rroute_setting(NULL, "usb", RADIO_ROUTE_NONE, &store) == RADIO_ROUTE_USB && !store);   /* the launcher's */
    CHECK(rroute_setting("grove", "usb", RADIO_ROUTE_NONE, &store) == RADIO_ROUTE_GROVE);
}

static void test_upgrade(void)
{
    bool store = false;
    /* nothing saved before: Auto, and nothing written */
    CHECK(rroute_setting(NULL, NULL, RADIO_ROUTE_NONE, &store) == RADIO_ROUTE_AUTO && !store);
    /* a choice under the app's own earlier setting: carried over, ahead of the launcher's */
    static const radio_route_t old[] = {RADIO_ROUTE_USB, RADIO_ROUTE_MBUS, RADIO_ROUTE_GROVE};
    for (int i = 0; i < 3; i++) {
        CHECK(rroute_setting(NULL, "auto", old[i], &store) == old[i] && store);
        /* once: with the new setting there, the old one is not read again */
        CHECK(rroute_setting(radio_route_key(old[i]), NULL, old[i], &store) == old[i] && !store);
    }
    CHECK(rroute_setting(NULL, NULL, 99, &store) == RADIO_ROUTE_AUTO && !store);
}

static void test_last(void)
{
    rroute_in_t in = fresh();
    world_t w;
    unsigned tried;
    in.last = RADIO_ROUTE_MBUS;
    CHECK(look(&in, RADIO_ROUTE_MBUS, &w, &tried) == RADIO_ROUTE_MBUS && w.n == 1);
    /* it no longer answers there: the others follow, each once */
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.n == 3);
    CHECK(w.asked[0] == RADIO_ROUTE_MBUS && w.asked[1] == RADIO_ROUTE_USB && w.asked[2] == RADIO_ROUTE_GROVE);
    CHECK(look(&in, RADIO_ROUTE_USB, &w, &tried) == RADIO_ROUTE_USB && w.n == 2);
    in.last = RADIO_ROUTE_GROVE;
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.n == 1);
    /* the launcher found it on USB-A: that goes first */
    in.flashed_vid = 0x1a86;
    in.flashed_pid = 0x55d3;
    CHECK(look(&in, RADIO_ROUTE_USB, &w, &tried) == RADIO_ROUTE_USB && w.n == 1);
    CHECK(look(&in, RADIO_ROUTE_GROVE, &w, &tried) == RADIO_ROUTE_GROVE && w.asked[1] == RADIO_ROUTE_GROVE);
}

static void test_no_usb_no_mbus(void)
{
    rroute_in_t in = fresh();
    in.usb = false;
    in.last = RADIO_ROUTE_USB;
    radio_route_t p[RROUTE_PLACES];
    CHECK(rroute_places(&in, p) == 2 && p[0] == RADIO_ROUTE_MBUS && p[1] == RADIO_ROUTE_GROVE);
    in.mbus = false;
    in.grove_in_auto = false;
    CHECK(rroute_places(&in, p) == 0);
    in.setting = RADIO_ROUTE_MBUS;
    CHECK(rroute_places(&in, p) == 0);
}

static void test_usb_wait(void)
{
    rroute_in_t in = fresh();
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);
    in.last = RADIO_ROUTE_USB;
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);
    in.last = RADIO_ROUTE_MBUS;
    CHECK(rroute_usb_wait_ms(&in) == 0);
    in.last = RADIO_ROUTE_GROVE;
    CHECK(rroute_usb_wait_ms(&in) == 0);
    in.flashed_vid = 0x303a;
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);
    in.flashed_vid = 0;
    in.setting = RADIO_ROUTE_USB;
    CHECK(rroute_usb_wait_ms(&in) == RROUTE_USB_WAIT_MS);
}

static void test_adapters(void)
{
    static const rroute_adapter_t list[] = {
        {1, 0x0403, 0x6001},        /* FTDI: no C5 board */
        {2, 0x303a, 0x1001},
        {3, 0x1a86, 0x55d3},
        {4, 0x10c4, 0xea60},
    };
    rroute_adapter_t out[4];
    rroute_in_t in = fresh();
    CHECK(rroute_adapters(&in, list, 4, out) == 3 && out[0].addr == 2 && out[1].addr == 3 && out[2].addr == 4);
    in.flashed_vid = 0x10c4;
    in.flashed_pid = 0xea60;
    CHECK(rroute_adapters(&in, list, 4, out) == 3 && out[0].addr == 4 && out[1].addr == 2 && out[2].addr == 3);
    in.want_vid = 0x1a86;           /* the app's usb_id setting */
    in.want_pid = 0x55d3;
    CHECK(rroute_adapters(&in, list, 4, out) == 1 && out[0].addr == 3);
    CHECK(rroute_adapters(&in, list, 0, out) == 0);
}

static void test_text(void)
{
    uint16_t vid = 7, pid = 7;
    CHECK(rroute_usb_id("303a:1001", &vid, &pid) && vid == 0x303a && pid == 0x1001);
    vid = pid = 7;
    CHECK(!rroute_usb_id("", &vid, &pid) && !rroute_usb_id("303a", &vid, &pid) && !rroute_usb_id("303a:", &vid, &pid));
    CHECK(!rroute_usb_id("303a:1001x", &vid, &pid) && !rroute_usb_id("0:0", &vid, &pid) &&
          !rroute_usb_id("10000:1", &vid, &pid) && !rroute_usb_id(NULL, &vid, &pid));
    CHECK(vid == 7 && pid == 7);
    char t[RADIO_ABSENT_TEXT];
    const unsigned u = RROUTE_BIT(RADIO_ROUTE_USB), m = RROUTE_BIT(RADIO_ROUTE_MBUS), g = RROUTE_BIT(RADIO_ROUTE_GROVE);
    rroute_absent_text(0, t, sizeof(t));
    CHECK(!strcmp(t, "Looking for the C5"));
    rroute_absent_text(m, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on the M-Bus pins"));
    rroute_absent_text(u, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on USB-A"));
    rroute_absent_text(g, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on the Grove port"));
    rroute_absent_text(u | m, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on USB-A or the M-Bus pins"));
    rroute_absent_text(u | m | g, t, sizeof(t));
    CHECK(!strcmp(t, "No C5 on USB-A, the M-Bus pins or the Grove port"));
    radio_route_t r = RADIO_ROUTE_AUTO;
    CHECK(radio_route_parse("grove", &r) && r == RADIO_ROUTE_GROVE && !radio_route_parse("Grove", &r));
    CHECK(!strcmp(radio_route_key(RADIO_ROUTE_MBUS), "mbus") && !strcmp(radio_route_name(RADIO_ROUTE_USB), "USB-A"));
}

int main(void)
{
    test_answers();
    test_grove_not_allowed();
    test_user_choice();
    test_upgrade();
    test_last();
    test_no_usb_no_mbus();
    test_usb_wait();
    test_adapters();
    test_text();
    return DONE();
}
