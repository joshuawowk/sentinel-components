/*
 * camera_exit_stop() (tab5_camera.c, included) over fakes of FreeRTOS and the video driver: the stream ends, the
 * buffers stay, nothing opens the camera again, and every wait has an end. The fakes run a short task at once; one
 * that would wait for the control lock does not get to run. Time is the sum of the waits.
 */
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "linux/videodev2.h"
#include "esp_video_ioctl.h"
#include "t.h"
static int fake_ioctl(int fd, unsigned long rq, ...);
#define ioctl fake_ioctl
#define open(...) fake_open()
#define close(fd) fake_close(fd)
#define mmap(...) ((void *)s_pixels)
#define munmap(...) ((void)s_unmaps++)
static _Alignas(4) uint8_t s_pixels[64 * 10 * 2];    /* one 64 x 10 RGB565 frame */
static int s_unmaps, s_closes;
static int fake_open(void) { return 7; }
static int fake_close(int fd) { (void)fd; return s_closes++, 0; }
#include "../../tab5_camera/tab5_camera.c"

static int s_dq_ms;                     /* the time limit for DQBUF */
static int s_on, s_off, s_jobs, s_waited, s_cut;
static int s_off_fails;                 /* so many STREAMOFFs fail (the sensor does not answer) */
void fake_brg_enable(bool en) { s_cut += !en; }
static bool s_no_task;
static void (*s_in_probe)(void), (*s_in_delay)(void);

static int fake_ioctl(int fd, unsigned long rq, ...)
{
    va_list a;
    va_start(a, rq);
    void *p = va_arg(a, void *);
    va_end(a);
    (void)fd;
    if (rq == VIDIOC_QUERYBUF) {
        ((struct v4l2_buffer *)p)->length = sizeof(s_pixels);
    }
    if (rq == VIDIOC_G_FMT) {
        ((struct v4l2_format *)p)->fmt.pix.width = 64;
        ((struct v4l2_format *)p)->fmt.pix.height = 10;
    }
    if (rq == VIDIOC_S_DQBUF_TIMEOUT) {
        s_dq_ms = (int)(((struct timeval *)p)->tv_sec * 1000 + ((struct timeval *)p)->tv_usec / 1000);
    }
    s_on += rq == VIDIOC_STREAMON;
    s_off += rq == VIDIOC_STREAMOFF;
    if (rq == VIDIOC_STREAMOFF && s_off_fails > 0) {
        s_off_fails--;
        errno = EIO;
        return -1;
    }
    return 0;
}

static void hang(void)
{
    printf("FAIL: waits forever\n");
    exit(1);
}
static StaticSemaphore_t s_bin;
SemaphoreHandle_t xSemaphoreCreateBinary(void) { s_bin.n = 0; return &s_bin; }
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *b) { b->n = 0; return b; }
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b) { b->n = 1; return b; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    if (s->n) {
        s->n--;
        return pdTRUE;
    }
    if (wait == portMAX_DELAY) {
        hang();
    }
    s_waited += (int)wait;
    return pdFALSE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { s->n++; return pdTRUE; }
void vSemaphoreDelete(SemaphoreHandle_t s) { (void)s; }
QueueHandle_t xQueueCreate(int n, size_t size) { (void)n; (void)size; return &s_bin; }
BaseType_t xQueueReceive(QueueHandle_t q, void *i, TickType_t w) { (void)q; (void)i; (void)w; return pdFALSE; }
BaseType_t xQueueSend(QueueHandle_t q, const void *i, TickType_t w) { (void)q; (void)i; (void)w; return pdTRUE; }
void xQueueReset(QueueHandle_t q) { (void)q; }
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int stack, void *arg, UBaseType_t prio,
                                   TaskHandle_t *out, int core)
{
    (void)stack; (void)prio; (void)out;
    if (s_no_task) {
        return pdFALSE;
    }
    if (strcmp(name, "camera")) {       /* the capture task is not played */
        CHECK(core == 0);
        s_jobs++;
        if (s_ctl->n) {
            fn(arg);
        }
    }
    return pdPASS;
}
void vTaskDelete(TaskHandle_t t) { (void)t; }
UBaseType_t uxTaskPriorityGet(TaskHandle_t t) { (void)t; return 5; }
void vTaskDelay(TickType_t t)
{
    s_waited += (int)t;
    if (s_in_delay) {
        s_in_delay();
    }
}
int64_t esp_timer_get_time(void) { return (int64_t)s_waited * 1000; }

