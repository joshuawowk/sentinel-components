/*
 * sapp_net's net_rpc.c on the real FreeRTOS kernel, around a stand-in for esp_hosted 2.12.13's rpc_core.c with the same
 * two flaws: one queue for all answers, and late answers that stay in it. The argument "without" runs it unwrapped: then
 * the wrong answers must show up, or the test could not have seen them.
 */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "esp_hosted_os_abstraction.h"
#include "rpc_core.h"
#include "net_rpc.h"
#include "t.h"

int __wrap_rpc_core_init(void);
int __real_rpc_core_init(void);
int __wrap_rpc_core_deinit(void);
int __real_rpc_core_deinit(void);
int __wrap_rpc_send_req(ctrl_cmd_t *req);
ctrl_cmd_t *__wrap_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req);
int __real_rpc_send_req(ctrl_cmd_t *req);
ctrl_cmd_t *__real_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req);

/* ---- the library ---- */
static QueueHandle_t s_tx, s_rx;
static struct { uint32_t uid; SemaphoreHandle_t sem; } s_tab[8];
static uint32_t s_uid;
static int s_freed, s_made, s_called, s_late_ms, s_fail;
static volatile int s_long;             /* the next question may take this long */
static volatile bool s_dead;           /* the C6 no longer answers */

static volatile bool s_unsent;          /* questions can't be sent */
static int queue(void *q, void *item, int timeout) { (void)timeout; return xQueueSend((QueueHandle_t)q, item, portMAX_DELAY) == pdTRUE ? 0 : -1; }
static void *create(uint32_t n, uint32_t size) { return xQueueCreate(n, size); }
static int dequeue(void *q, void *item, int timeout) { return xQueueReceive((QueueHandle_t)q, item, timeout ? portMAX_DELAY : 0) == pdTRUE ? 0 : -1; }
static void put_back(void *p) { taskENTER_CRITICAL(); free(p); s_freed++; taskEXIT_CRITICAL(); }
static void *make(size_t n) { taskENTER_CRITICAL(); void *p = calloc(1, n); s_made++; taskEXIT_CRITICAL(); return p; }
static void *make_n(size_t n, size_t size) { return make(n * size); }
static hosted_osi_funcs_t s_funcs = {queue, create, dequeue, put_back, make_n};
struct hosted_config_t g_h = {&s_funcs};

int __real_rpc_core_init(void)
{
    s_rx = g_h.funcs->_h_create_queue(RPC_RX_QUEUE_SIZE, sizeof(esp_queue_elem_t));
    s_tx = g_h.funcs->_h_create_queue(16, sizeof(void *));
    return 0;
}

int __real_rpc_core_deinit(void) { return 0; }

int __real_rpc_send_req(ctrl_cmd_t *req)
{
    if (s_fail) {
        put_back(req);
        return -1;
    }
    taskENTER_CRITICAL();
    req->uid = ++s_uid;
    taskEXIT_CRITICAL();
    if (!req->rpc_rsp_cb) {
        SemaphoreHandle_t sem = xSemaphoreCreateBinary();
        taskENTER_CRITICAL();
        for (int i = 0; i < 8; i++) {
            if (!s_tab[i].uid) {
                s_tab[i].uid = req->uid;
                s_tab[i].sem = sem;
                break;
            }
        }
        taskEXIT_CRITICAL();
    }
    return g_h.funcs->_h_queue_item(s_tx, &req, -1);
}

ctrl_cmd_t *__real_rpc_wait_and_parse_sync_resp(ctrl_cmd_t *req)
{
    SemaphoreHandle_t sem = NULL;
    int at = 0;
    for (int i = 0; i < 8; i++) {
        if (s_tab[i].uid == req->uid) {
            sem = s_tab[i].sem;
            at = i;
        }
    }
    int limit = s_long ? s_long : 50;
    s_long = 0;
    bool got = xSemaphoreTake(sem, limit) == pdTRUE;
    taskENTER_CRITICAL();
    s_tab[at].uid = 0;
    taskEXIT_CRITICAL();
    esp_queue_elem_t e = {0};
    if (got) {
        g_h.funcs->_h_dequeue_item(s_rx, &e, -1);
    }
    return e.buf;                       /* the test frees req: the C6 may still hold it */
}

