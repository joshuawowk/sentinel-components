/*
 * The scan: two tasks and a timer of the UI task.
 *
 *  - qr_cam owns the camera: for each frame it makes the half-size preview when the last one was taken, and a grey picture when the
 *    decoder is idle, and gives the frame back.
 *  - qr_read decodes, one picture at a time: three at half size, then one at full size for small and dense codes. On a Tab5 a picture of
 *    a room without a code takes 0.6 s at half size and 2.5 s at full size; a code is found in 0.2 s (one account) to 0.9 s (ten in one
 *    code), both at half size. zxing-cpp's try_harder took half as long again on the same room.
 *  - The timer shows the preview and calls the app with what was read.
 *
 * Neither task ever takes gfx_lock. The buffers pass from one to the other with three flags, each set by one side and cleared by
 * the other.
 *
 * The end. Nobody waits for the tasks: end() takes the picture off the screen and tells both to stop. The decoder asks between two
 * steps whether it should (enough()); what it still finds, it overwrites itself. A timer overwrites the buffers with the next round of
 * the UI task, so that what covers the picture (a lock screen) is drawn before that. It then looks for the tasks' end, deletes them,
 * overwrites their stacks and everything once more, and frees it. The camera's task first: until it has ended it may still wake the
 * decoder, which has to exist then. A scan that is started meanwhile begins after that.
 * Everything that touches a scan_t from outside the two tasks holds gfx_lock, qrscan_exit() too: the timer frees it.
 * Both tasks get a stack of ours, as it is overwritten afterwards; the decoder's is in PSRAM (it never writes flash).
 */
#include <stdatomic.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "gfx.h"
#include "gfx_theme.h"
#include "qr_pix.h"
#include "qrscan_priv.h"
#include "sapp_qrscan.h"
#include "tab5_camera.h"

static const char *TAG = "qrscan";

#define CAM_W 1280
#define CAM_H 720
#define PREV_BYTES ((size_t)QRSCAN_W * (QRSCAN_H + 1) * 2)      /* a spare row: LVGL checks data_size against stride x height */
#define GREY_BYTES ((size_t)CAM_W * CAM_H)
#define RES_BYTES (sizeof(scan_result_t) * QRSCAN_CODES)
#define CAM_STACK 8192
#define DEC_STACK (40 * 1024)   /* zxing-cpp's detector and its exceptions go deep */
#ifndef READ_MS
#define READ_MS 4000            /* for one picture. An ordinary one takes 2.5 s at most; one made for it would take a minute and more */
#endif
#define STUCK_MS 15000          /* a task that has not ended by then never will */

typedef struct {
    lv_obj_t *view, *img, *note;
    lv_timer_t *timer;
    qrscan_cb_t cb;
    void *arg;
    uint16_t *prev[2];
    lv_image_dsc_t dsc[2];
    int front;                  /* the preview LVGL shows; qr_cam writes the other */
    uint8_t *grey;
    int grey_div;
    scan_result_t *res;
    int n;
    atomic_bool fresh;          /* prev[1 - front] is new: set by qr_cam, cleared by the timer */
    atomic_bool busy;           /* grey and res are in use: set by qr_cam, cleared by qr_read or the timer */
    atomic_bool have;           /* res has n codes: set by qr_read, cleared by the timer */
    atomic_bool stop;
    bool cam_over, dec_over;    /* their semaphores were taken */
    bool wiped;                 /* once, at the end */
    int64_t stop_at, read_at;
    atomic_bool failed;         /* the camera did not start */
    StackType_t *cam_stack, *dec_stack;
    StaticTask_t *cam_tcb, *dec_tcb;
    TaskHandle_t cam, dec;
    SemaphoreHandle_t cam_end, dec_end;
    StaticSemaphore_t cam_end_buf, dec_end_buf;
} scan_t;

static scan_t *s_scan;          /* the one on the screen */
static scan_t *s_old;           /* the one before, whose tasks have not ended yet */
static lv_timer_t *s_reaper;
static bool s_left;             /* qrscan_exit() was here */
static uint32_t s_gen;          /* counts them: a callback that replaced its own object is noticed */
qrscan_stats_t qrscan_stats;

static void on_deleted(lv_event_t *e);

/* ---- memory ---- */

