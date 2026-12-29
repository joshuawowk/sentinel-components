/*
 * One question to the ESP32-C6 at a time, and each task gets the answer to its own.
 *
 * esp_hosted 2.12.13 lets several tasks wait for an answer, each on its own semaphore, but hands all answers through one
 * queue (rpc_core.c, get_response()): the task that wakes first takes the first answer, whoever asked for it. It then
 * reads one kind of answer as another, and crashes when that has a pointer in it. An answer that comes after its task
 * gave up stays in the queue, and from then on every question gets the answer to the one before.
 *
 * The queue holds three; after three such answers in a row the library's receiving task waits for room for ever, and Wi-Fi
 * is dead until a restart. And a question without an answer gives its caller NULL, which rpc_wifi_ap_get_sta_list() and
 * rpc_wifi_get_ps() read from: one slow answer crashed the app.
 *
 * So the functions around a question are wrapped at link time (CMakeLists.txt), and the library's function for that queue is
 * replaced in its table: the next question goes out when the one before has its answer or was given up, and only the answer to
 * the question under way gets into the queue. Who gets none is given one that says "failed". The managed component stays unmodified. Questions with a callback don't use that
 * queue and pass as they are.
 *
 * Tasks get their turn in the order they asked. A mutex would not do: a task of higher priority that asks on and on
 * takes it again each time before the others run. The C6 itself works on one question at a time (its pserial_task), so
 * little is lost. The library gives a question 5 s, the start of Wi-Fi 10, an update of the C6 15 and a scan 30; who waits
 * longer than 5 s for the turn is told that the question failed, as the library did after that time.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_hosted_os_abstraction.h"
#include "rpc_core.h"
#include "esp_hosted_rpc.h"
#include "net_rpc.h"

static const char *TAG = "net_rpc";

#define TURN_MS 5000

int __real_rpc_core_init(void);
int __real_rpc_core_deinit(void);
int __real_rpc_send_req(ctrl_cmd_t *req);
ctrl_cmd_t *__real_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req);
int __wrap_rpc_core_init(void);
int __wrap_rpc_core_deinit(void);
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
static TickType_t s_since;              /* ... since then */

static void *(*s_create)(uint32_t n, uint32_t size);
static int (*s_queue)(void *q, void *item, int timeout);
static void *volatile s_answers;        /* the library's queue, NULL while it is not running */
static ctrl_cmd_t *volatile s_req;      /* the question about to leave */
static volatile uint32_t s_uid;         /* the number of the one under way, 0 for none, and the kind of its answer */
static volatile int s_kind;

/* What hangs on an answer; the library frees the answer itself. */
static void free_parts(ctrl_cmd_t *c)
{
    if (c->app_free_buff_func && c->app_free_buff_hdl) {
        c->app_free_buff_func(c->app_free_buff_hdl);
    }
#if H_PEER_DATA_TRANSFER
    if (c->msg_id == RPC_ID__Resp_CustomRpc && c->u.custom_rpc.free_func && c->u.custom_rpc.data) {
        c->u.custom_rpc.free_func(c->u.custom_rpc.data);
    }
#endif
}

/* In the library's place for all its queues. */
static int queue_item(void *q, void *item, int timeout)
{
    if (s_req && *(ctrl_cmd_t **)item == s_req) {
        s_kind = s_req->msg_id - RPC_ID__Req_Base + RPC_ID__Resp_Base;
        s_uid = s_req->uid;             /* it leaves now: before anything can answer */
        s_req = NULL;
    } else if (q == s_answers) {
        ctrl_cmd_t *c = ((esp_queue_elem_t *)item)->buf;
        if (!c->uid && c->msg_id == s_kind) {
            c->uid = s_uid;             /* could not be sent. The library forgets the number, and its task would wait in vain */
        }
        if (!s_uid || c->uid != s_uid) {
            ESP_LOGW(TAG, "dropped a late answer (0x%x)", (unsigned)c->msg_id);
            free_parts(c);
            return -1;                  /* the library frees the rest */
        }
        /* Its task takes the first one. What is still in there came just when its own task gave up. */
        for (esp_queue_elem_t old; g_h.funcs->_h_dequeue_item(q, &old, 0) == 0;) {
            free_parts(old.buf);
            g_h.funcs->_h_free(old.buf);
        }
    }
    return s_queue(q, item, timeout);
}

static void *create_queue(uint32_t n, uint32_t size)
{
    void *q = s_create(n, size);
    if (size == sizeof(esp_queue_elem_t)) {
        s_answers = q;                  /* the last of that size: rpc_core_init() */
    }
    return q;
}

int __wrap_rpc_core_init(void)
{
    if (!s_queue) {
        s_queue = g_h.funcs->_h_queue_item;
        g_h.funcs->_h_queue_item = queue_item;
    }
    s_create = g_h.funcs->_h_create_queue;
    g_h.funcs->_h_create_queue = create_queue;
    int r = __real_rpc_core_init();
    g_h.funcs->_h_create_queue = s_create;
    return r;
}

int __wrap_rpc_core_deinit(void)
{
    s_answers = NULL;
    return __real_rpc_core_deinit();
}

/* Its caller frees it like any other. */
static ctrl_cmd_t *failed(int question, int why)
{
    ctrl_cmd_t *c = g_h.funcs->_h_calloc(1, sizeof(*c));
    if (c) {
        c->msg_type = RPC_TYPE__Resp;
        c->msg_id = question - RPC_ID__Req_Base + RPC_ID__Resp_Base;
        c->resp_event_status = why;
    }
    return c;
}

/* False when the turn did not come in time. */
static bool turn_take(TickType_t ticks)
{
    waiter_t w = {0};
    w.sem = xSemaphoreCreateBinaryStatic(&w.mem);
    portENTER_CRITICAL(&s_mux);
    bool mine = !s_busy;
    if (mine) {
        s_busy = true;
        s_since = xTaskGetTickCount();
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
        s_since = xTaskGetTickCount();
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

bool net_rpc_busy(void)
{
    portENTER_CRITICAL(&s_mux);
    bool b = s_busy && xTaskGetTickCount() - s_since > pdMS_TO_TICKS(150);
    portEXIT_CRITICAL(&s_mux);
    return b;
}

int __wrap_rpc_send_req(ctrl_cmd_t *req)
{
    if (!req || req->rpc_rsp_cb) {
        return __real_rpc_send_req(req);
    }
    bool turn = turn_take(pdMS_TO_TICKS(TURN_MS));
    if (!turn || !s_answers || (s_last && s_last != xTaskGetCurrentTaskHandle())) {
        if (turn) {
            turn_give();
        }
        req->uid = 0;                   /* never sent: its caller asks for the answer below. Not FAILURE: that is a NULL for it */
        return SUCCESS;
    }
    s_req = req;
    int r = __real_rpc_send_req(req);   /* on failure (no memory) it has freed req, and nobody waits */
    if (r != SUCCESS) {
        s_req = NULL;
        s_uid = 0;
        turn_give();
    }
    return r;
}

ctrl_cmd_t *__wrap_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req)
{
    int question = req->msg_id;
    if (!req->uid) {
        if (req->app_free_buff_func && req->app_free_buff_hdl) {
            req->app_free_buff_func(req->app_free_buff_hdl);
        }
        g_h.funcs->_h_free(req);
        return failed(question, RPC_ERR_TRANSPORT_SEND);
    }
    ctrl_cmd_t *resp = __real_rpc_wait_and_parse_sync_resp(req);
    s_uid = 0;
    turn_give();
    return resp ? resp : failed(question, RPC_ERR_REQUEST_TIMEOUT);
}
