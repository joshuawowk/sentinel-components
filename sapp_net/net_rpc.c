/*
 * One question to the ESP32-C6 at a time, and each task gets the answer to its own.
 *
 * esp_hosted 2.12.13 lets several tasks wait for an answer, each on its own semaphore, but hands all answers through one
 * queue (rpc_core.c, get_response()): the task that wakes first takes the first answer, whoever asked for it. It then
 * reads one kind of answer as another, and crashes when that has a pointer in it. An answer that comes after its task
 * gave up stays in the queue, and from then on every question gets the answer to the one before.
 *
 * So the two functions around a question are wrapped at link time (CMakeLists.txt): a mutex is held from the question to
 * its answer, and answers with another number are dropped. The managed component stays unmodified. Questions with a
 * callback don't use that queue and pass as they are.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_hosted_os_abstraction.h"
#include "rpc_core.h"

static const char *TAG = "net_rpc";

int __real_rpc_send_req(ctrl_cmd_t *req);
ctrl_cmd_t *__real_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req);
int __wrap_rpc_send_req(ctrl_cmd_t *req);
ctrl_cmd_t *__wrap_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req);

static StaticSemaphore_t s_mem;
static SemaphoreHandle_t s_one;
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

static void lock(void)
{
    portENTER_CRITICAL(&s_mux);
    if (!s_one) {
        s_one = xSemaphoreCreateMutexStatic(&s_mem);
        s_dequeue = g_h.funcs->_h_dequeue_item;
        g_h.funcs->_h_dequeue_item = take_ours;
    }
    portEXIT_CRITICAL(&s_mux);
    xSemaphoreTake(s_one, portMAX_DELAY);
}

int __wrap_rpc_send_req(ctrl_cmd_t *req)
{
    if (!req || req->rpc_rsp_cb) {
        return __real_rpc_send_req(req);
    }
    lock();
    int r = __real_rpc_send_req(req);   /* on failure it has freed req, and nobody waits */
    if (r != SUCCESS) {
        xSemaphoreGive(s_one);
    }
    return r;
}

ctrl_cmd_t *__wrap_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req)
{
    s_uid = req->uid;
    s_waits = xTaskGetCurrentTaskHandle();
    ctrl_cmd_t *resp = __real_rpc_wait_and_parse_sync_resp(req);
    s_waits = NULL;
    xSemaphoreGive(s_one);
    return resp;
}
