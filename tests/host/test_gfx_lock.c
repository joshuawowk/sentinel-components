/*
 * gfx_lock() (gfx_lock.c) on the real FreeRTOS kernel, its port for POSIX systems: one core, 1 ms ticks. (The Tab5 has
 * two cores; what the second one changes is checked on the device.)
 *
 * Issue 184: the UI task (5) draws slow frames with 2 ms between them, a drawing task (4) takes the lock for each of its
 * pictures and does not pause, the console (3) asks for the lock now and then. The same with a plain mutex, as gfx_lock()
 * was until v0.36.0, shows that the test can see the fault.
 */
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gfx_lock.h"
#include "t.h"

static SemaphoreHandle_t s_plain;       /* set: the old lock */
static void take(void) { s_plain ? (void)xSemaphoreTakeRecursive(s_plain, portMAX_DELAY) : gfx_lock(); }
static void give(void) { s_plain ? (void)xSemaphoreGiveRecursive(s_plain) : gfx_unlock(); }

static volatile bool s_stop;
static volatile unsigned s_frames, s_pics, s_cmds, s_live;
static volatile TickType_t s_worst, s_asked;    /* the console's longest wait; when it asked, 0: it does not wait */

/* On the CPU for `ms`. */
static void busy(unsigned ms)
{
    for (TickType_t t = xTaskGetTickCount(); xTaskGetTickCount() - t < ms;) {
    }
}

static void ui(void *a)
{
    (void)a;
    for (; !s_stop; s_frames++) {
        take();
        busy(20);
        vTaskDelay(20);         /* waits for the accelerator and the panel, with the lock held: the others run, and ask */
        give();
        vTaskDelay(2);
    }
    s_live--;
    vTaskDelete(NULL);
}

static void drawing(void *a)
{
    (void)a;
    for (; !s_stop; s_pics++) {
        take();
        busy(8);
        give();
        busy(5);
    }
    s_live--;
    vTaskDelete(NULL);
}

static void console(void *a)
{
    (void)a;
    for (; !s_stop; s_cmds++) {
        s_asked = xTaskGetTickCount();
        take();
        TickType_t w = xTaskGetTickCount() - s_asked;
        s_asked = 0;
        give();
        s_worst = w > s_worst ? w : s_worst;
        vTaskDelay(20);
    }
    s_live--;
    vTaskDelete(NULL);
}

static void run(const char *name, unsigned ms)
{
    s_stop = false;
    s_frames = s_pics = s_cmds = 0;
    s_worst = s_asked = 0;
    s_live = 3;
    xTaskCreate(ui, "ui", 16384, NULL, 5, NULL);
    xTaskCreate(drawing, "draw", 16384, NULL, 4, NULL);
    xTaskCreate(console, "console", 16384, NULL, 3, NULL);
    vTaskDelay(ms);
    if (s_asked && xTaskGetTickCount() - s_asked > s_worst) {
        s_worst = xTaskGetTickCount() - s_asked;
    }
    s_stop = true;
    printf("%s: %u ms, UI frames %u, pictures %u, commands %u, longest wait of the console %u ms\n", name, ms, s_frames,
           s_pics, s_cmds, (unsigned)s_worst);
    while (s_live) {
        vTaskDelay(5);
    }
}

static TaskHandle_t s_holder;
static void holder(void *a)
{
    gfx_lock();
    vTaskDelay((TickType_t)(uintptr_t)a);
    gfx_unlock();
    s_holder = NULL;
    vTaskDelete(NULL);
}
static void hold(unsigned ms)
{
    xTaskCreate(holder, "holder", 16384, (void *)(uintptr_t)ms, 9, &s_holder);
}
static void waiter(void *a)
{
    (void)a;
    gfx_lock();
    gfx_unlock();
    vTaskDelete(NULL);
}

static void tests(void *a)
{
    (void)a;
    gfx_early_init();
    /* Recursive, and nobody waits. */
    gfx_lock();
    CHECK(gfx_lock_timeout(0));
    gfx_unlock();
    gfx_unlock();
    CHECK(!gfx_priv_lock_wanted());

    /* A timeout is kept, with and without another task waiting first; what is left behind is nothing. */
    hold(120);
    TickType_t t = xTaskGetTickCount();
    CHECK(!gfx_lock_timeout(0) && !gfx_lock_timeout(50));
    CHECK(xTaskGetTickCount() - t >= 50 && xTaskGetTickCount() - t < 100);
    CHECK(!gfx_priv_lock_wanted());
    xTaskCreate(waiter, "waiter", 16384, NULL, 3, NULL);
    vTaskDelay(5);
    CHECK(gfx_priv_lock_wanted());
    t = xTaskGetTickCount();
    CHECK(!gfx_lock_timeout(20));
    CHECK(xTaskGetTickCount() - t >= 20 && xTaskGetTickCount() - t < 60);
    CHECK(gfx_lock_timeout(1000));
    gfx_unlock();
    CHECK(!gfx_priv_lock_wanted() && !s_holder);

    /* On the way out the lock is taken for good, before the ones that wait longer. */
    hold(60);
    xTaskCreate(waiter, "waiter", 16384, NULL, 3, NULL);
    vTaskDelay(5);
    CHECK(gfx_priv_lock_last(500) && gfx_priv_lock_wanted());
    gfx_unlock();
    vTaskDelay(5);
    CHECK(!gfx_priv_lock_wanted());

    /* A task deleted while it waits holds the others up a few times, not for ever. */
    TaskHandle_t w;
    hold(20);
    xTaskCreate(waiter, "waiter", 16384, NULL, 3, &w);
    vTaskDelay(5);
    vTaskDelete(w);
    vTaskDelay(30);
    t = xTaskGetTickCount();
    for (int i = 0; i < 20; i++) {
        gfx_lock();
        gfx_unlock();
    }
    CHECK(xTaskGetTickCount() - t < 3000);
    CHECK(!gfx_priv_lock_wanted());

    s_plain = xSemaphoreCreateRecursiveMutex();
    run("plain mutex (v0.36.0)", 3000);
    CHECK(s_worst > 1000);                  /* the fault is there */
    s_plain = NULL;
    run("gfx_lock()", 3000);
    CHECK(s_worst < 250);                   /* one frame of the UI and one picture, with room for a slow PC */
    CHECK(s_cmds > 10 && s_frames > 25 && s_pics > 25);
    int r = DONE();
    fflush(NULL);
    _Exit(r);
}

int main(void)
{
    xTaskCreate(tests, "tests", 16384, NULL, 7, NULL);
    vTaskStartScheduler();
    return 1;
}
