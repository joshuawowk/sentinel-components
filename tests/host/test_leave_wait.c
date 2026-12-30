/*
 * The wait before an app leaves (sapp_remote/leave_wait.c) over a fake lwIP: it ends as soon as the client has confirmed everything or its
 * connection is gone, whatever else the client does; a lost packet is repeated soon; and nothing, not even an lwIP that does not run any more,
 * keeps the app longer than the limit.
 */
#include "fake_lwip.h"
#include "leave_wait.h"
#include "t.h"

struct tcp_pcb *tcp_active_pcbs;
static struct tcp_seg s_seg;
static struct tcp_pcb s_other = {.local_port = 443, .remote_port = 50001, .rto = 6, .unacked = &s_seg},     /* another client, never confirms */
                      s_ours = {.next = &s_other, .local_port = 443, .remote_port = 50000, .rto = 6};

static int s_ms;                            /* the clock, from the start of the wait */
static int s_confirm_at, s_gone_at;         /* what the client does, and when; -1: never */
static bool s_stuck;                        /* lwIP's task does not run */
static int s_full;                          /* so many posts find its queue full */
static tcpip_callback_fn s_posted;
static int s_posts, s_first_short;          /* when the time until the repeat was shortened; -1: not */

int64_t esp_timer_get_time(void) { return 7000000 + (int64_t)s_ms * 1000; }
err_t tcpip_try_callback(tcpip_callback_fn fn, void *ctx)
{
    (void)ctx;
    if (s_full > 0) {
        s_full--;
        return ERR_MEM;
    }
    CHECK(!s_posted);                       /* never more than one: it is not freed */
    s_posted = fn;
    s_posts++;
    return ERR_OK;
}
static void lwip_runs(void)
{
    if (s_posted && !s_stuck) {
        tcpip_callback_fn fn = s_posted;
        s_posted = NULL;
        fn(NULL);
    }
}
void vTaskDelay(TickType_t t)
{
    for (TickType_t i = 0; i < t; i++) {
        s_ms++;
        if (s_ms == s_confirm_at) {
            s_ours.unacked = s_ours.unsent = NULL;
        }
        if (s_ms == s_gone_at) {
            tcp_active_pcbs = &s_other;
        }
        lwip_runs();
        if (s_first_short < 0 && s_ours.rto == 1) {
            s_first_short = s_ms;
        }
    }
}

static bool wait(int confirm_at, int gone_at)
{
    s_ms = 0;
    s_confirm_at = confirm_at;
    s_gone_at = gone_at;
    s_first_short = -1;
    s_ours.rto = 6;
    s_ours.unacked = &s_seg;
    tcp_active_pcbs = &s_ours;
    return lw_wait(443, 50000);
}

int main(void)
{
    /* Confirmed: it goes on within a few looks, and leaves the connection alone. */
    CHECK(wait(3, -1) && s_ms <= 45 && s_first_short < 0);
    CHECK(wait(45, -1) && s_ms >= 45 && s_ms <= 90 && s_first_short < 0);
    CHECK(wait(200, -1) && s_ms <= 245 && s_first_short < 0);
    /* Lost, and repeated soon instead of after seconds. */
    CHECK(wait(1500, -1) && s_ms >= 1500 && s_ms <= 1545 && s_first_short >= 300 && s_first_short <= 345);
    CHECK(wait(3400, -1) && s_ms <= 3445);
    /* Only queued, not sent yet, is not arrived either. */
    s_ours.unsent = &s_seg;
    CHECK(wait(700, -1) && s_ms >= 700);
    s_ours.unsent = NULL;
    /* The client closed or reset the connection: nothing to wait for. */
    CHECK(wait(-1, 100) && s_ms <= 145);
    /* It vanished: the limit, and another client's connection is never touched. */
    CHECK(!wait(-1, -1) && s_ms >= LW_LIMIT_MS && s_ms <= LW_LIMIT_MS + 20 && s_other.rto == 6);

    /* lwIP's queue is full for a moment. */
    s_full = 5;
    CHECK(wait(30, -1) && s_ms <= 160 && !s_full);
    s_full = 100000;
    CHECK(!wait(30, -1) && s_ms <= LW_LIMIT_MS + 20);
    s_full = 0;
    /* lwIP's task is stuck: the limit holds. The look it still has is carried out later, and the next wait does not take that for its own. */
    s_stuck = true;
    CHECK(!wait(30, -1) && s_ms <= LW_LIMIT_MS + 20 && s_posted);
    int posts = s_posts;
    CHECK(!wait(-1, -1) && s_posts == posts);
    s_stuck = false;
    CHECK(wait(500, -1) && s_ms >= 500 && s_ms <= 545);

    /* The connection is not known: as before, a fixed time. */
    s_ms = 0;
    CHECK(!lw_wait(0, 50000) && s_ms == 600);
    s_ms = 0;
    CHECK(!lw_wait(443, 0) && s_ms == 600);
    return DONE();
}