esp_err_t esp_ldo_acquire_channel(const esp_ldo_channel_config_t *c, esp_ldo_channel_handle_t *o) { (void)c; (void)o; return ESP_OK; }
esp_err_t i2c_master_probe(i2c_master_bus_handle_t b, int a, int ms)
{
    (void)b; (void)a; (void)ms;
    if (s_in_probe) {
        s_in_probe();
        return ESP_FAIL;
    }
    return ESP_OK;
}
i2c_master_bus_handle_t board_i2c(void) { return &s_bin; }
void board_camera_reset(void) {}
int board_display_dma_core(void) { return 0; }
esp_err_t esp_video_init(const esp_video_init_config_t *c) { (void)c; return ESP_OK; }

static void fresh(bool open)
{
    s_fd = -1;
    s_run = s_streaming = s_leaving = s_exit_over = s_no_task = false;
    s_off_fails = 0;
    s_in_probe = s_in_delay = NULL;
    memset(s_buf, 0, sizeof(s_buf));
    s_ctl = NULL;
    s_video_init = false;
    if (open) {
        CHECK(camera_open(CAMERA_RGB565) == ESP_OK && camera_is_open());
    }
    s_on = s_off = s_cut = s_jobs = s_waited = s_unmaps = s_closes = 0;
}

static void other_task_done(void)
{
    if (s_waited >= 40) {
        s_exit_over = true;
    }
}

/* A buffer goes to the driver marked; a frame counts as whole once anything was written over the mark. */
static void test_cut_frame(void)
{
    fresh(true);
    CHECK(!tail_written(0));
    s_pixels[0] ^= 1;                   /* the first rows arrived, the end did not */
    CHECK(!tail_written(0));
    s_pixels[2 * 64 * 2] ^= 1;
    CHECK(tail_written(0));
    requeue(0);
    CHECK(!tail_written(0));
}

/* Closing: the capture task ends first, and only then the stream stops and the buffers go. */
static void task_ends(void)
{
    CHECK(s_off == 0 && s_unmaps == 0 && s_closes == 0 && !s_run);
    if (s_waited >= 30) {
        s_task = NULL;
    }
}

static void test_close(void)
{
    s_dq_ms = 0;
    fresh(true);
    CHECK(s_dq_ms > 0 && s_dq_ms < 500);        /* closing waits 500 ms for the task */
    s_task = &s_bin;
    s_in_delay = task_ends;
    camera_close();
    CHECK(s_waited == 30 && s_off == 1 && s_unmaps == CAM_NBUF && s_closes == 1 && !camera_is_open());
    /* A task that hangs all the same: closed after half a second */
    fresh(true);
    s_task = &s_bin;
    camera_close();
    CHECK(s_waited == 500 && s_off == 1 && s_closes == 1);
    s_task = NULL;
}

