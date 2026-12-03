/*
 * The reset tables against the circuit they drive. RTS pulls EN low (reset) and DTR pulls IO0 low
 * (boot select) through the usual two transistors; with both asserted neither is pulled (the
 * transistors cancel each other). The chip samples IO0 as EN rises, so entering the bootloader
 * needs: EN low, then EN released while IO0 is low, then IO0 released.
 */
#include <string.h>
#include "resetseq.h"
#include "t.h"

/* Levels a state gives the chip: EN low? IO0 low? */
static int en_low(const rs_step_t *s)
{
    return s->rts && !s->dtr;
}
static int io0_low(const rs_step_t *s)
{
    return s->dtr && !s->rts;
}

static void check_enter_classic(void)
{
    int n;
    const rs_step_t *t = rs_table(RS_CLASSIC, RS_ENTER_BOOTLOADER, &n);
    CHECK(t != NULL && n >= 3);
    /* the last state leaves both lines released, or the chip would be held in reset or in boot mode */
    CHECK(t[n - 1].dtr == 0 && t[n - 1].rts == 0);
    CHECK(t[n - 1].wait_ms == 0);
    /* find the step where EN rises: the one before has EN low */
    int rise = -1;
    for (int i = 1; i < n; i++) {
        if (en_low(&t[i - 1]) && !en_low(&t[i])) {
            rise = i;
        }
    }
    CHECK(rise > 0);
    if (rise > 0) {
        CHECK(io0_low(&t[rise]));                   /* IO0 low when EN goes high: the chip boots into download mode */
        CHECK(t[rise - 1].wait_ms >= 100);          /* EN held low long enough for the chip to reset */
        CHECK(t[rise].wait_ms >= 50);               /* IO0 held low after EN rises, while the ROM samples it */
        CHECK(rise < n - 1);                        /* and released afterwards */
    }
}

/*
 * The USB-Serial-JTAG peripheral decodes the two lines itself instead of passing them to
 * transistors: it takes "DTR set, RTS clear" as the boot select and resets the chip on the
 * change to "RTS set, DTR clear". So the boot-select state must come immediately before the reset
 * state, and both must be held.
 */
static void check_enter_jtag(void)
{
    int n;
    const rs_step_t *t = rs_table(RS_USB_JTAG, RS_ENTER_BOOTLOADER, &n);
    CHECK(t != NULL && n >= 3);
    CHECK(t[n - 1].dtr == 0 && t[n - 1].rts == 0 && t[n - 1].wait_ms == 0);
    int sel = -1;
    for (int i = 0; i + 1 < n; i++) {
        if (t[i].dtr == 1 && t[i].rts == 0 && t[i + 1].dtr == 0 && t[i + 1].rts == 1) {
            sel = i;
        }
    }
    CHECK(sel >= 0);
    if (sel >= 0) {
        CHECK(t[sel].wait_ms >= 100 && t[sel + 1].wait_ms >= 100);
        CHECK(sel + 2 < n);                         /* released afterwards */
    }
}

int main(void)
{
    int n;
    const rs_step_t *t;

    check_enter_classic();
    check_enter_jtag();

    /* exact classic sequence of esptool */
    t = rs_table(RS_CLASSIC, RS_ENTER_BOOTLOADER, &n);
    CHECK(n == 3);
    CHECK(t[0].dtr == 0 && t[0].rts == 1 && t[0].wait_ms == 100);
    CHECK(t[1].dtr == 1 && t[1].rts == 0 && t[1].wait_ms == 50);
    CHECK(t[2].dtr == 0 && t[2].rts == 0);
    CHECK(rs_total_ms(t, n) == 150);

    /* exact USB-Serial-JTAG sequence of esptool */
    t = rs_table(RS_USB_JTAG, RS_ENTER_BOOTLOADER, &n);
    CHECK(n == 4);
    CHECK(t[0].dtr == 0 && t[0].rts == 0 && t[0].wait_ms == 100);
    CHECK(t[1].dtr == 1 && t[1].rts == 0 && t[1].wait_ms == 100);
    CHECK(t[2].dtr == 0 && t[2].rts == 1 && t[2].wait_ms == 100);
    CHECK(t[3].dtr == 0 && t[3].rts == 0);
    CHECK(rs_total_ms(t, n) == 300);

    /* hard reset: IO0 stays released, EN pulsed once and left released */
    for (int k = 0; k < 2; k++) {
        t = rs_table(k == 0 ? RS_CLASSIC : RS_USB_JTAG, RS_HARD_RESET, &n);
        CHECK(n == 2);
        CHECK(t[0].dtr == 0 && t[0].rts == 1 && t[0].wait_ms >= 100);
        CHECK(t[1].dtr == 0 && t[1].rts == 0);
        for (int i = 0; i < n; i++) {
            CHECK(!io0_low(&t[i]));
        }
    }
    t = rs_table(RS_USB_JTAG, RS_HARD_RESET, &n);
    CHECK(t[0].wait_ms == 200 && t[1].wait_ms == 200);      /* the port re-enumerates: wait for it */

    /* no lines: empty tables */
    for (int p = 0; p < RS_PURPOSE_COUNT; p++) {
        t = rs_table(RS_NONE, (rs_purpose_t)p, &n);
        CHECK(n == 0);
    }
    /* every step's wait is sane */
    for (int k = 0; k < RS_KIND_COUNT; k++) {
        for (int p = 0; p < RS_PURPOSE_COUNT; p++) {
            t = rs_table((rs_kind_t)k, (rs_purpose_t)p, &n);
            CHECK(rs_total_ms(t, n) <= 1000);
            for (int i = 0; i < n; i++) {
                CHECK(t[i].dtr <= 1 && t[i].rts <= 1);
            }
        }
    }

    /* which sequence fits which bridge */
    CHECK(rs_pick(0x10C4, 0xEA60, RS_MODE_AUTO) == RS_CLASSIC);     /* CP210x */
    CHECK(rs_pick(0x1A86, 0x7523, RS_MODE_AUTO) == RS_CLASSIC);     /* CH340 */
    CHECK(rs_pick(0x0403, 0x6001, RS_MODE_AUTO) == RS_CLASSIC);     /* FTDI */
    CHECK(rs_pick(0x303A, 0x1001, RS_MODE_AUTO) == RS_USB_JTAG);    /* USB-Serial-JTAG */
    CHECK(rs_pick(0x303A, 0x0002, RS_MODE_AUTO) == RS_NONE);        /* a ROM or application USB port */
    CHECK(rs_pick(0x10C4, 0xEA60, RS_MODE_NONE) == RS_NONE);        /* the setting wins */
    CHECK(rs_pick(0x303A, 0x1001, RS_MODE_NONE) == RS_NONE);
    CHECK(rs_is_native_usb(0x303A) && !rs_is_native_usb(0x10C4));
    CHECK(strlen(rs_kind_name(RS_NONE)) > 0 && !strcmp(rs_kind_name((rs_kind_t)9), "?"));
    DONE("test_resetseq");
}
