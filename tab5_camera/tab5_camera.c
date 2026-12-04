/*
 * Tab5 camera through esp_video. Wiring from M5Stack's Tab5 firmware (M5Tab5-UserDemo, MIT):
 * sensor clock 24 MHz on GPIO36 from the LEDC (M5Stack uses timer 0 / channel 0; tab5_board's
 * backlight is timer 1 / channel 1, so they do not collide), reset on IO expander E1.P6, SCCB
 * on the system I2C bus, the CSI PHY on LDO channel 3 at 2.5 V (also the display's).
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/ledc.h"
#include "linux/videodev2.h"
#include "esp_video_init.h"
#include "esp_video_device.h"
#include "board.h"
#include "tab5_camera.h"

static const char *TAG = "camera";

#define CAM_XCLK_GPIO   36
#define CAM_XCLK_HZ     24000000
#define CAM_LEDC_TIMER  LEDC_TIMER_0
#define CAM_LEDC_CH     LEDC_CHANNEL_0
#define CAM_NBUF        3

static int s_fd = -1;
static uint8_t *s_buf[CAM_NBUF];
static size_t s_buf_len[CAM_NBUF];
static int s_w, s_h, s_stride;
static camera_pixfmt_t s_fmt;
static QueueHandle_t s_ready;           /* driver buffer indexes taken, newest kept */
static TaskHandle_t s_task;
static volatile bool s_run;
static bool s_video_init, s_xclk;
static esp_ldo_channel_handle_t s_ldo;
static uint32_t s_seq, s_frames, s_skipped, s_fps_frames;
static int64_t s_fps_t0;
static float s_fps;
static int64_t s_time[CAM_NBUF];
static uint32_t s_seq_of[CAM_NBUF];
static char s_sensor[16];

static esp_err_t xclk_start(void)
{
    ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_1_BIT,
        .timer_num = CAM_LEDC_TIMER,
        .freq_hz = CAM_XCLK_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&t), TAG, "xclk timer");
    ledc_channel_config_t c = {
        .gpio_num = CAM_XCLK_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = CAM_LEDC_CH,
        .timer_sel = CAM_LEDC_TIMER,
        .duty = 1,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&c), TAG, "xclk channel");
    s_xclk = true;
    return ESP_OK;
}

static void xclk_stop(void)
{
    if (s_xclk) {
        ledc_stop(LEDC_LOW_SPEED_MODE, CAM_LEDC_CH, 0);
        ledc_timer_pause(LEDC_LOW_SPEED_MODE, CAM_LEDC_TIMER);
        s_xclk = false;
    }
}

static uint32_t fourcc_of(camera_pixfmt_t f)
{
    switch (f) {
    case CAMERA_YUYV: return V4L2_PIX_FMT_YUYV;
    case CAMERA_RGB888: return V4L2_PIX_FMT_RGB24;
    default: return V4L2_PIX_FMT_RGB565;
    }
}

static int bpp_of(camera_pixfmt_t f)
{
    return f == CAMERA_RGB888 ? 3 : 2;
}

/* Requeue a buffer index with the driver. */
static void requeue(int index)
{
    struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .index = (uint32_t)index};
    if (ioctl(s_fd, VIDIOC_QBUF, &b) != 0) {
        ESP_LOGW(TAG, "QBUF %d: errno %d", index, errno);
    }
}