int main(void)
{
    test_cut_frame();
    test_close();
    /* Streaming: the stream ends at once, the buffers stay for a task that still reads one. */
    fresh(true);
    camera_exit_stop();
    CHECK(s_off == 1 && !s_run && s_waited == 0);
    CHECK(s_unmaps == 0 && s_closes == 0 && s_buf[0]);
    /* The app's own task opens it again, or closes it, as if nothing had happened. */
    camera_status_t st;
    camera_status(&st);
    CHECK(!camera_is_open() && !st.open && st.fps == 0 && s_cut == 0);
    CHECK(camera_open(CAMERA_RGB565) == ESP_ERR_INVALID_STATE && s_on == 0);
    camera_close();
    CHECK(s_off == 1 && s_unmaps == 0 && s_closes == 0);
    /* A second way out (sapp_handoff(), then sapp_return_to_launcher()) has nothing to do. */
    int jobs = s_jobs;
    camera_exit_stop();
    CHECK(s_off == 1 && s_jobs == jobs && s_waited == 0);

    /* Never opened, and closed by the app before: no task, no wait, and it stays closed. */
    fresh(false);
    camera_exit_stop();
    CHECK(s_jobs == 0 && s_waited == 0 && camera_open(CAMERA_RGB565) == ESP_ERR_INVALID_STATE);
    fresh(true);
    camera_close();
    CHECK(s_off == 1 && s_closes == 1);
    s_jobs = 0;
    camera_exit_stop();
    CHECK(s_off == 1 && s_jobs == 0);

    /* An opening or closing that never ends: the exit goes on after 1.5 s, and once only. A stream that runs is cut. */
    fresh(false);
    s_ctl = xSemaphoreCreateMutexStatic(&s_ctl_buf);
    s_ctl->n = 0;
    camera_exit_stop();
    CHECK(s_waited == CAM_EXIT_MS && s_off == 0 && s_cut == 0);
    fresh(true);
    s_ctl->n = 0;
    camera_exit_stop();
    CHECK(s_waited == CAM_EXIT_MS + 10 && s_off == 0 && s_cut == 1);
    camera_exit_stop();
    CHECK(s_waited == CAM_EXIT_MS + 10 && s_cut == 1);
    /* An exit function that closes or opens the camera then: back at once, though the lock never comes free. */
    int jobs2 = s_jobs;
    camera_close();
    CHECK(camera_open(CAMERA_RGB565) == ESP_ERR_INVALID_STATE);
    CHECK(s_waited == CAM_EXIT_MS + 10 && s_jobs == jobs2);
    s_no_task = true;                   /* camera_close() without memory for its task did it on the caller's */
    camera_close();
    CHECK(s_waited == CAM_EXIT_MS + 10);

    /* The sensor does not take the stop: tried again, then the stream is cut without it, well within the limit. */
    fresh(true);
    s_off_fails = 1;
    camera_exit_stop();
    CHECK(s_off == 2 && s_cut == 0 && !s_streaming && s_waited < 100);
    fresh(true);
    s_off_fails = 100;
    camera_exit_stop();
    CHECK(s_off == CAM_OFF_TRIES && s_cut == 1 && !s_streaming && s_waited < 200);
    /* The same when the app closes the camera, before its buffers are freed; the exit then has nothing to do. */
    fresh(true);
    s_off_fails = 100;
    camera_close();
    CHECK(s_cut == 1 && s_closes == 1 && !camera_is_open());
    camera_exit_stop();
    CHECK(s_cut == 1);

    /* No memory for the task: stopped from the caller's. The same limit holds. */
    fresh(true);
    s_no_task = true;
    camera_exit_stop();
    CHECK(s_off == 1 && s_waited == 0);
    fresh(true);
    s_no_task = true;
    s_ctl->n = 0;
    camera_exit_stop();
    CHECK(s_off == 0 && s_cut == 1 && s_waited == CAM_EXIT_MS + 10);

    /* The exit comes while the sensor is awaited: the opening gives up, no stream starts. */
    fresh(false);
    s_in_probe = camera_exit_stop;
    CHECK(camera_open(CAMERA_RGB565) == ESP_ERR_INVALID_STATE);
    CHECK(s_on == 0 && s_fd < 0);

    /* Two tasks leave at once: the second waits for the first one's stop, not longer than the first would. */
    fresh(true);
    s_leaving = true;
    s_in_delay = other_task_done;
    camera_exit_stop();
    CHECK(s_waited == 40);
    s_exit_over = false;
    s_in_delay = NULL;
    s_waited = 0;
    camera_exit_stop();
    CHECK(s_waited == CAM_EXIT_MS);
    return DONE();
}
