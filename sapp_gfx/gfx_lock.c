/*
 * gfx_lock(): one recursive mutex around LVGL, handed out in the order it was asked for.
 *
 * A FreeRTOS mutex alone is not enough (issue 184). Giving it wakes the waiting task with the highest priority, and does
 * not hand it over: whoever runs first takes it. With a page redrawn every frame the UI task (5) and a drawing task (4)
 * then pass it to each other, and the console (3) waits for as long as they go on: 31 s were seen.
 *
 * One waiting task is enough for that, if it shares its core with the UI and another busy task: it is given the lock, but
 * gets no time to take it before the UI does.
 *
 * So a task that asks while others already wait lets those go first, until they really have the lock and not only the
 * right to it. It sleeps meanwhile, which also gives them the core. It does not wait on the mutex then, so its priority is not lent to the task that holds it; that is one reason for
 * the limit, TURN_MS. After it the task waits on the mutex as before, where priority decides. With one task
 * waiting at most nothing is different from the plain mutex.
 *
 * Host test on the real kernel: tests/host/test_gfx_lock.c.
 */
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gfx_lock.h"

/* Longer than a slow frame (155 ms seen), so that a task waiting behind one still gets its turn. */
#define TURN_MS 250
#define LAST_MS 1000        /* behind a task on its way out (gfx_priv_lock_last()), which waits for less than that */
#define WAITERS 12          /* tasks waiting at once; one more lets the others go first, but nobody waits for it */
/* So often others waited a whole turn for a task and the lock was free at the end: it is not coming (deleted while it
 * waited). Nobody waits for it any more, and its place can be taken. */
#define PASSED_MAX 8

/* The lock exists before anything can ask for it: the console starts before the display
 * does, and stays up when the panel is not found. */
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;   /* everything below */
static struct {
    uint32_t ticket;        /* 0: free */
    uint8_t passed;
} s_wait[WAITERS];
static uint32_t s_ticket;
static uint8_t s_last;      /* tasks in gfx_priv_lock_last() */

void gfx_early_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateRecursiveMutexStatic(&s_lock_buf);
    }
}

/* A task that asked before `ticket` still waits. `pass`: and it is not waited for any longer. */
static bool elders(uint32_t ticket, bool pass)
{
    bool any = false;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < WAITERS; i++) {
        if (s_wait[i].ticket && (int32_t)(ticket - s_wait[i].ticket) > 0 && s_wait[i].passed < PASSED_MAX) {
            any = true;
            s_wait[i].passed += pass;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    return any;
}

static bool last_waits(void) { return __atomic_load_n(&s_last, __ATOMIC_RELAXED) != 0; }

bool gfx_priv_lock_wanted(void)
{
    portENTER_CRITICAL(&s_mux);
    uint32_t next = s_ticket + 1;
    portEXIT_CRITICAL(&s_mux);
    return last_waits() || elders(next, false);
}

static bool lock_take(TickType_t ticks)
{
    if (xSemaphoreGetMutexHolder(s_lock) == xTaskGetCurrentTaskHandle()) {
        return xSemaphoreTakeRecursive(s_lock, 0) == pdTRUE;
    }
    if (!ticks) {
        return !last_waits() && xSemaphoreTakeRecursive(s_lock, 0) == pdTRUE;
    }
    if (!gfx_priv_lock_wanted() && xSemaphoreTakeRecursive(s_lock, 0) == pdTRUE) {
        return true;
    }
    int slot = -1;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < WAITERS; i++) {         /* a free place, else that of a task that is not coming */
        if (!s_wait[i].ticket) {
            slot = i;
            break;
        }
        if (slot < 0 && s_wait[i].passed >= PASSED_MAX) {
            slot = i;
        }
    }
    s_ticket += s_ticket == UINT32_MAX ? 2 : 1;     /* never 0 */
    uint32_t ticket = s_ticket;
    if (slot >= 0) {
        s_wait[slot].ticket = ticket;
        s_wait[slot].passed = 0;
    }
    portEXIT_CRITICAL(&s_mux);

    TickType_t t0 = xTaskGetTickCount(), gone = 0;
    while (gone < ticks) {
        bool last = last_waits();
        if (!last && !elders(ticket, false)) {
            break;
        }
        if (gone >= pdMS_TO_TICKS(last ? LAST_MS : TURN_MS)) {
            if (!last && !xSemaphoreGetMutexHolder(s_lock)) {
                elders(ticket, true);
            }
            break;
        }
        vTaskDelay(1);
        gone = xTaskGetTickCount() - t0;
    }
    TickType_t left = ticks == portMAX_DELAY ? portMAX_DELAY : ticks > gone ? ticks - gone : 0;
    bool got = xSemaphoreTakeRecursive(s_lock, left) == pdTRUE;
    if (slot >= 0) {
        portENTER_CRITICAL(&s_mux);
        if (s_wait[slot].ticket == ticket) {    /* else it was given up on, and the place is another's now */
            s_wait[slot].ticket = 0;
        }
        portEXIT_CRITICAL(&s_mux);
    }
    return got;
}

void gfx_lock(void) { lock_take(portMAX_DELAY); }
bool gfx_lock_timeout(uint32_t ms) { return lock_take(pdMS_TO_TICKS(ms)); }
void gfx_unlock(void) { xSemaphoreGiveRecursive(s_lock); }

/* For good, on the way out: before every other task, whatever its priority. Those that ask from now on let it go first; at
 * most the ones that wait on the mutex already, one or two, have their turn before it. */
bool gfx_priv_lock_last(uint32_t ms)
{
    __atomic_fetch_add(&s_last, 1, __ATOMIC_RELAXED);
    bool got = xSemaphoreTakeRecursive(s_lock, pdMS_TO_TICKS(ms)) == pdTRUE;
    __atomic_fetch_sub(&s_last, 1, __ATOMIC_RELAXED);
    return got;
}