static void capture_task(void *arg)
{
    while (s_run) {
        struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
        if (ioctl(s_fd, VIDIOC_DQBUF, &b) != 0) {
            if (s_run) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            continue;
        }
        if (!s_run) {
            requeue((int)b.index);
            break;
        }
        int64_t now = esp_timer_get_time();
        s_time[b.index] = now;
        s_seq_of[b.index] = ++s_seq;
        s_frames++;
        s_fps_frames++;
        if (now - s_fps_t0 >= 1000000) {
            s_fps = (float)s_fps_frames * 1e6f / (float)(now - s_fps_t0);
            s_fps_frames = 0;
            s_fps_t0 = now;
        }
        /* Keep only the newest: an older frame nobody asked for goes back to the driver. */
        int old;
        while (xQueueReceive(s_ready, &old, 0) == pdTRUE) {
            requeue(old);
            s_skipped++;
        }
        int idx = (int)b.index;
        xQueueSend(s_ready, &idx, 0);
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static esp_err_t video_init_once(void)
{
    if (s_video_init) {
        return ESP_OK;
    }
    /* The CSI PHY's supply; the display normally holds it already (same channel and voltage). */
    if (!s_ldo) {
        esp_ldo_channel_config_t lc = {.chan_id = 3, .voltage_mv = 2500};
        ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&lc, &s_ldo), TAG, "LDO 3");
    }
    static esp_video_init_csi_config_t csi = {
        .sccb_config = {.init_sccb = false, .freq = 400000},
        .reset_pin = -1,
        .pwdn_pin = -1,
        .dont_init_ldo = true,
    };
    csi.sccb_config.i2c_handle = board_i2c();
    esp_video_init_config_t cfg = {.csi = &csi};
    ESP_RETURN_ON_ERROR(esp_video_init(&cfg), TAG, "no camera sensor found");
    s_video_init = true;
    return ESP_OK;
}

esp_err_t camera_open(camera_pixfmt_t fmt)
{
    if (s_fd >= 0) {
        return fmt == s_fmt ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_FALSE(board_i2c(), ESP_ERR_INVALID_STATE, TAG, "board_init() first");
    esp_err_t ret = ESP_OK;
    if (!s_xclk) {
        ESP_RETURN_ON_ERROR(xclk_start(), TAG, "sensor clock");
        board_camera_reset();
    }
    ESP_GOTO_ON_ERROR(video_init_once(), fail, TAG, "esp_video");

    s_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    ESP_GOTO_ON_FALSE(s_fd >= 0, ESP_FAIL, fail, TAG, "open %s", ESP_VIDEO_MIPI_CSI_DEVICE_NAME);

    struct v4l2_capability cap = {0};
    if (ioctl(s_fd, VIDIOC_QUERYCAP, &cap) == 0) {
        strlcpy(s_sensor, (const char *)cap.card, sizeof(s_sensor));
    }
    struct v4l2_format f = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE};
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_G_FMT, &f) == 0, ESP_FAIL, fail_fd, TAG, "G_FMT");
    if (f.fmt.pix.pixelformat != fourcc_of(fmt)) {
        f.fmt.pix.pixelformat = fourcc_of(fmt);
        ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_S_FMT, &f) == 0, ESP_ERR_NOT_SUPPORTED, fail_fd, TAG, "S_FMT");
    }
    s_w = (int)f.fmt.pix.width;
    s_h = (int)f.fmt.pix.height;
    s_stride = f.fmt.pix.bytesperline ? (int)f.fmt.pix.bytesperline : s_w * bpp_of(fmt);
    s_fmt = fmt;

    struct v4l2_requestbuffers req = {.count = CAM_NBUF, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_REQBUFS, &req) == 0, ESP_ERR_NO_MEM, fail_fd, TAG, "REQBUFS");
    for (int i = 0; i < CAM_NBUF; i++) {
        struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP, .index = (uint32_t)i};
        ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_QUERYBUF, &b) == 0, ESP_FAIL, fail_fd, TAG, "QUERYBUF");
        s_buf[i] = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, s_fd, b.m.offset);
        s_buf_len[i] = b.length;
        ESP_GOTO_ON_FALSE(s_buf[i], ESP_ERR_NO_MEM, fail_fd, TAG, "mmap");
        ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_QBUF, &b) == 0, ESP_FAIL, fail_fd, TAG, "QBUF");
    }
    if (!s_ready) {
        s_ready = xQueueCreate(CAM_NBUF, sizeof(int));
    }
    xQueueReset(s_ready);
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_STREAMON, &type) == 0, ESP_FAIL, fail_fd, TAG, "STREAMON");
    s_seq = s_frames = s_skipped = s_fps_frames = 0;
    s_fps = 0;
    s_fps_t0 = esp_timer_get_time();
    s_run = true;
    if (xTaskCreatePinnedToCore(capture_task, "camera", 4096, NULL, 6, &s_task, 1) != pdPASS) {
        s_run = false;
        ioctl(s_fd, VIDIOC_STREAMOFF, &type);
        ret = ESP_ERR_NO_MEM;
        goto fail_fd;
    }
    ESP_LOGI(TAG, "%s %dx%d, format %d", s_sensor, s_w, s_h, (int)fmt);
    return ESP_OK;