static void wipe(void *p, size_t n)
{
    if (p) {
        memset(p, 0, n);
        __asm__ volatile("" : : "r"(p) : "memory");         /* keep it, though nobody reads it */
        /* Out of the cache too: the PSRAM keeps its content over a restart. Internal memory has no cache in front of it. */
        esp_cache_msync(p, n, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
}

static void *big(size_t n)
{
    void *p = heap_caps_aligned_alloc(64, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) {
        memset(p, 0, n);
    }
    return p;
}

static void wipe_buffers(scan_t *s)
{
    wipe(s->prev[0], PREV_BYTES);
    wipe(s->prev[1], PREV_BYTES);
    wipe(s->grey, GREY_BYTES);
    wipe(s->res, RES_BYTES);
}

static void free_all(scan_t *s)
{
    heap_caps_free(s->prev[0]);
    heap_caps_free(s->prev[1]);
    heap_caps_free(s->grey);
    heap_caps_free(s->res);
    heap_caps_free(s->cam_stack);
    heap_caps_free(s->dec_stack);
    heap_caps_free(s->cam_tcb);
    heap_caps_free(s->dec_tcb);
    heap_caps_free(s);
}

/* ---- the tasks ---- */

static void note_memory(void)
{
    uint32_t f = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!qrscan_stats.internal_min || f < qrscan_stats.internal_min) {
        qrscan_stats.internal_min = f;
        qrscan_stats.internal_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
}

static void cam_task(void *arg)
{
    scan_t *s = arg;
    uint32_t turn = 0;
    esp_err_t e = camera_open(CAMERA_RGB565);
    qrscan_stats.err = e;
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "camera_open: %s", esp_err_to_name(e));
        s->failed = true;
    }
    while (e == ESP_OK && !s->stop) {
        camera_frame_t f;
        if (!camera_get(&f, 100)) {
            continue;
        }
        if (f.fmt != CAMERA_RGB565 || f.width != CAM_W || f.height != CAM_H) {
            camera_put(&f);
            s->failed = true;
            break;
        }
#if CONFIG_SAPP_QRSCAN_TEST
        qrscan_test_frame(&f);
#endif
        qrscan_stats.frames++;
        if (!s->busy) {
            s->grey_div = ++turn % 4 ? 2 : 1;
            camera_to_grey(&f, s->grey_div, s->grey);
            s->busy = true;
            xTaskNotifyGive(s->dec);
        }
        if (!s->fresh) {
            qr_pix_half((const uint16_t *)f.data, f.width, f.height, f.stride / 2, s->prev[1 - s->front], true);
            s->fresh = true;
        }
        camera_put(&f);
        note_memory();
    }
    camera_close();             /* overwrites the frames: camera_set_private() */
    qrscan_stats.cam_stack_free = uxTaskGetStackHighWaterMark(NULL);
    xSemaphoreGive(s->cam_end);
    vTaskSuspend(NULL);         /* deleted by end_task() */
}

/* scan_opts_t.give_up */
static bool enough(void *arg)
{
    scan_t *s = arg;
    return s->stop || esp_timer_get_time() - s->read_at > READ_MS * 1000;
}

static void dec_task(void *arg)
{
    scan_t *s = arg;
    const scan_opts_t o = {.formats = SCAN_QR, .try_harder = false, .try_invert = true, .max_codes = QRSCAN_CODES,
                           .give_up = enough, .give_up_arg = s};
    while (!s->stop) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s->stop || !s->busy) {
            continue;
        }
        int64_t t = esp_timer_get_time();
        s->read_at = t;
        qrscan_stats.reading_since = t;
        int n = scan_grey(s->grey, CAM_W / s->grey_div, CAM_H / s->grey_div, 0, &o, s->res, QRSCAN_CODES);
        qrscan_stats.read_ms = (uint32_t)((esp_timer_get_time() - t) / 1000);
        if (qrscan_stats.read_ms > qrscan_stats.read_max_ms) {
            qrscan_stats.read_max_ms = qrscan_stats.read_ms;
        }
        qrscan_stats.reads++;
        qrscan_stats.given_up += enough(s);
        qrscan_stats.reading_since = 0;
        note_memory();
        if (s->stop) {          /* too late: nobody may have it any more */
            qrscan_stats.discarded += n > 0;
            wipe(s->res, RES_BYTES);
            break;
        }
        if (n > 0) {
            qrscan_stats.found++;
            s->n = n;
            s->have = true;     /* busy until the timer has handed them over */
        } else {
            s->busy = false;
        }
    }
    qrscan_stats.dec_stack_free = uxTaskGetStackHighWaterMark(NULL);
    xSemaphoreGive(s->dec_end);
    vTaskSuspend(NULL);
}

