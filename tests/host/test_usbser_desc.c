/*
 * Which USB devices sapp_usbserial takes for serial ports (usbser_desc.c), and which of them sapp_radio takes for a C5
 * (radio_share.c). The descriptors are configuration descriptors as the devices send them; the ones marked "read from the
 * device" were, the network adapters' follow the USB CDC 1.2, ECM 1.2 and NCM 1.0 documents.
 */
#include <stdlib.h>
#include <string.h>
#include "radio_share.h"
#include "usbser_desc.h"
#include "t.h"

/* An ESP chip's own USB port, 303a:1001: ACM, its data interface, and JTAG. Read from the device. */
static const uint8_t ESP_USJ[] = {
    0x09, 0x02, 0x62, 0x00, 0x03, 0x01, 0x00, 0xc0, 0xfa, 0x08, 0x0b, 0x00, 0x02, 0x02, 0x02, 0x00, 0x00,
    0x09, 0x04, 0x00, 0x00, 0x01, 0x02, 0x02, 0x00, 0x00, 0x05, 0x24, 0x00, 0x10, 0x01, 0x04, 0x24, 0x02, 0x02,
    0x05, 0x24, 0x06, 0x00, 0x01, 0x05, 0x24, 0x01, 0x03, 0x01, 0x07, 0x05, 0x82, 0x03, 0x40, 0x00, 0x01,
    0x09, 0x04, 0x01, 0x00, 0x02, 0x0a, 0x02, 0x00, 0x00, 0x07, 0x05, 0x01, 0x02, 0x40, 0x00, 0x01,
    0x07, 0x05, 0x81, 0x02, 0x40, 0x00, 0x01, 0x09, 0x04, 0x02, 0x00, 0x02, 0xff, 0xff, 0x01, 0x00,
    0x07, 0x05, 0x02, 0x02, 0x40, 0x00, 0x01, 0x07, 0x05, 0x83, 0x02, 0x40, 0x00, 0x01};
/* WCH's CH343, 1a86:55d3, on the Waveshare C5 kit. Written from the chip's known layout, not read from the device: Linux
 * drives it with its ACM driver, so its first interface is 02/02 with a standard protocol. */
static const uint8_t CH343[] = {
    0x09, 0x02, 0x43, 0x00, 0x02, 0x01, 0x00, 0xa0, 0x32, 0x09, 0x04, 0x00, 0x00, 0x01, 0x02, 0x02, 0x01, 0x00,
    0x05, 0x24, 0x00, 0x10, 0x01, 0x05, 0x24, 0x01, 0x00, 0x01, 0x04, 0x24, 0x02, 0x02, 0x05, 0x24, 0x06, 0x00, 0x01,
    0x07, 0x05, 0x83, 0x03, 0x10, 0x00, 0x01, 0x09, 0x04, 0x01, 0x00, 0x02, 0x0a, 0x00, 0x00, 0x00,
    0x07, 0x05, 0x02, 0x02, 0x40, 0x00, 0x00, 0x07, 0x05, 0x82, 0x02, 0x40, 0x00, 0x00};
/* WCH's CH340, 1a86:7523: one vendor interface, known by its IDs. From the known layout too. */
static const uint8_t CH340[] = {
    0x09, 0x02, 0x27, 0x00, 0x01, 0x01, 0x00, 0x80, 0x31, 0x09, 0x04, 0x00, 0x00, 0x03, 0xff, 0x01, 0x02, 0x00,
    0x07, 0x05, 0x82, 0x02, 0x20, 0x00, 0x00, 0x07, 0x05, 0x02, 0x02, 0x20, 0x00, 0x00, 0x07, 0x05, 0x81, 0x03, 0x08, 0x00, 0x01};
/* A CP2102N, 10c4:ea60: one vendor interface; sapp_usbserial knows it by its IDs. Read from the device. */
static const uint8_t CP2102N[] = {
    0x09, 0x02, 0x20, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32, 0x09, 0x04, 0x00, 0x00, 0x02, 0xff, 0x00, 0x00, 0x00,
    0x07, 0x05, 0x02, 0x02, 0x40, 0x00, 0x00, 0x07, 0x05, 0x82, 0x02, 0x40, 0x00, 0x00};

#define CFG(total, itfs) 0x09, 0x02, (total), 0x00, (itfs), 0x01, 0x00, 0x80, 0x32
#define COMM(n, sub, proto) 0x09, 0x04, (n), 0x00, 0x01, 0x02, (sub), (proto), 0x00
#define NOTIFY(ep) 0x07, 0x05, (ep), 0x03, 0x10, 0x00, 0x09
#define DATA_OFF(n) 0x09, 0x04, (n), 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00
#define DATA_ON(n, alt) 0x09, 0x04, (n), (alt), 0x02, 0x0a, 0x00, 0x00, 0x00
#define BULK(in, out) 0x07, 0x05, (in), 0x02, 0x00, 0x02, 0x00, 0x07, 0x05, (out), 0x02, 0x00, 0x02, 0x00
static const uint8_t ECM[] = {CFG(57, 2), COMM(0, 0x06, 0x00), NOTIFY(0x83), DATA_OFF(1), DATA_ON(1, 1), BULK(0x81, 0x02)};
static const uint8_t NCM[] = {CFG(57, 2), COMM(0, 0x0d, 0x00), NOTIFY(0x83), DATA_OFF(1), DATA_ON(1, 1), BULK(0x81, 0x02)};
static const uint8_t RNDIS[] = {CFG(48, 2), COMM(0, 0x02, 0xff), NOTIFY(0x83), DATA_ON(1, 0), BULK(0x81, 0x02)};
/* An adapter that is still in its vendor's own mode. */
static const uint8_t VENDOR[] = {CFG(32, 1), 0x09, 0x04, 0x00, 0x00, 0x02, 0xff, 0xff, 0x00, 0x00, BULK(0x81, 0x02)};
/* A modem with a network function first and its serial port after it: the port is interface 2. */
static const uint8_t ECM_ACM[] = {CFG(96, 4), COMM(0, 0x06, 0x00), NOTIFY(0x83), DATA_OFF(1), DATA_ON(1, 1), BULK(0x81, 0x02),
                                  COMM(2, 0x02, 0x01), NOTIFY(0x85), DATA_ON(3, 0), BULK(0x84, 0x04)};
