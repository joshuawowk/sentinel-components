/*
 * gfx_lock() (gfx_lock.c) on the real FreeRTOS kernel, its port for POSIX systems: one core, 1 ms ticks. (The Tab5 has
 * two cores; what the second one changes is checked on the device.)
 *
 * Issue 184: the UI task (5) draws slow frames with 2 ms between them, a drawing task (4) takes the lock for each of its
 * pictures and does not pause, the console (3) asks for the lock now and then. The same with a plain mutex, as gfx_lock()
 * was until v0.36.0, shows that the test can see the fault.
 *
 * And as seen in Room Sentry: a camera task (5) that computes for most of the time and hardly holds the lock. The console is
 * then the only one that waits. It is given the lock, but gets no time on the core before the UI takes it again. On the
 * Tab5 that takes a console tied to the UI's core, which its first use of floating point can do.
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
static unsigned s_hold, s_work;         /* the drawing task's times with and without the lock */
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
        busy(s_hold);
        give();
        busy(s_work);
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

static void run(const char *name, unsigned ms, unsigned prio, unsigned hold, unsigned work)
{
    s_hold = hold;
    s_work = work;
    s_stop = false;
    s_frames = s_pics = s_cmds = 0;
    s_worst = s_asked = 0;
    s_live = 3;
    xTaskCreate(ui, "ui", 16384, NULL, 5, NULL);
    xTaskCreate(drawing, "draw", 16384, NULL, prio, NULL);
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

/* A task on its way out, at the console's priority, while the UI and the drawing task go on: how often it got the lock. */
static volatile int s_out_got, s_out_done;
static volatile TickType_t s_out_worst;
static void way_out(void *a)
{
    (void)a;
    for (int i = 0; i < 6; i++) {
        TickType_t t = xTaskGetTickCount();
        bool got = gfx_priv_lock_last(500);
        t = xTaskGetTickCount() - t;
        s_out_worst = t > s_out_worst ? t : s_out_worst;
        s_out_got += got;
        if (got) {
            gfx_unlock();
        }
        vTaskDelay(30);
    }
    s_out_done = 1;
    vTaskDelete(NULL);
}

/* Asks with a short limit again and again, above everybody else, and hardly ever gets the lock. */
static void impatient(void *a)
{
    (void)a;
    while (!s_stop) {
        if (gfx_lock_timeout(5)) {
            gfx_unlock();
        }
        vTaskDelay(5);
    }
    s_live--;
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

    SemaphoreHandle_t plain = s_plain = xSemaphoreCreateRecursiveMutex();
    run("drawing task, plain mutex (v0.36.0)", 3000, 4, 8, 5);
    CHECK(s_worst > 1000);                  /* the fault is there */
    s_plain = NULL;
    run("drawing task, gfx_lock()", 3000, 4, 8, 5);
    CHECK(s_worst < 250);                   /* one frame of the UI and one picture, with room for a slow PC */
    CHECK(s_cmds > 10 && s_frames > 25 && s_pics > 25);
    s_plain = plain;
    run("camera task, plain mutex (v0.36.0)", 3000, 5, 1, 18);
    CHECK(s_worst > 1000);
    s_plain = NULL;
    run("camera task, gfx_lock()", 3000, 5, 1, 18);
    CHECK(s_worst < 250);
    CHECK(s_cmds > 10 && s_frames > 25 && s_pics > 25);

    /* The way out. */
    s_stop = false;
    s_hold = 8;
    s_work = 5;
    s_live = 2;
    xTaskCreate(ui, "ui", 16384, NULL, 5, NULL);
    xTaskCreate(drawing, "draw", 16384, NULL, 4, NULL);
    vTaskDelay(100);
    xTaskCreate(way_out, "way out", 16384, NULL, 3, NULL);
    while (!s_out_done) {
        vTaskDelay(20);
    }
    s_stop = true;
    while (s_live) {
        vTaskDelay(5);
    }
    printf("way out: got the lock %d of 6 times, longest wait %u ms\n", s_out_got, (unsigned)s_out_worst);
    CHECK(s_out_got == 6 && s_out_worst < 250);

    /* Short limits do not make a waiting task one that is not coming. */
    hold(400);
    xTaskCreate(waiter, "waiter", 16384, NULL, 3, NULL);
    vTaskDelay(5);
    s_stop = false;
    s_live = 1;
    xTaskCreate(impatient, "impatient", 16384, NULL, 6, NULL);
    vTaskDelay(300);
    CHECK(gfx_priv_lock_wanted());          /* the waiter still counts */
    s_stop = true;
    vTaskDelay(200);
    CHECK(!s_live && !s_holder && !gfx_priv_lock_wanted());

    /* More tasks deleted while they wait than there are places: they cost time once, and the order works as before. */
    hold(100);
    for (int i = 0; i < 14; i++) {
        xTaskCreate(waiter, "waiter", 16384, NULL, 3, &w);
        vTaskDelay(2);
        vTaskDelete(w);
    }
    vTaskDelay(150);
    t = xTaskGetTickCount();
    for (int i = 0; i < 20; i++) {
        gfx_lock();
        gfx_unlock();
    }
    printf("14 deleted waiters cost %u ms in all\n", (unsigned)(xTaskGetTickCount() - t));
    CHECK(xTaskGetTickCount() - t < 3000);
    run("after 14 deleted waiters, gfx_lock()", 3000, 4, 8, 5);
    CHECK(s_worst < 250 && s_cmds > 10);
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