/* ---- the end ---- */

/* Has the task put itself to sleep for good? Then it is deleted: only now its stack is nobody's. */
static bool gone(TaskHandle_t *t, SemaphoreHandle_t end, bool *over)
{
    if (!*t) {
        return true;
    }
    *over = *over || xSemaphoreTake(end, 0) == pdTRUE;
    if (!*over || eTaskGetState(*t) != eSuspended) {
        return false;
    }
    vTaskDelete(*t);            /* ends zxing-cpp's thread-local vectors too */
    *t = NULL;
    return true;
}

static void reap(lv_timer_t *timer)
{
    scan_t *s = s_old;
    if (!s->wiped) {
        s->wiped = true;        /* the tasks may still use them: then they see zeroes. Once more below */
        wipe_buffers(s);
    }
    /* The decoder only when the camera's task is gone: cam_task() notifies it */
    if (!gone(&s->cam, s->cam_end, &s->cam_over) || !gone(&s->dec, s->dec_end, &s->dec_over)) {
        if (esp_timer_get_time() - s->stop_at > STUCK_MS * 1000) {
            ESP_LOGE(TAG, "a task did not end");        /* its memory stays its own, and no other scan starts */
            s->stop_at = INT64_MAX;
        }
        return;
    }
    wipe_buffers(s);
    wipe(s->cam_stack, CAM_STACK);
    wipe(s->dec_stack, DEC_STACK);
    camera_set_private(false);
    qrscan_stats.end_ms = (uint32_t)((esp_timer_get_time() - s->stop_at) / 1000);
    free_all(s);
    s_old = NULL;
    lv_timer_delete(timer);
    s_reaper = NULL;
}