#define ACM(d) usbser_acm_interface(d, sizeof(d))

static void test_descriptors(void)
{
    CHECK(sizeof(ESP_USJ) == ESP_USJ[2] && sizeof(CH343) == CH343[2] && sizeof(CP2102N) == CP2102N[2] &&
          sizeof(CH340) == CH340[2]);
    CHECK(sizeof(ECM) == ECM[2] && sizeof(NCM) == NCM[2] && sizeof(RNDIS) == RNDIS[2] && sizeof(VENDOR) == VENDOR[2]);
    CHECK(sizeof(ECM_ACM) == ECM_ACM[2]);
    CHECK(ACM(ESP_USJ) == 0);
    CHECK(ACM(CH343) == 0);
    CHECK(ACM(CP2102N) == -1 && ACM(CH340) == -1);      /* not CDC: known by their IDs */
    CHECK(ACM(ECM) == -1 && ACM(NCM) == -1 && ACM(RNDIS) == -1 && ACM(VENDOR) == -1);
    CHECK(ACM(ECM_ACM) == 2);
}

/* Cut off anywhere, or with a length that leads nowhere: no read past the end, no endless loop. */
static void test_broken(void)
{
    for (size_t n = 0; n <= sizeof(ECM_ACM); n++) {
        uint8_t *d = malloc(n ? n : 1);
        memcpy(d, ECM_ACM, n);
        int r = usbser_acm_interface(d, n);
        CHECK(r == (n >= 57 + 9 ? 2 : -1));
        for (size_t i = 0; i < n; i++) {
            for (int v = 0; v < 256; v += 51) {
                uint8_t was = d[i];
                d[i] = (uint8_t)v;
                (void)usbser_acm_interface(d, n);
                d[i] = was;
            }
        }
        free(d);
    }
}

/* ---- the search for the C5 among the ports */
static int s_tried[8], s_ntried, s_opens;       /* s_opens: the port that opens, -1 none */
static int s_absent = -1;                       /* listed, but no longer there */
static rshare_open_t open_port(int i, void *ctx)
{
    CHECK(ctx == s_tried);
    s_tried[s_ntried++] = i;
    return i == s_absent ? RSHARE_STOP : i == s_opens ? RSHARE_OPENED : RSHARE_NEXT;
}
static int look(uint16_t vid, uint16_t pid, const rshare_usb_id_t *p, int n, int opens)
{
    s_ntried = 0;
    s_opens = opens;
    return rshare_usb_open(vid, pid, p, n, open_port, s_tried);
}

static void test_search(void)
{
    const uint16_t A = RSHARE_USB_ANY;
    /* WCH's Ethernet chips are never a C5; their serial chips are. */
    for (unsigned pid = 0x5394; pid <= 0x5397; pid++) {
        CHECK(!rshare_usb_match(A, A, 0x1a86, (uint16_t)pid));
    }
    CHECK(rshare_usb_match(A, A, 0x1a86, 0x5393) && rshare_usb_match(A, A, 0x1a86, 0x5398));
    CHECK(rshare_usb_match(A, A, 0x1a86, 0x55d3) && rshare_usb_match(A, A, 0x1a86, 0x55d4));
    static const rshare_usb_id_t P[] = {{0x1a86, 0x5397}, {0x1a86, 0x7523}, {0x0403, 0x6001}, {0x1a86, 0x55d3}, {0x303a, 0x1001}};
    /* the first match does not open: the next one is tried in the same round */
    CHECK(look(A, A, P, 5, 3) == 3 && s_ntried == 2 && s_tried[0] == 1 && s_tried[1] == 3);
    CHECK(look(A, A, P, 5, 1) == 1 && s_ntried == 1);           /* and none after one that opened */
    CHECK(look(A, A, P, 5, -1) == -1 && s_ntried == 3);
    CHECK(look(0x303a, 0x1001, P, 5, 4) == 4 && s_ntried == 1);  /* pinned: only that one */
    CHECK(look(A, A, P, 1, 0) == -1 && s_ntried == 0);          /* only an Ethernet adapter */
    CHECK(look(A, A, P, 0, 0) == -1 && s_ntried == 0);
    /* A C5 on its own USB port restarts: its old entry is not there any more. The receiver beside it must not be opened in
     * its place; the next round finds the C5. */
    static const rshare_usb_id_t OLD[] = {{0x303a, 0x1001}, {0x10c4, 0xea60}};
    s_absent = 0;
    CHECK(look(A, A, OLD, 2, 1) == -1 && s_ntried == 1 && s_tried[0] == 0);
    s_absent = -1;
    CHECK(look(A, A, OLD, 2, 0) == 0 && s_ntried == 1);
}

int main(void)
{
    test_descriptors();
    test_broken();
    test_search();
    return DONE();
}
