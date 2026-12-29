/*
 * One question to the ESP32-C6 at a time, and each task gets the answer to its own.
 *
 * esp_hosted 2.12.13 lets several tasks wait for an answer, each on its own semaphore, but hands all answers through one
 * queue (rpc_core.c, get_response()): the task that wakes first takes the first answer, whoever asked for it. It then
 * reads one kind of answer as another, and crashes when that has a pointer in it. An answer that comes after its task
 * gave up stays in the queue, and from then on every question gets the answer to the one before.
 *
 * So the two functions around a question are wrapped at link time (CMakeLists.txt): the next question goes out when the
 * one before has its answer, and answers with another number are dropped. The managed component stays unmodified.
 * Questions with a callback don't use that queue and pass as they are.
 *
 * Tasks get their turn in the order they asked. A mutex would not do: a task of higher priority that asks on and on
 * takes it again each time before the others run, and with a C6 that no longer answers they would wait without end.
 * The C6 itself works on one question at a time (its pserial_task), so little is lost. The library gives a question 5 s, the
 * start of Wi-Fi 10, an update of the C6 15 and a scan 30.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_hosted_os_abstraction.h"
#include "rpc_core.h"
#include "net_rpc.h"

static const char *TAG = "net_rpc";

int __real_rpc_send_req(ctrl_cmd_t *req);
ctrl_cmd_t *__real_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req);
int __wrap_rpc_send_req(ctrl_cmd_t *req);
ctrl_cmd_t *__wrap_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req);

typedef struct waiter {
    struct waiter *next;
    bool turn;
    StaticSemaphore_t mem;
    SemaphoreHandle_t sem;
} waiter_t;
static waiter_t *s_first;               /* who waits, in the order they came */
static bool s_busy;                     /* somebody has the turn */
static TaskHandle_t s_last;             /* the app leaves: only this task may still ask */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int (*s_dequeue)(void *q, void *item, int timeout);
static volatile TaskHandle_t s_waits;   /* the task that waits for an answer, and its question's number */
static volatile uint32_t s_uid;

/* In the library's place for taking an answer. Ours is in the queue before we are woken, so this does not wait long. */
static int take_ours(void *q, void *item, int timeout)
{
    int r = s_dequeue(q, item, timeout);
    if (xTaskGetCurrentTaskHandle() != s_waits) {
        return r;                       /* some other queue of the library, in another task */
    }
    while (r == 0) {
        esp_queue_elem_t *e = item;
        ctrl_cmd_t *c = e->buf;
        if (!c || !e->buf_len || c->uid == s_uid) {
            break;
        }
        ESP_LOGW(TAG, "dropped a late answer (0x%x)", (unsigned)c->msg_id);
        if (c->app_free_buff_func && c->app_free_buff_hdl) {
            c->app_free_buff_func(c->app_free_buff_hdl);
        }
        g_h.funcs->_h_free(c);
        e->buf = NULL;
        e->buf_len = 0;
        r = s_dequeue(q, item, timeout);
    }
    return r;
}

/* False when the turn did not come in time. */
static bool turn_take(TickType_t ticks)
{
    waiter_t w = {0};
    w.sem = xSemaphoreCreateBinaryStatic(&w.mem);
    portENTER_CRITICAL(&s_mux);
    if (!s_dequeue) {
        s_dequeue = g_h.funcs->_h_dequeue_item;
        g_h.funcs->_h_dequeue_item = take_ours;
    }
    bool mine = !s_busy;
    if (mine) {
        s_busy = true;
    } else {
        waiter_t **p = &s_first;
        while (*p) {
            p = &(*p)->next;
        }
        *p = &w;
    }
    portEXIT_CRITICAL(&s_mux);
    if (mine || xSemaphoreTake(w.sem, ticks) == pdTRUE) {
        return true;
    }
    portENTER_CRITICAL(&s_mux);
    mine = w.turn;                      /* it came just now */
    for (waiter_t **p = &s_first; !mine && *p; p = &(*p)->next) {
        if (*p == &w) {
            *p = w.next;
            break;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    if (mine) {
        xSemaphoreTake(w.sem, portMAX_DELAY);
    }
    return mine;
}

static void turn_give(void)
{
    portENTER_CRITICAL(&s_mux);
    waiter_t *w = s_first;
    SemaphoreHandle_t sem = NULL;
    if (w) {
        s_first = w->next;
        w->turn = true;
        sem = w->sem;
    } else {
        s_busy = false;
    }
    portEXIT_CRITICAL(&s_mux);
    if (sem) {
        xSemaphoreGive(sem);
    }
}

bool net_rpc_last(uint32_t ms)
{
    portENTER_CRITICAL(&s_mux);
    s_last = xTaskGetCurrentTaskHandle();
    portEXIT_CRITICAL(&s_mux);
    if (!turn_take(pdMS_TO_TICKS(ms))) {
        return false;
    }
    turn_give();
    return true;
}

int __wrap_rpc_send_req(ctrl_cmd_t *req)
{
    if (!req || req->rpc_rsp_cb) {
        return __real_rpc_send_req(req);
    }
    turn_take(portMAX_DELAY);
    if (s_last && s_last != xTaskGetCurrentTaskHandle()) {
        turn_give();
        if (req->app_free_buff_func && req->app_free_buff_hdl) {        /* as the library does when it can't send */
            req->app_free_buff_func(req->app_free_buff_hdl);
        }
        g_h.funcs->_h_free(req);
        return FAILURE;
    }
    int r = __real_rpc_send_req(req);   /* on failure it has freed req, and nobody waits */
    if (r != SUCCESS) {
        turn_give();
    }
    return r;
}

ctrl_cmd_t *__wrap_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req)
{
    s_uid = req->uid;
    s_waits = xTaskGetCurrentTaskHandle();
    ctrl_cmd_t *resp = __real_rpc_wait_and_parse_sync_resp(req);
    s_waits = NULL;
    turn_give();
    return resp;
}
