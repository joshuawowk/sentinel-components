/* Reset sequences, see resetseq.h. */
#include "resetseq.h"

/* esptool ClassicReset: EN low, then EN high with IO0 low (the chip samples IO0 as EN rises), then IO0 released. */
static const rs_step_t CLASSIC_ENTER[] = {{0, 1, 100}, {1, 0, 50}, {0, 0, 0}};
/* esptool USBJTAGSerialReset: idle, IO0 low, then EN low (the reset), then everything released. */
static const rs_step_t JTAG_ENTER[] = {{0, 0, 100}, {1, 0, 100}, {0, 1, 100}, {0, 0, 0}};
/* esptool HardReset: pulse EN with IO0 high; the USB variant holds longer and waits for the port to come back. */
static const rs_step_t CLASSIC_RESET[] = {{0, 1, 100}, {0, 0, 0}};
static const rs_step_t JTAG_RESET[] = {{0, 1, 200}, {0, 0, 200}};

const rs_step_t *rs_table(rs_kind_t kind, rs_purpose_t purpose, int *n)
{
    const rs_step_t *t = NULL;
    int count = 0;
    if (kind == RS_CLASSIC) {
        t = purpose == RS_ENTER_BOOTLOADER ? CLASSIC_ENTER : CLASSIC_RESET;
        count = purpose == RS_ENTER_BOOTLOADER ? (int)(sizeof(CLASSIC_ENTER) / sizeof(CLASSIC_ENTER[0]))
                                               : (int)(sizeof(CLASSIC_RESET) / sizeof(CLASSIC_RESET[0]));
    } else if (kind == RS_USB_JTAG) {
        t = purpose == RS_ENTER_BOOTLOADER ? JTAG_ENTER : JTAG_RESET;
        count = purpose == RS_ENTER_BOOTLOADER ? (int)(sizeof(JTAG_ENTER) / sizeof(JTAG_ENTER[0]))
                                               : (int)(sizeof(JTAG_RESET) / sizeof(JTAG_RESET[0]));
    }
    *n = count;
    return t;
}

rs_kind_t rs_pick(uint16_t vid, uint16_t pid, int mode_setting)
{
    if (mode_setting == RS_MODE_NONE) {
        return RS_NONE;
    }
    if (vid == ESPRESSIF_VID) {
        return pid == ESP_USB_JTAG_PID ? RS_USB_JTAG : RS_NONE;
    }
    return RS_CLASSIC;
}

bool rs_is_native_usb(uint16_t vid)
{
    return vid == ESPRESSIF_VID;
}

const char *rs_kind_name(rs_kind_t kind)
{
    static const char *const names[RS_KIND_COUNT] = {"classic DTR/RTS", "USB-Serial-JTAG", "none (BOOT button)"};
    return (unsigned)kind < RS_KIND_COUNT ? names[kind] : "?";
}

uint32_t rs_total_ms(const rs_step_t *t, int n)
{
    uint32_t sum = 0;
    for (int i = 0; i < n; i++) {
        sum += t[i].wait_ms;
    }
    return sum;
}
