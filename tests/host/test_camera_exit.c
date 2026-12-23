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
#include "t.h"
static int fake_ioctl(int fd, unsigned long rq, ...);
#define ioctl fake_ioctl
#define open(...) fake_open()
#define close(fd) fake_close(fd)
#define mmap(...) ((void *)s_pixels)
#define munmap(...) ((void)s_unmaps++)
static uint8_t s_pixels[64];
static int s_unmaps, s_closes;
static int fake_open(void) { return 7; }
static int fake_close(int fd) { (void)fd; return s_closes++, 0; }
#include "../../tab5_camera/tab5_camera.c"

static int s_on, s_off, s_jobs, s_waited;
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
    s_on += rq == VIDIOC_STREAMON;
    s_off += rq == VIDIOC_STREAMOFF;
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
    s_run = s_leaving = s_exit_over = s_no_task = false;
    s_in_probe = s_in_delay = NULL;
    memset(s_buf, 0, sizeof(s_buf));
    s_ctl = NULL;
    s_video_init = false;
    if (open) {
        CHECK(camera_open(CAMERA_RGB565) == ESP_OK && camera_is_open());
    }
    s_on = s_off = s_jobs = s_waited = s_unmaps = s_closes = 0;
}

static void other_task_done(void)
{
    if (s_waited >= 40) {
        s_exit_over = true;
    }
}

int main(void)
{
    /* Streaming: the stream ends at once, the buffers stay for a task that still reads one. */
    fresh(true);
    camera_exit_stop();
    CHECK(s_off == 1 && !s_run && s_waited == 0);
    CHECK(s_unmaps == 0 && s_closes == 0 && s_buf[0]);
    /* The app's own task opens it again, or closes it, as if nothing had happened. */
    CHECK(!camera_is_open());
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

    /* An opening that never ends: the exit goes on after 1.5 s, and once only. */
    fresh(true);
    s_ctl->n = 0;
    camera_exit_stop();
    CHECK(s_waited == CAM_EXIT_MS && s_off == 0);
    camera_exit_stop();
    CHECK(s_waited == CAM_EXIT_MS);

    /* No memory for the task: stopped from the caller's. The same limit holds. */
    fresh(true);
    s_no_task = true;
    camera_exit_stop();
    CHECK(s_off == 1 && s_waited == 0);
    fresh(true);
    s_no_task = true;
    s_ctl->n = 0;
    camera_exit_stop();
    CHECK(s_off == 0 && s_waited == CAM_EXIT_MS);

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
