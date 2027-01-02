/*
 * sapp_qrscan/qrscan.c with threads in place of its two tasks: the scan ended at every kind of moment, by Cancel (the object is deleted),
 * by the app's exit, and by both. The camera and the decoder are replaced and take random times. Watched: a task that is notified
 * or used after it was deleted, memory that is used after it was freed (ASan), and that every buffer is zero when it is freed.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define READ_MS 150
const char *esp_err_to_name(int e);
#include "../../sapp_qrscan/qrscan.c"
#include "t.h"

/* ---- time, chance ---- */
int64_t esp_timer_get_time(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000LL + t.tv_nsec / 1000; }
const char *esp_err_to_name(int e) { (void)e; return "?"; }
static atomic_uint rnd_s = 1;
static unsigned rnd(unsigned n) { unsigned x = atomic_fetch_add(&rnd_s, 0x9E3779B9u); x ^= x >> 16; x *= 0x45d9f3bu; x ^= x >> 16; return x % n; }
static void nap(unsigned us) { usleep(us ? rnd(us) : 0); }

/* ---- tasks ---- */
struct sim_task { struct sim_task *next; pthread_t th; void (*fn)(void *); void *arg; int notes; bool asleep, deleted; };
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv;
static __thread struct sim_task *me;
static atomic_uint linger = 300;
static atomic_int wrong;        /* a call with a task that isn't there: on the Tab5 an assertion, or worse */
static void *body(void *a) { me = a; me->fn(me->arg); return NULL; }
static bool wait_until(int64_t end)
{
    struct timespec t = {.tv_sec = end / 1000000, .tv_nsec = end % 1000000 * 1000};
    return pthread_cond_timedwait(&cv, &mx, &t) == 0;
}
TaskHandle_t xTaskCreateStaticPinnedToCore(void (*fn)(void *), const char *name, uint32_t depth, void *arg, int prio, StackType_t *stack, StaticTask_t *tcb, int core)
{
    (void)name; (void)depth; (void)prio; (void)stack; (void)tcb; (void)core;
    struct sim_task *t = calloc(1, sizeof(*t));         /* never freed: a late call is counted, not a crash of the test */
    static struct sim_task *all;                        /* so that ASan does not call it a leak */
    t->next = all; all = t;
    t->fn = fn; t->arg = arg;
    pthread_create(&t->th, NULL, body, t);
    return t;
}
void vTaskDelete(TaskHandle_t t)
{
    pthread_mutex_lock(&mx);
    if (!t || t->deleted || !t->asleep) wrong++;
    t->deleted = true;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&mx);
    pthread_join(t->th, NULL);
}
void vTaskSuspend(TaskHandle_t t)
{
    (void)t;
    nap(linger);                                        /* it still runs for a moment after its last semaphore */
    pthread_mutex_lock(&mx);
    me->asleep = true;
    while (!me->deleted) pthread_cond_wait(&cv, &mx);
    pthread_mutex_unlock(&mx);
    pthread_exit(NULL);
}
void vTaskDelay(TickType_t t) { usleep(t * 3000); }
eTaskState eTaskGetState(TaskHandle_t t) { pthread_mutex_lock(&mx); eTaskState s = t->asleep ? eSuspended : eRunning; wrong += t->deleted; pthread_mutex_unlock(&mx); return s; }
void xTaskNotifyGive(TaskHandle_t t)
{
    pthread_mutex_lock(&mx);
    if (!t || t->deleted) wrong++; else t->notes++;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&mx);
}
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t t)
{
    (void)clear; (void)t;
    pthread_mutex_lock(&mx);
    while (!me->notes) pthread_cond_wait(&cv, &mx);
    me->notes = 0;
    pthread_mutex_unlock(&mx);
    return 1;
}
uint32_t uxTaskGetStackHighWaterMark(TaskHandle_t t) { (void)t; return 1000; }
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *b) { b->given = 0; return b; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { pthread_mutex_lock(&mx); s->given = 1; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mx); return pdTRUE; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ms)
{
    int64_t end = esp_timer_get_time() + ms * 1000LL;
    pthread_mutex_lock(&mx);
    while (!s->given && ms && wait_until(end)) { }
    int got = s->given;
    s->given = 0;
    pthread_mutex_unlock(&mx);
    return got;
}