fail_fd:
    close(s_fd);
    s_fd = -1;
fail:
    xclk_stop();
    return ret == ESP_OK ? ESP_FAIL : ret;
}

bool camera_is_open(void) { return s_fd >= 0; }

bool camera_get(camera_frame_t *f, uint32_t timeout_ms)
{
    if (s_fd < 0 || !f) {
        return false;
    }
    int idx;
    if (xQueueReceive(s_ready, &idx, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return false;
    }
    f->data = s_buf[idx];
    f->len = (size_t)s_stride * (size_t)s_h;
    if (f->len > s_buf_len[idx]) {
        f->len = s_buf_len[idx];
    }
    f->width = s_w;
    f->height = s_h;
    f->stride = s_stride;
    f->fmt = s_fmt;
    f->seq = s_seq_of[idx];
    f->time_us = s_time[idx];
    f->index = idx;
    return true;
}

void camera_put(camera_frame_t *f)
{
    if (s_fd >= 0 && f && f->index >= 0 && f->index < CAM_NBUF) {
        requeue(f->index);
        f->index = -1;
    }
}

void camera_close(void)
{
    if (s_fd < 0) {
        return;
    }
    s_run = false;
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ioctl(s_fd, VIDIOC_STREAMOFF, &type);
    for (int i = 0; i < 50 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    int idx;
    while (s_ready && xQueueReceive(s_ready, &idx, 0) == pdTRUE) {
    }
    close(s_fd);
    s_fd = -1;
    for (int i = 0; i < CAM_NBUF; i++) {
        s_buf[i] = NULL;
    }
    xclk_stop();
    s_fps = 0;
}

void camera_status(camera_status_t *st)
{
    memset(st, 0, sizeof(*st));
    st->open = s_fd >= 0;
    st->width = s_w;
    st->height = s_h;
    st->fmt = s_fmt;
    st->frames = s_frames;
    st->skipped = s_skipped;
    st->fps = s_fd >= 0 && esp_timer_get_time() - s_fps_t0 < 3000000 ? s_fps : 0;
    strlcpy(st->sensor, s_sensor, sizeof(st->sensor));
}

bool camera_to_grey(const camera_frame_t *f, int div, uint8_t *out)
{
    if (!f || !f->data || !out || (div != 1 && div != 2 && div != 4)) {
        return false;
    }
    int ow = f->width / div, oh = f->height / div;
    for (int y = 0; y < oh; y++) {
        const uint8_t *row = f->data + (size_t)(y * div) * (size_t)f->stride;
        uint8_t *o = out + (size_t)y * (size_t)ow;
        switch (f->fmt) {
        case CAMERA_YUYV:
            for (int x = 0; x < ow; x++) {
                o[x] = row[(x * div) * 2];
            }
            break;
        case CAMERA_RGB888:
            for (int x = 0; x < ow; x++) {
                const uint8_t *p = row + (x * div) * 3;
                o[x] = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
            }
            break;
        case CAMERA_RGB565:
            for (int x = 0; x < ow; x++) {
                uint16_t v = ((const uint16_t *)row)[x * div];
                int r = (v >> 11) << 3, g = ((v >> 5) & 0x3F) << 2, b = (v & 0x1F) << 3;
                o[x] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
            }
            break;
        default:
            return false;
        }
    }
    return true;
}
