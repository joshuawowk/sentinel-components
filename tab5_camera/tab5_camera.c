/*
 * Tab5 camera through esp_video. Wiring as in Espressif's Tab5 board support and M5Stack's
 * firmware: reset/enable on IO expander E1.P6, SCCB on the system I2C bus, the CSI PHY on LDO
 * channel 3 at 2.5 V (also the display's). The sensor module has its own clock: nothing is driven
 * on a clock pin (an LEDC clock here also clashed with tab5_board's backlight timer, which holds
 * the LEDC's one clock source).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/i2c_master.h"
#include "hal/mipi_csi_brg_ll.h"
#include "linux/videodev2.h"
#include "esp_video_init.h"
#include "esp_video_device.h"
#include "esp_video_ioctl.h"
#include "board.h"
#include "tab5_camera.h"

static const char *TAG = "camera";

#define CAM_NBUF        3
#define CAM_DQ_MS       200         /* the capture task looks up this often when no frame comes */
#define CAM_SCCB_ADDR   0x36        /* SC202CS */
#define CAM_ANSWER_US   1000000     /* how long the sensor may take to answer after its reset */
/* The CSI's DMA channel (DW-GDMA) gets its interrupt by joining the one all DW-GDMA channels
 * share, which the display's DMA allocated first, and ESP-IDF allows that only from a task on
 * that interrupt's core (otherwise "dw-gdma: alloc interrupt failed" and STREAMON fails). From
 * a task with no core affinity the stream started or failed depending on the core it last ran
 * on. So opening and closing run on a short task pinned to that core:
 * board_display_dma_core(), or core 0 when no display was started. */
#define CAM_JOB_STACK   8192        /* esp_video_init(): sensor probe, ISP bring-up, logging */
#define CAM_EXIT_MS     1500        /* camera_exit_stop(): an opening in progress has to end first */
#define CAM_OFF_TRIES   3

static int s_fd = -1;
static uint8_t *s_buf[CAM_NBUF];
static size_t s_buf_len[CAM_NBUF];
static int s_w, s_h, s_stride;
static camera_pixfmt_t s_fmt;
static QueueHandle_t s_ready;           /* driver buffer indexes taken, newest kept */
static TaskHandle_t s_task;
static volatile bool s_run;
static volatile bool s_streaming;       /* frames, and with them the DMA interrupt, may come */
static bool s_video_init, s_reset;
static StaticSemaphore_t s_ctl_buf;
static SemaphoreHandle_t s_ctl;         /* one opening, closing or exit stop at a time */
static atomic_bool s_leaving;           /* camera_exit_stop(): never streams again */
static volatile bool s_exit_over;       /* ... and has stopped, or gave up waiting */
static volatile bool s_private;         /* camera_set_private() */
static esp_ldo_channel_handle_t s_ldo;
static uint32_t s_seq, s_frames, s_skipped, s_cut_frames, s_fps_frames;
static int64_t s_fps_t0;
static float s_fps;
static int64_t s_time[CAM_NBUF];
static uint32_t s_seq_of[CAM_NBUF];
static char s_sensor[16];

static uint32_t fourcc_of(camera_pixfmt_t f)
{
    switch (f) {
    case CAMERA_UYVY: return V4L2_PIX_FMT_UYVY;
    case CAMERA_RGB888: return V4L2_PIX_FMT_RGB24;
    default: return V4L2_PIX_FMT_RGB565;
    }
}

static int bpp_of(camera_pixfmt_t f)
{
    return f == CAMERA_RGB888 ? 3 : 2;
}

/*
 * A frame can arrive cut short: when the DMA starts again after the sensor has begun the next frame (cam_fix.c), it gets
 * the 4 rows the CSI bridge still holds, and the driver reports a full frame with old picture data below them. So a
 * buffer goes to the driver with a mark near its end. The mark still there: the DMA never got that far.
 * Not in the very last bytes: about one frame in 250 is reported before its last DMA burst (4 KB) can be read.
 */
#define TAIL_WORDS      32          /* 128 bytes: a line of the L2 cache */
#define TAIL_ROWS       8           /* so many rows before the end */
static uint32_t *tail_of(int i)
{
    return (uint32_t *)(void *)(s_buf[i] + (size_t)s_stride * (size_t)(s_h - TAIL_ROWS));
}