/* ---- memory: everything but the small blocks must be zero when it is freed ---- */
static atomic_int blocks, unwiped;
void *heap_caps_aligned_alloc(size_t align, size_t n, int caps) { (void)align; (void)caps; size_t *p = malloc(n + 64); *p = n; blocks++; return (char *)p + 64; }
void *heap_caps_calloc(size_t n, size_t size, int caps) { char *p = heap_caps_aligned_alloc(0, n * size, caps); memset(p, 0, n * size); return p; }
void heap_caps_free(void *q)
{
    if (!q) return;
    char *p = q;
    size_t n = *(size_t *)(p - 64);
    for (size_t i = 0; n > sizeof(scan_t) && i < n; i++) if (p[i]) { unwiped++; break; }
    blocks--;
    free(p - 64);
}

/* ---- the camera, the decoder, the screen's lock ---- */
static atomic_bool cam_held, cam_waits, cam_on, dec_reads, dec_deaf;
static atomic_int code_in_sight, read_us = 3000, asked;
static uint8_t px[1280 * 720 * 2];
esp_err_t camera_open(camera_pixfmt_t f) { (void)f; nap(3000); cam_on = true; return ESP_OK; }
void camera_close(void) { nap(3000); cam_on = false; }
void camera_set_private(bool on) { (void)on; }
bool camera_get(camera_frame_t *f, uint32_t ms)
{
    (void)ms;
    cam_waits = true;
    while (cam_held) usleep(200);
    cam_waits = false;
    nap(3000);
    *f = (camera_frame_t){.data = px, .width = 1280, .height = 720, .stride = 2560, .fmt = CAMERA_RGB565};
    return true;
}
void camera_put(camera_frame_t *f) { (void)f; }
bool camera_to_grey(const camera_frame_t *f, int div, uint8_t *out) { (void)f; (void)div; memset(out, 0x55, 1000); return true; }
int scan_grey(const uint8_t *g, int w, int h, int stride, const scan_opts_t *o, scan_result_t *out, int max)
{
    (void)g; (void)w; (void)h; (void)stride; (void)max;
    dec_reads = true;
    int64_t end = esp_timer_get_time() + (read_us < 0 ? 2000000 : 1 + rnd((unsigned)read_us));
    while (esp_timer_get_time() < end) {
        usleep(200);
        asked++;
        if (!dec_deaf && o->give_up && o->give_up(o->give_up_arg)) break;
    }
    if (code_in_sight) { strcpy(out[0].text, "a secret"); strcpy(out[0].format, "QR Code"); }
    dec_reads = false;
    return code_in_sight ? 1 : 0;
}
static pthread_mutex_t ui_mx;
void gfx_lock(void) { pthread_mutex_lock(&ui_mx); }
bool gfx_lock_timeout(uint32_t ms)
{
    for (; pthread_mutex_trylock(&ui_mx); ms--) { if (!ms) return false; usleep(1000); }
    return true;
}
void gfx_unlock(void) { pthread_mutex_unlock(&ui_mx); }
void gfx_private_area(lv_obj_t *o) { (void)o; }

/* ---- the UI task is the test itself ---- */
static uint32_t tick(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) { (void)a; (void)p; lv_display_flush_ready(d); }
static void ui_round(void) { gfx_lock(); lv_timer_handler(); gfx_unlock(); usleep(500); }
static void ui(int ms) { for (int64_t e = esp_timer_get_time() + ms * 1000LL; esp_timer_get_time() < e;) ui_round(); }
static bool ui_until_over(int ms) { for (int64_t e = esp_timer_get_time() + ms * 1000LL; s_old && esp_timer_get_time() < e;) ui_round(); return !s_old; }
static int calls, take_it;
static bool on_codes(const scan_result_t *c, int n, void *arg) { (void)arg; calls++; CHECK(n == 1 && !strcmp(c[0].text, "a secret")); return take_it; }
static lv_obj_t *open_scan(void) { gfx_lock(); lv_obj_t *o = qrscan_create(lv_screen_active(), on_codes, NULL); gfx_unlock(); CHECK(o); return o; }
static void cancel(lv_obj_t *o) { gfx_lock(); lv_obj_delete(o); gfx_unlock(); }
static void *exit_body(void *a) { usleep(*(unsigned *)a); qrscan_exit(); return NULL; }
static void until(atomic_bool *what) { for (int i = 0; i < 20000 && !*what; i++) { if (i % 10) usleep(100); else ui_round(); } CHECK(*what); }
/* The exit is followed by a restart; here the same scan_t's are cleared away as after a Cancel */
static void restart(void) { gfx_lock(); if (s_scan) { s_scan->stop = false; qrscan_stop(); } gfx_unlock(); CHECK(ui_until_over(3000)); s_left = false; }

