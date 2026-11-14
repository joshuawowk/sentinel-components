/*
 * Toshiba TC358743 HDMI-to-MIPI-CSI-2 bridge, configured over I2C.
 *
 * The bridge receives HDMI (up to 1080p60), presents an EDID to the source, and sends the
 * picture out as CSI-2 (here: 8-bit YUV 4:2:2 "UYVY" over 1-4 lanes). Polling only; the INT
 * pin is not needed.
 *
 * Register sequences follow Toshiba's register-setting guide as also used by the Linux
 * driver; see docs/kvm/hardware.md for wiring and what has (not) been tested.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TC358743_I2C_ADDR 0x0F

typedef struct {
    i2c_master_bus_handle_t bus;
    uint8_t addr;               /* TC358743_I2C_ADDR (0x0F) or 0x1F with ADDR strapped high */
    uint32_t refclk_hz;         /* 26, 27 (most boards) or 42 MHz */
    uint8_t lanes;              /* CSI-2 data lanes used, 1-4 */
    uint32_t lane_mbps;         /* 594 or 972 (the timing tables known to work) */
} tc358743_config_t;

typedef struct tc358743 *tc358743_handle_t;

typedef struct {
    bool ddc5v;                 /* the source drives +5 V on the HDMI cable */
    bool tmds;                  /* TMDS clock present */
    bool pll_lock;
    bool sync;                  /* the picture is locked */
    bool hdmi;                  /* HDMI (true) or DVI (false) signalling */
    bool interlaced;
    uint16_t width, height;     /* active picture */
    uint16_t frame_w, frame_h;  /* total, with blanking */
    uint8_t fps;
} tc358743_signal_t;

/* Find the chip (reads CHIPID); NULL handle and an error if it does not answer. */
esp_err_t tc358743_probe(const tc358743_config_t *cfg, tc358743_handle_t *out);
/* Full set-up: resets, reference clock, HDMI PHY, EDID (tc358743_build_edid), YUV 4:2:2
 * output, CSI-2 PLL and timing. Hot-plug is raised when the source is connected. */
esp_err_t tc358743_init(tc358743_handle_t h);
/* Read the input signal; call periodically (also raises/lowers hot-plug with +5 V). */
esp_err_t tc358743_poll(tc358743_handle_t h, tc358743_signal_t *out);
/* Start (true) or stop the CSI-2 output. */
esp_err_t tc358743_stream(tc358743_handle_t h, bool on);
/* Raw register access for debugging: width 1, 2 or 4 bytes. */
esp_err_t tc358743_read(tc358743_handle_t h, uint16_t reg, int width, uint32_t *val);
esp_err_t tc358743_write(tc358743_handle_t h, uint16_t reg, int width, uint32_t val);

#ifdef __cplusplus
}
#endif
