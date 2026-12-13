/* sapp_radio/radio_share.c: when sapp_net may use the C5 (sapp_radio.h, "Sharing the C5"). */
#include "radio_share.h"
#include "t.h"

#define WIFI (1u << 2)

static void test_app_opens_first(void)
{
    rshare_t s = {0};
    /* The app called radio_init() before net_start(): sapp_net never had the link. */
    CHECK(!rshare_claim(&s));           /* nothing for sapp_net to give up */
    CHECK(!rshare_net_may_use(&s) && !rshare_lost(&s));
    CHECK(!rshare_wifi_ok(&s, true, WIFI));
}

static void test_shared_then_claim(void)
{
    rshare_t s = {.shared = true};
    CHECK(rshare_net_may_use(&s) && !rshare_lost(&s));
    CHECK(rshare_wifi_ok(&s, true, WIFI));
    CHECK(rshare_claim(&s));            /* the first claim ends sapp_net's use: tell it */
    CHECK(!rshare_net_may_use(&s) && rshare_lost(&s));
    CHECK(!rshare_wifi_ok(&s, true, WIFI));
    CHECK(!rshare_claim(&s));           /* a second claim tells nobody again */
    CHECK(rshare_lost(&s));
}

static void test_wifi_caps(void)
{
    rshare_t s = {.shared = true};
    CHECK(!rshare_wifi_ok(&s, false, WIFI));        /* no answer: JanOS, Thread RCP, nothing */
    CHECK(!rshare_wifi_ok(&s, true, 0));            /* the radio service without the Wi-Fi mode */
    CHECK(!rshare_wifi_ok(&s, true, 0x1001u));      /* 802.15.4 + Zigbee, no Wi-Fi */
    CHECK(rshare_wifi_ok(&s, true, WIFI | 0x80u));  /* the mesh image also has Wi-Fi */
}

static void test_usb_match(void)
{
    const uint16_t A = RSHARE_USB_ANY;
    CHECK(rshare_usb_match(A, A, 0x303a, 0x1001));  /* the C5's own USB */
    CHECK(rshare_usb_match(A, A, 0x1a86, 0x55d3));  /* Waveshare kit, CH343 */
    CHECK(rshare_usb_match(A, A, 0x1a86, 0x7523));  /* CH340 */
    CHECK(rshare_usb_match(A, A, 0x10c4, 0xea60));  /* CP2102N */
    CHECK(!rshare_usb_match(A, A, 0x303a, 0x4001)); /* an ESP in TinyUSB mode: not a C5 link */
    CHECK(!rshare_usb_match(A, A, 0x0403, 0x6001)); /* FTDI: a serial adapter, not a C5 board */
    CHECK(!rshare_usb_match(A, A, 0x0bda, 0x8153)); /* USB Ethernet */
    CHECK(rshare_usb_match(0x1a86, 0x55d3, 0x1a86, 0x55d3));
    CHECK(!rshare_usb_match(0x1a86, 0x55d3, 0x1a86, 0x7523));
    CHECK(!rshare_usb_match(0x303a, 0x1001, 0x1a86, 0x55d3));
}

static void test_same_link(void)
{
    const uint16_t A = RSHARE_USB_ANY;
    /* sapp_net opened USB and found the kit's CH343; the app asks for USB 1a86:55d3: keep it. */
    CHECK(rshare_same_link(1, 0x1a86, 0x55d3, 0, 1, 0x1a86, 0x55d3, 0));
    CHECK(rshare_same_link(1, A, A, 0, 1, 0x1a86, 0x55d3, 0));
    /* the app's default USB (0:0 means 303a:1001) against the C5's own port */
    CHECK(rshare_same_link(1, 0, 0, 0, 1, 0x303a, 0x1001, 0));
    CHECK(!rshare_same_link(1, 0, 0, 0, 1, 0x1a86, 0x55d3, 0));
    /* the app wants the UART wiring: another link */
    CHECK(!rshare_same_link(0, 0, 0, 2, 1, 0x1a86, 0x55d3, 0));
    CHECK(rshare_same_link(0, 0, 0, 2, 0, 0, 0, 2));
    CHECK(!rshare_same_link(0, 0, 0, 1, 0, 0, 0, 2));
}

int main(void)
{
    test_app_opens_first();
    test_shared_then_claim();
    test_wifi_caps();
    test_usb_match();
    test_same_link();
    return DONE();
}