int main(void)
{
    pthread_condattr_t ca; pthread_condattr_init(&ca); pthread_condattr_setclock(&ca, CLOCK_MONOTONIC); pthread_cond_init(&cv, &ca);
    pthread_mutexattr_t ma; pthread_mutexattr_init(&ma); pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(&ui_mx, &ma);
    lv_init();
    lv_tick_set_cb(tick);
    static uint8_t band[1280 * 40 * 2];
    lv_display_t *d = lv_display_create(1280, 720);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, band, NULL, sizeof(band), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush);
    int start_blocks = blocks;

    /* codes come again and again, until the app has what it wants */
    code_in_sight = 1;
    lv_obj_t *o = open_scan();
    for (int i = 0; i < 400 && calls < 3; i++) ui(5);
    CHECK(calls >= 3 && qrscan_running());
    take_it = 1;
    for (int i = 0; i < 400 && qrscan_running(); i++) ui(5);
    CHECK(!qrscan_running() && ui_until_over(3000));
    take_it = 0;
    cancel(o);
    CHECK(blocks == start_blocks && !cam_on);

    /* Cancel while the camera's task waits for a frame: the frame comes after the decoder would have been gone */
    cam_held = true;
    o = open_scan();
    until(&cam_waits);
    cancel(o);
    ui(100);
    cam_held = false;
    CHECK(ui_until_over(3000) && !wrong);
    CHECK(blocks == start_blocks);

    /* Cancel in the middle of a read: what is found is thrown away, and the reading ends early */
    for (int deaf = 0; deaf < 2; deaf++) {
        dec_deaf = deaf;
        read_us = deaf ? 60000 : -1;
        o = open_scan();
        until(&dec_reads);
        calls = 0;
        cancel(o);
        CHECK(ui_until_over(deaf ? 3000 : 120) && !calls && qrscan_stats.discarded == 1);
        if (!deaf) CHECK(qrscan_stats.given_up == 1);
    }
    dec_deaf = false;

    /* a picture that takes too long is given up, and the scan goes on */
    code_in_sight = 0;
    read_us = -1;
    o = open_scan();
    ui(600);
    CHECK(qrscan_stats.given_up >= 2 && qrscan_stats.read_max_ms >= READ_MS && qrscan_stats.read_max_ms < READ_MS + 100 && qrscan_running());
    cancel(o);
    CHECK(ui_until_over(3000));

    /* the app leaves while a Cancel is not over yet: the timer must not free what the exit still looks at */
    code_in_sight = 1;
    read_us = 20000;
    dec_deaf = true;
    linger = 30000;
    for (int i = 0; i < 60; i++) {
        o = open_scan();
        until(&dec_reads);
        cancel(o);
        unsigned us = rnd(25000);
        pthread_t t;
        pthread_create(&t, NULL, exit_body, &us);
        ui(40);
        pthread_join(t, NULL);
        gfx_lock();
        CHECK(!qrscan_create(lv_screen_active(), on_codes, NULL));      /* none any more */
        gfx_unlock();
        restart();
    }
    CHECK(!wrong && blocks == start_blocks);

    linger = 300;

    /* any moment, any order */
    for (int i = 0; i < 300; i++) {
        dec_deaf = rnd(2);
        code_in_sight = (int)rnd(2);
        read_us = rnd(3) ? 2000 : 15000;
        o = open_scan();
        ui((int)rnd(25));
        unsigned how = rnd(4), us = rnd(4000);
        pthread_t t;
        if (how == 3) pthread_create(&t, NULL, exit_body, &us);
        if (how == 1) { gfx_lock(); qrscan_stop(); gfx_unlock(); ui((int)rnd(3)); }
        if (how != 3 || rnd(2)) cancel(o);
        if (how == 2 && rnd(2)) { lv_obj_t *p = open_scan(); ui((int)rnd(20)); cancel(p); }     /* the next one waits for the first */
        if (how == 3) {
            ui((int)rnd(20));
            pthread_join(t, NULL);
            restart();
            gfx_lock(); lv_obj_clean(lv_screen_active()); gfx_unlock();
        }
        CHECK(ui_until_over(3000));
    }
    CHECK(!wrong && blocks == start_blocks && !cam_on);
    CHECK(!unwiped);
    printf("test_qrscan: %d calls with a task that was not there, %d blocks freed with something in them\n", wrong, unwiped);
    return DONE();
}