/* Off the screen and out of reach when this returns. The object may go on living, black, without s. */
static void end(scan_t *s)
{
    int64_t t = esp_timer_get_time();
    lv_timer_delete(s->timer);
    lv_image_set_src(s->img, NULL);
    lv_obj_add_flag(s->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s->note, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_event_cb_with_user_data(s->view, on_deleted, s);
    s->stop = true;
    s->stop_at = t;
    s_scan = NULL;
    s_gen++;
    if (s->dec) {
        xTaskNotifyGive(s->dec);
    }
    if (!s->dec && !s->cam) {
        free_all(s);            /* never started: the buffers are as they were made, zero */
    } else {
        s_old = s;
        s_reaper = lv_timer_create(reap, 10, NULL);
    }
    qrscan_stats.stop_ms = (uint32_t)((esp_timer_get_time() - t) / 1000);
}

static void on_deleted(lv_event_t *e)
{
    end(lv_event_get_user_data(e));
}

/* ---- the UI task ---- */

static void start(scan_t *s)
{
    camera_set_private(true);
    s->cam_end = xSemaphoreCreateBinaryStatic(&s->cam_end_buf);
    s->dec_end = xSemaphoreCreateBinaryStatic(&s->dec_end_buf);
    /* On the other core than LVGL. The reader below the camera, so that the preview comes first. */
    s->dec = xTaskCreateStaticPinnedToCore(dec_task, "qr_read", DEC_STACK, s, 2, s->dec_stack, s->dec_tcb, 1);
    s->cam = s->dec ? xTaskCreateStaticPinnedToCore(cam_task, "qr_cam", CAM_STACK, s, 3, s->cam_stack, s->cam_tcb, 1) : NULL;
    if (!s->cam) {
        s->failed = true;
    }
}

static void on_timer(lv_timer_t *t)
{
    scan_t *s = lv_timer_get_user_data(t);
    if (s->stop) {
        return;                 /* the app is leaving */
    }
    if (!s->cam && !s->failed) {
        if (!s_old) {
            start(s);
        }
        return;
    }
    if (s->failed) {
        lv_label_set_text(s->note, "The camera doesn't start.");
        lv_obj_remove_flag(s->note, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s->img, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (s->fresh) {
        s->front = 1 - s->front;
        lv_image_set_src(s->img, &s->dsc[s->front]);
        if (!qrscan_stats.shown++ || lv_obj_has_flag(s->img, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_remove_flag(s->img, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s->note, LV_OBJ_FLAG_HIDDEN);
        }
        s->fresh = false;
    }
    if (s->have) {
        uint32_t gen = s_gen;
        bool done = s->cb(s->res, s->n, s->arg);
        if (gen != s_gen) {
            return;             /* the callback deleted the object or stopped the scan: s is not ours any more */
        }
        if (done) {
            end(s);
            return;
        }
        wipe(s->res, RES_BYTES);
        s->have = false;
        s->busy = false;
    }
}

lv_obj_t *qrscan_create(lv_obj_t *parent, qrscan_cb_t cb, void *arg)
{
    if (s_scan || s_left) {
        return NULL;
    }
    scan_t *s = heap_caps_calloc(1, sizeof(*s), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s) {
        return NULL;
    }
    s->cb = cb;
    s->arg = arg;
    s->prev[0] = big(PREV_BYTES);
    s->prev[1] = big(PREV_BYTES);
    s->grey = big(GREY_BYTES);
    s->res = big(RES_BYTES);
    s->cam_stack = heap_caps_calloc(1, CAM_STACK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s->dec_stack = big(DEC_STACK);
    s->cam_tcb = heap_caps_calloc(1, sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s->dec_tcb = heap_caps_calloc(1, sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s->prev[0] || !s->prev[1] || !s->grey || !s->res || !s->cam_stack || !s->dec_stack || !s->cam_tcb || !s->dec_tcb) {
        ESP_LOGW(TAG, "no memory");
        free_all(s);
        return NULL;
    }
    for (int i = 0; i < 2; i++) {
        s->dsc[i] = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = QRSCAN_W,
                                                .h = QRSCAN_H, .stride = QRSCAN_W * 2},
                                     .data_size = (uint32_t)QRSCAN_W * QRSCAN_H * 2, .data = (const uint8_t *)s->prev[i]};
    }
    uint32_t opens = qrscan_stats.opens;
    qrscan_stats = (qrscan_stats_t){.opens = opens + 1};

    s->view = lv_obj_create(parent);
    lv_obj_remove_style_all(s->view);
    lv_obj_set_size(s->view, QRSCAN_W, QRSCAN_H);
    lv_obj_set_style_bg_opa(s->view, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s->view, lv_color_black(), 0);
    lv_obj_remove_flag(s->view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s->view, LV_OBJ_FLAG_CLICKABLE);
    s->img = lv_image_create(s->view);
    lv_obj_add_flag(s->img, LV_OBJ_FLAG_HIDDEN);
    s->note = gfx_label(s->view, "Starting the camera...", GFX_F_MD, GFX_C_MUTED);
    lv_obj_center(s->note);
    gfx_private_area(s->view);
    lv_obj_add_event_cb(s->view, on_deleted, LV_EVENT_DELETE, s);

    s_scan = s;
    s_gen++;
    s->timer = lv_timer_create(on_timer, 30, s);
    if (!s_old) {
        start(s);
    }
    return s->view;
}

void qrscan_stop(void)
{
    if (s_scan) {
        end(s_scan);
    }
}

bool qrscan_running(void) { return s_scan != NULL; }

bool qrscan_camera_off(uint32_t ms)
{
    if (s_scan) {
        return !s_scan->cam;
    }
    scan_t *s = s_old;
    if (s && s->cam && !s->cam_over) {
        s->cam_over = xSemaphoreTake(s->cam_end, pdMS_TO_TICKS(ms)) == pdTRUE;
    }
    return !s || !s->cam || s->cam_over;
}

static void leave(scan_t *s)
{
    if (!s) {
        return;
    }
    s->stop = true;
    bool idle = !s->dec || s->dec_over;
    if (!idle) {
        xTaskNotifyGive(s->dec);
        wipe_buffers(s);
        idle = xSemaphoreTake(s->dec_end, pdMS_TO_TICKS(1000)) == pdTRUE;
        s->dec_over = idle;                 /* for reap(), which still runs until the restart */
    }
    wipe_buffers(s);
    /* The task still runs for a moment after it has said that it is at its end: its stack may go once it sleeps, not before */
    for (int i = 0; i < 50 && idle && s->dec && eTaskGetState(s->dec) != eSuspended; i++) {
        vTaskDelay(1);
    }
    if (idle && s->dec && eTaskGetState(s->dec) == eSuspended) {
        wipe(s->dec_stack, DEC_STACK);      /* the restart comes before anybody wakes it */
    }
}

void qrscan_exit(void)
{
    /* Not for ever: a UI task that waits for this exit itself (sapp_core's first_to_leave()) keeps the lock. It frees nothing then. */
    bool held = gfx_lock_timeout(2000);
    s_left = true;
    leave(s_scan);
    leave(s_old);
    if (held) {
        gfx_unlock();
    }
}