static void c6(void *arg)               /* answers in order; a late one after its task gave up */
{
    (void)arg;
    ctrl_cmd_t *sent;
    for (;;) {
        xQueueReceive(s_tx, &sent, portMAX_DELAY);
        const ctrl_cmd_t copy = *sent, *req = &copy;    /* its task may give up and free it */
        if (s_dead) {
            continue;
        }
        int late = s_late_ms ? s_late_ms : 1;
        s_late_ms = 0;
        ctrl_cmd_t *a = make(sizeof(*a));
        a->uid = s_unsent ? 0 : req->uid;           /* the library forgets it for an answer that it makes itself */
        a->value = req->value;
        a->msg_id = (uint16_t)(req->msg_id - RPC_ID__Req_Base + RPC_ID__Resp_Base);
        if (a->msg_id == RPC_ID__Resp_CustomRpc) {
            a->u.custom_rpc.data = make(16);
            a->u.custom_rpc.free_func = put_back;
        }
        a->app_free_buff_hdl = make(8);
        a->app_free_buff_func = put_back;
        vTaskDelay(late);
        if (req->rpc_rsp_cb) {
            req->rpc_rsp_cb(a);
            continue;
        }
        esp_queue_elem_t e = {a, sizeof(*a)};
        uint32_t uid = a->uid;
        if (g_h.funcs->_h_queue_item(s_rx, &e, -1)) {
            put_back(a);
            continue;
        }
        uid = uid ? uid : a->uid;
        taskENTER_CRITICAL();
        SemaphoreHandle_t sem = NULL;
        for (int i = 0; i < 8; i++) {
            sem = uid && s_tab[i].uid == uid ? s_tab[i].sem : sem;
        }
        taskEXIT_CRITICAL();
        if (sem) {
            xSemaphoreGive(sem);
        }
    }
}

/* ---- the test ---- */
static bool s_bare;
enum { NONE = -1, SENT_NOT = -2 };
static int s_null;
static uint16_t s_id = 300;
static int ask(int value)
{
    ctrl_cmd_t *req = make(sizeof(*req));
    req->msg_id = s_id;
    req->value = value;
    if ((s_bare ? __real_rpc_send_req : __wrap_rpc_send_req)(req) != SUCCESS) {
        return SENT_NOT;
    }
    ctrl_cmd_t *a = (s_bare ? __real_rpc_wait_and_parse_sync_resp : __wrap_rpc_wait_and_parse_sync_resp)(req);
    if (!s_bare && !a) {
        s_null++;                       /* never: callers in the library read it unasked */
    }
    int v = !a || a->resp_event_status == RPC_ERR_REQUEST_TIMEOUT ? NONE : a->resp_event_status ? SENT_NOT : a->value;
    bool unsent = v == SENT_NOT;        /* then req is gone, too */
    if (a) {
        if (a->app_free_buff_hdl) {
            put_back(a->app_free_buff_hdl);
        }
        if (a->u.custom_rpc.data) {
            put_back(a->u.custom_rpc.data);
        }
        put_back(a);
    }
    if (!unsent) {
        put_back(req);
    }
    return v;
}

static int s_wrong, s_asked, s_done;
static void asks(void *arg)
{
    int base = (int)(intptr_t)arg * 100000;
    for (int i = 0; i < 400; i++) {
        bool wrong = ask(base + i) != base + i;
        taskENTER_CRITICAL();
        s_wrong += wrong;
        s_asked++;
        taskEXIT_CRITICAL();
    }
    s_done++;
    vTaskDelete(NULL);
}

/* Work between the askers' priorities: the lower ones wake late for an answer that is there, and others come meanwhile. */
static void load(void *arg)
{
    (void)arg;
    while (s_done < 4) {
        for (TickType_t t = xTaskGetTickCount(); xTaskGetTickCount() - t < 5;) {
        }
        vTaskDelay(3);
    }
    vTaskDelete(NULL);
}

static volatile bool s_on;
static volatile int s_refused;
static void busy(void *arg)             /* asks on and on */
{
    (void)arg;
    while (s_on) {
        s_refused += ask(1) == SENT_NOT;
        vTaskDelay(s_refused ? 1 : 0);
    }
    vTaskDelete(NULL);
}

static volatile unsigned s_took;
static void one(void *arg)
{
    (void)arg;
    TickType_t t = xTaskGetTickCount();
    ask(2);
    s_took = xTaskGetTickCount() - t;
    vTaskDelete(NULL);
}

/* The C6 is dead: each question waits out its 50 ms. Two busy tasks above, and one that asks once. */
static void test_turns(void)
{
    s_dead = s_on = true;
    s_took = 0;
    xTaskCreate(busy, "busy", configMINIMAL_STACK_SIZE, NULL, 6, NULL);
    xTaskCreate(busy, "busy", configMINIMAL_STACK_SIZE, NULL, 7, NULL);
    vTaskDelay(60);
    xTaskCreate(one, "one", configMINIMAL_STACK_SIZE, NULL, 3, NULL);
    vTaskDelay(1000);
    printf("%s: with a dead C6 a question of 50 ms took %u ms\n", s_bare ? "without" : "with", s_took);
    CHECK(s_took >= 50 && s_took < 220);                /* at most the two before it, and the one under way */
    /* Nobody waits for ever for the turn: one that takes long (a scan, up to 30 s) is in the way. */
    s_on = false;
    vTaskDelay(200);
    s_long = 5600;
    xTaskCreate(one, "scan", configMINIMAL_STACK_SIZE, NULL, 3, NULL);
    vTaskDelay(20);
    CHECK(!net_rpc_busy());
    TickType_t t1 = xTaskGetTickCount();
    CHECK(ask(4) == SENT_NOT && xTaskGetTickCount() - t1 >= 5000 && xTaskGetTickCount() - t1 < 5100);
    CHECK(net_rpc_busy());
    vTaskDelay(700);
    CHECK(!net_rpc_busy() && s_made == s_freed);        /* the one given up is freed, and nobody waits */
    s_on = true;
    s_refused = 0;
    xTaskCreate(busy, "busy", configMINIMAL_STACK_SIZE, NULL, 6, NULL);
    xTaskCreate(busy, "busy", configMINIMAL_STACK_SIZE, NULL, 7, NULL);
    vTaskDelay(60);
    /* The app leaves: a short wait, and the others are turned away. */
    TickType_t t = xTaskGetTickCount();
    bool free_ = net_rpc_last(20);
    CHECK(xTaskGetTickCount() - t < 30 && !free_);      /* the C6 is still busy with a question */
    t = xTaskGetTickCount();
    CHECK(net_rpc_last(200) && xTaskGetTickCount() - t < 60);
    t = xTaskGetTickCount();
    CHECK(ask(3) == NONE && xTaskGetTickCount() - t < 60);              /* our own waits its 50 ms, and for nobody */
    int n = s_refused;
    vTaskDelay(20);
    CHECK(s_refused > n);
    s_on = false;
    vTaskDelay(60);
}