static uint32_t tail_mark(int k)
{
    return 0xA5C35A3Cu ^ ((uint32_t)k * 0x9E3779B9u);
}

static void mark_tail(int i)
{
    uint32_t *t = tail_of(i);
    for (int k = 0; k < TAIL_WORDS; k++) {
        t[k] = tail_mark(k);
    }
    /* Out of the cache too: IDF 5.4.1 does not invalidate the buffer before its DMA, and tail_written() would read
     * the old mark after a whole frame. */
    esp_cache_msync(t, TAIL_WORDS * sizeof(*t),
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

static bool tail_written(int i)
{
    const uint32_t *t = tail_of(i);
    for (int k = 0; k < TAIL_WORDS; k++) {
        if (t[k] != tail_mark(k)) {
            return true;
        }
    }
    return false;
}

/* Requeue a buffer index with the driver. */
static void requeue(int index)
{
    if (s_run) {                        /* closing: the buffers are about to go, and an open marks them itself */
        mark_tail(index);
    }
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
        if (!tail_written((int)b.index)) {
            s_cut_frames++;
            requeue((int)b.index);
            continue;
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

/* Stop the frames at the CSI bridge, as esp_cam_ctlr_stop() does first: no data, so no DMA and no interrupt.
 * One register write that cannot fail; the driver does not know, so the camera does not start again after it. */
static void cut_stream(void)
{
    mipi_csi_brg_ll_enable(MIPI_CSI_BRG_LL_GET_HW(0), false);
    s_streaming = false;
    vTaskDelay(pdMS_TO_TICKS(10));      /* what was under way */
}

/* STREAMOFF writes the sensor's stop register over I2C first, and when that fails esp_video 2.6.0 returns with the
 * controller and its interrupt still running. So try again, then cut the stream without the sensor. */
static void stream_off(void)
{
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    for (int i = 1; i <= CAM_OFF_TRIES && s_streaming; i++) {
        if (ioctl(s_fd, VIDIOC_STREAMOFF, &type) == 0) {
            s_streaming = false;
            return;
        }
        ESP_LOGW(TAG, "STREAMOFF failed (errno %d), try %d of %d", errno, i, CAM_OFF_TRIES);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_streaming) {                  /* camera_exit_stop() may have cut it meanwhile */
        ESP_LOGE(TAG, "the sensor does not stop: stream cut at the CSI bridge");
        cut_stream();
    }
}

/* camera_set_private(): zeroes over the frames, and out of the cache into the PSRAM. The DMA has stopped. */
static void wipe_frames(void)
{
    for (int i = 0; i < CAM_NBUF; i++) {
        if (s_private && s_buf[i]) {
            memset(s_buf[i], 0, s_buf_len[i]);
            esp_cache_msync(s_buf[i], s_buf_len[i], ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
        }
    }
}

void camera_set_private(bool on) { s_private = on; }

/* Unmap the driver's buffers and give them back (REQBUFS 0), so a later open can ask again. */
static void release_buffers(void)
{
    wipe_frames();
    for (int i = 0; i < CAM_NBUF; i++) {
        if (s_buf[i]) {
            munmap(s_buf[i], s_buf_len[i]);
            s_buf[i] = NULL;
        }
    }
    struct v4l2_requestbuffers req = {.count = 0, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP};
    ioctl(s_fd, VIDIOC_REQBUFS, &req);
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

static esp_err_t open_impl(camera_pixfmt_t fmt)
{
    if (s_leaving) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_fd >= 0) {
        return fmt == s_fmt ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_FALSE(board_i2c(), ESP_ERR_INVALID_STATE, TAG, "board_init() first");
    esp_err_t ret = ESP_OK;
    if (!s_reset) {
        board_camera_reset();
        s_reset = true;
    }
    if (!s_video_init) {
        /* After its reset the sensor takes a while to answer on SCCB, longer than esp_cam_sensor's
         * detection waits; esp_video_init() then reports success without a camera device. */
        int64_t t0 = esp_timer_get_time();
        while (i2c_master_probe(board_i2c(), CAM_SCCB_ADDR, 20) != ESP_OK) {
            ESP_GOTO_ON_FALSE(!s_leaving, ESP_ERR_INVALID_STATE, fail, TAG, "the app is leaving");
            ESP_GOTO_ON_FALSE(esp_timer_get_time() - t0 < CAM_ANSWER_US, ESP_ERR_NOT_FOUND, fail, TAG,
                              "no camera sensor answering at 0x%02x", CAM_SCCB_ADDR);
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        ESP_LOGI(TAG, "sensor answered after %d ms", (int)((esp_timer_get_time() - t0) / 1000));
    }
    ESP_GOTO_ON_ERROR(video_init_once(), fail, TAG, "esp_video");

    s_fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    ESP_GOTO_ON_FALSE(s_fd >= 0, ESP_ERR_NOT_FOUND, fail, TAG, "open %s: no camera device", ESP_VIDEO_MIPI_CSI_DEVICE_NAME);

    /* Without a limit the capture task slept on in DQBUF when the stream had ended, on a semaphore that closing deletes. */
    struct timeval wait = {.tv_usec = CAM_DQ_MS * 1000};
    if (ioctl(s_fd, VIDIOC_S_DQBUF_TIMEOUT, &wait) != 0) {
        ESP_LOGW(TAG, "no time limit for frames (errno %d)", errno);
    }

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
        void *m = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, s_fd, b.m.offset);
        ESP_GOTO_ON_FALSE(m && m != MAP_FAILED, ESP_ERR_NO_MEM, fail_fd, TAG, "mmap");
        s_buf[i] = m;
        s_buf_len[i] = b.length;
        ESP_GOTO_ON_FALSE((size_t)s_stride * (size_t)s_h <= b.length, ESP_FAIL, fail_fd, TAG, "buffer of %u bytes", (unsigned)b.length);
        mark_tail(i);
        ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_QBUF, &b) == 0, ESP_FAIL, fail_fd, TAG, "QBUF");
    }
    if (!s_ready) {
        s_ready = xQueueCreate(CAM_NBUF, sizeof(int));
    }
    xQueueReset(s_ready);
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ESP_GOTO_ON_FALSE(!s_leaving, ESP_ERR_INVALID_STATE, fail_fd, TAG, "the app is leaving");
    ESP_GOTO_ON_FALSE(ioctl(s_fd, VIDIOC_STREAMON, &type) == 0, ESP_FAIL, fail_fd, TAG, "STREAMON");
    s_streaming = true;
    s_seq = s_frames = s_skipped = s_cut_frames = s_fps_frames = 0;
    s_fps = 0;
    s_fps_t0 = esp_timer_get_time();
    s_run = true;
    if (xTaskCreatePinnedToCore(capture_task, "camera", 4096, NULL, 6, &s_task, 1) != pdPASS) {
        s_run = false;
        stream_off();
        ret = ESP_ERR_NO_MEM;
        goto fail_fd;
    }
    ESP_LOGI(TAG, "%s %dx%d, format %d", s_sensor, s_w, s_h, (int)fmt);
    return ESP_OK;

fail_fd:
    release_buffers();
    close(s_fd);
    s_fd = -1;
fail:
    return ret == ESP_OK ? ESP_FAIL : ret;
}

bool camera_is_open(void) { return s_fd >= 0 && !s_leaving; }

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

static void close_impl(void)
{
    if (s_fd < 0 || s_leaving) {
        return;
    }
    s_run = false;
    /* The capture task first, while frames still come: it ends with the next one, or after CAM_DQ_MS. */
    for (int i = 0; i < 50 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_task) {
        ESP_LOGE(TAG, "the capture task does not end");
    }
    stream_off();
    int idx;
    while (s_ready && xQueueReceive(s_ready, &idx, 0) == pdTRUE) {
    }
    release_buffers();
    close(s_fd);
    s_fd = -1;
    s_fps = 0;
}

void camera_status(camera_status_t *st)
{
    memset(st, 0, sizeof(*st));
    st->open = camera_is_open();
    st->width = s_w;
    st->height = s_h;
    st->fmt = s_fmt;
    st->frames = s_frames;
    st->skipped = s_skipped;
    st->cut = s_cut_frames;
    st->fps = st->open && esp_timer_get_time() - s_fps_t0 < 3000000 ? s_fps : 0;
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
        case CAMERA_UYVY:
            for (int x = 0; x < ow; x++) {
                o[x] = row[(x * div) * 2 + 1];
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

typedef struct {
    camera_pixfmt_t fmt;
    bool close;
    esp_err_t err;
    SemaphoreHandle_t done;
} cam_job_t;

static void do_job(cam_job_t *j)
{
    xSemaphoreTake(s_ctl, portMAX_DELAY);
    if (j->close) {
        close_impl();
    } else {
        j->err = open_impl(j->fmt);
    }
    xSemaphoreGive(s_ctl);
}

static void cam_job(void *arg)
{
    cam_job_t *j = arg;
    do_job(j);
    xSemaphoreGive(j->done);
    vTaskDelete(NULL);
}

static int cam_core(void)
{
    int core = board_display_dma_core();
    return core >= 0 ? core : 0;
}

static esp_err_t on_cam_core(cam_job_t *j)
{
    j->done = xSemaphoreCreateBinary();
    if (!j->done) {
        return ESP_ERR_NO_MEM;
    }
    UBaseType_t prio = uxTaskPriorityGet(NULL);
    if (xTaskCreatePinnedToCore(cam_job, "cam_job", CAM_JOB_STACK, j, prio ? prio : 1, NULL, cam_core()) != pdPASS) {
        vSemaphoreDelete(j->done);
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(j->done, portMAX_DELAY);
    vSemaphoreDelete(j->done);
    return j->err;
}

esp_err_t camera_open(camera_pixfmt_t fmt)
{
    if (s_leaving) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_ctl) {
        s_ctl = xSemaphoreCreateMutexStatic(&s_ctl_buf);
    }
    cam_job_t j = {.fmt = fmt};
    return on_cam_core(&j);
}

void camera_close(void)
{
    if (s_fd < 0 || s_leaving) {        /* the exit has stopped it; the lock may be held by what it gave up on */
        return;
    }
    cam_job_t j = {.close = true};
    if (on_cam_core(&j) != ESP_OK) {
        do_job(&j);                 /* no memory for the task: close here rather than not at all */
    }
}

/* Nothing here belongs to the caller, which may have stopped waiting. */
static StaticSemaphore_t s_exit_buf;
static SemaphoreHandle_t s_exit_done;

/* Only the stream: that ends the frame interrupts and the DMA. The buffers stay, for a task that still reads one,
 * and so does the capture task: it sleeps in DQBUF. */
static bool exit_stop(TickType_t wait)
{
    if (xSemaphoreTake(s_ctl, wait) != pdTRUE) {
        return false;
    }
    s_run = false;
    stream_off();
    wipe_frames();
    xSemaphoreGive(s_ctl);
    return true;
}

static void exit_job(void *arg)
{
    (void)arg;
    exit_stop(portMAX_DELAY);
    xSemaphoreGive(s_exit_done);
    vTaskDelete(NULL);
}

static bool never_streams(void)
{
    if (!s_ctl) {
        return true;                    /* never opened */
    }
    if (xSemaphoreTake(s_ctl, 0) != pdTRUE) {
        return false;                   /* opening or closing right now */
    }
    bool open = s_fd >= 0;
    xSemaphoreGive(s_ctl);
    return !open;
}

void camera_exit_stop(void)
{
    /* Set before anything else: an opening that has not started the stream yet gives up. */
    if (atomic_exchange(&s_leaving, true)) {
        for (int ms = 0; !s_exit_over && ms < CAM_EXIT_MS; ms += 10) {
            vTaskDelay(pdMS_TO_TICKS(10));      /* another task is leaving too, and is at it */
        }
        return;
    }
    if (never_streams()) {
        s_exit_over = true;
        return;
    }
    s_exit_done = xSemaphoreCreateBinaryStatic(&s_exit_buf);
    UBaseType_t prio = uxTaskPriorityGet(NULL);
    bool done;
    if (xTaskCreatePinnedToCore(exit_job, "cam_exit", CAM_JOB_STACK, NULL, prio ? prio : 1, NULL, cam_core()) == pdPASS) {
        done = xSemaphoreTake(s_exit_done, pdMS_TO_TICKS(CAM_EXIT_MS)) == pdTRUE;
    } else {
        done = exit_stop(pdMS_TO_TICKS(CAM_EXIT_MS));       /* no memory for the task */
    }
    if (!done) {
        bool cut = s_streaming;
        if (cut) {
            cut_stream();
        }
        ESP_LOGW(TAG, "still busy after %d ms; leaving anyway%s", CAM_EXIT_MS, cut ? ", stream cut at the CSI bridge" : "");
    }
    s_exit_over = true;
}
