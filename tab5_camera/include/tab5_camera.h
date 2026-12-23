/*
 * The Tab5's built-in camera: a SmartSens SC202CS (sold as SC2356) on MIPI-CSI, two lanes, RAW8
 * at 1280 x 720 and 30 fps, turned into RGB565 or YUV by the P4's ISP. Espressif's esp_video
 * (V4L2) drives it, with its image-processing algorithms (auto exposure, white balance) running
 * on the ISP statistics.
 *
 * camera_open() resets the sensor (it has its own clock), waits until it answers on the system
 * I2C bus (SCCB address 0x36, up to 1 s) and starts streaming. A capture task takes frames from
 * the driver; camera_get() hands out the newest one, which stays the caller's until
 * camera_put(). While the caller holds frames the driver drops new ones rather than wait.
 *
 * An app that uses it sets in sdkconfig.defaults (see the components README, "Camera"):
 *   CONFIG_CAMERA_SC202CS=y, CONFIG_CAMERA_SC202CS_AUTO_DETECT_MIPI_INTERFACE_SENSOR=y,
 *   CONFIG_CAMERA_SC202CS_MIPI_RAW8_1280X720_30FPS=y, CONFIG_ESP_VIDEO_ENABLE_MIPI_CSI_VIDEO_DEVICE=y,
 *   CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER=y.
 *
 * Do not write settings (cfg_set_*, NVS, any flash write) while frames are being captured or
 * JPEG-encoded: the flash cache is off during the write, and an overlap with camera or JPEG DMA
 * through PSRAM has caused a silent whole-chip watchdog reset (reset reason 7; issue #83). Batch
 * the writes for when capture is idle. On the way out (sapp_return_to_launcher(), sapp_restart(),
 * sapp_handoff()) sapp_core stops the camera first, so an exit function may write settings.
 *
 * Needs board_init() first. The frames are in PSRAM, DMA capable, cache-line aligned.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CAMERA_RGB565 = 0,      /* 2 bytes per pixel, little endian (what the Tab5's panel takes) */
    CAMERA_UYVY,            /* 4:2:2 packed U Y0 V Y1 (the ISP's own YUV): luma at odd bytes */
    CAMERA_RGB888,          /* 3 bytes per pixel, R G B */
} camera_pixfmt_t;

typedef struct {
    uint8_t *data;
    size_t len;             /* bytes in this frame */
    int width, height;
    int stride;             /* bytes per row */
    camera_pixfmt_t fmt;
    uint32_t seq;           /* frame number since camera_open() */
    int64_t time_us;        /* esp_timer time it was taken from the driver */
    int index;              /* private: the driver buffer */
} camera_frame_t;

/* Start streaming. The size is the sensor's (1280 x 720); only the pixel format is chosen. */
esp_err_t camera_open(camera_pixfmt_t fmt);
bool camera_is_open(void);
/* The newest frame not yet handed out, waiting up to timeout_ms. False on timeout or when closed. */
bool camera_get(camera_frame_t *f, uint32_t timeout_ms);
/* Give a frame from camera_get() back to the driver. */
void camera_put(camera_frame_t *f);
/* Stop streaming; frames still held are taken back. */
void camera_close(void);
/*
 * The app is leaving: stop streaming for good, waiting up to 1.5 s. The frames stay where they are, so
 * a task may still be reading one. From here on camera_is_open() is false and camera_open() fails with
 * ESP_ERR_INVALID_STATE. A sensor that does not answer does not keep the stream going. sapp_core calls it before
 * the exit functions. An app that writes settings (or any flash) on its way out before it calls sapp_core calls it
 * first itself, once it is certain to leave: after the PIN was accepted, not before. Any task may. Since v0.32.0.
 */
void camera_exit_stop(void);

typedef struct {
    bool open;
    int width, height;
    camera_pixfmt_t fmt;
    uint32_t frames;        /* taken from the driver since camera_open() */
    uint32_t skipped;       /* taken but replaced by a newer one before anybody asked */
    float fps;              /* over the last second or so */
    char sensor[16];        /* "SC202CS", or "" before a successful open */
} camera_status_t;
void camera_status(camera_status_t *st);

/* Grey (luma) picture of a frame into `out` (w x h bytes), scaled down by `div` (1, 2 or 4).
 * For barcode reading and motion detection. Returns false for an unknown format. */
bool camera_to_grey(const camera_frame_t *f, int div, uint8_t *out);

#ifdef __cplusplus
}
#endif