static int called(ctrl_cmd_t *a) { s_called = a->value; put_back(a->app_free_buff_hdl); put_back(a); return 0; }

static void test(void *arg)
{
    (void)arg;
    for (int i = 1; i <= 4; i++) {
        xTaskCreate(asks, "asks", configMINIMAL_STACK_SIZE, (void *)(intptr_t)i, i < 3 ? i : 3 + i, NULL);
    }
    xTaskCreate(load, "load", configMINIMAL_STACK_SIZE, NULL, 4, NULL);
    while (s_done < 4) {
        vTaskDelay(5);
    }
    int after = 0;
    s_late_ms = 80;                     /* its task waits 50 */
    int late = ask(1);
    vTaskDelay(100);
    for (int i = 2; i < 12; i++) {
        after += ask(i) != i;
    }
    printf("%s: %d questions from four tasks, %d wrong answers; after a late answer %d of 10 wrong\n", s_bare ? "without" : "with", s_asked, s_wrong, after);
    /* Five late answers in a row: more than the queue holds. */
    for (int i = 0; i < 5; i++) {
        s_late_ms = 70;
        ask(100 + i);
        vTaskDelay(40);
    }
    vTaskDelay(100);
    if (!s_bare) {                      /* the library stopped, as after a lost link: refused at once, and it starts again */
        __wrap_rpc_core_deinit();
        TickType_t t = xTaskGetTickCount();
        CHECK(ask(150) == SENT_NOT && xTaskGetTickCount() - t < 10);
        QueueHandle_t tx = s_tx;
        __wrap_rpc_core_init();
        vQueueDelete(s_tx);
        s_tx = tx;
    }
    int right = 0;
    for (int i = 0; i < 10; i++) {
        right += ask(200 + i) == 200 + i;
    }
    printf("%s: after five late answers in a row %d of 10 right\n", s_bare ? "without" : "with", right);
    if (s_bare) {
        s_wrong = right ? 0 : s_wrong;
        fflush(NULL);
        _Exit(s_wrong && after ? 0 : 1);
    }
    CHECK(s_wrong == 0 && s_asked == 1600 && late == NONE && after == 0 && right == 10);
    s_id = RPC_ID__Resp_CustomRpc - RPC_ID__Resp_Base + RPC_ID__Req_Base;       /* a late one with data of its own */
    s_late_ms = 80;
    CHECK(ask(15) == NONE);
    vTaskDelay(100);
    CHECK(ask(16) == 16);
    s_id = 300;
    s_unsent = true;                    /* the library makes an answer that says so: at once, not after the time limit */
    TickType_t t0 = xTaskGetTickCount();
    CHECK(ask(17) == 17 && xTaskGetTickCount() - t0 < 20);
    s_unsent = false;
    s_fail = 1;                         /* a question that can't be sent: the next one is not locked out */
    CHECK(ask(20) == SENT_NOT);
    s_fail = 0;
    CHECK(ask(21) == 21);
    ctrl_cmd_t *req = make(sizeof(*req));
    req->value = 22;
    req->rpc_rsp_cb = called;
    CHECK(__wrap_rpc_send_req(req) == SUCCESS);
    CHECK(ask(23) == 23 && s_called == 22);
    put_back(req);
    CHECK(s_made == s_freed);           /* the dropped answer, too */
    test_turns();
    CHECK(s_made == s_freed && !s_null);        /* the questions turned away, too */
    int r = DONE();
    fflush(NULL);
    _Exit(r);
}

int main(int argc, char **argv)
{
    (void)argv;
    s_bare = argc > 1;
    (s_bare ? __real_rpc_core_init : __wrap_rpc_core_init)();
    xTaskCreate(c6, "c6", configMINIMAL_STACK_SIZE, NULL, 12, NULL);        /* as in the library: above who asks */
    xTaskCreate(test, "test", configMINIMAL_STACK_SIZE, NULL, 8, NULL);
    vTaskStartScheduler();
    return 1;
}
