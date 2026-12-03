/*
 * How the target is put into its ROM bootloader, and restarted, with the DTR and RTS lines of a
 * USB serial bridge. Data only, so tests/host/test_resetseq.c can check every table against the
 * circuit (RTS drives EN, DTR drives IO0, both active low through the usual two transistors).
 *
 * The sequences are esptool's (reset.py: ClassicReset, USBJTAGSerialReset, HardReset), without
 * its Windows and Unix variants: the lines go out in one USB request here.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t dtr;            /* 1 = line asserted (IO0 pulled low) */
    uint8_t rts;            /* 1 = line asserted (EN pulled low: the target is in reset) */
    uint16_t wait_ms;       /* hold this state for this long before the next step */
} rs_step_t;

typedef enum {
    RS_CLASSIC = 0,         /* a USB-UART bridge (CP210x, CH34x, FTDI) or CDC-ACM bridge wired to EN and IO0 */
    RS_USB_JTAG,            /* the target's own USB-Serial-JTAG (Espressif 303a:1001) */
    RS_NONE,                /* no lines: the person holds BOOT and presses RESET */
    RS_KIND_COUNT
} rs_kind_t;

typedef enum { RS_ENTER_BOOTLOADER = 0, RS_HARD_RESET, RS_PURPOSE_COUNT } rs_purpose_t;

/* Settings value "reset mode": 0 auto, 1 none. */
enum { RS_MODE_AUTO = 0, RS_MODE_NONE = 1 };

#define ESPRESSIF_VID 0x303A
#define ESP_USB_JTAG_PID 0x1001

/* The steps of a sequence; *n is how many (0 for RS_NONE). */
const rs_step_t *rs_table(rs_kind_t kind, rs_purpose_t purpose, int *n);
/* Which kind of sequence fits this bridge. Another Espressif product ID (a target's ROM or
 * application USB port) has no reset lines either, so it is RS_NONE. */
rs_kind_t rs_pick(uint16_t vid, uint16_t pid, int mode_setting);
/* True when the bridge is a chip's own USB port, where changing the baud rate means nothing. */
bool rs_is_native_usb(uint16_t vid);
const char *rs_kind_name(rs_kind_t kind);
/* Total time a sequence takes. */
uint32_t rs_total_ms(const rs_step_t *t, int n);

#ifdef __cplusplus
}
#endif
