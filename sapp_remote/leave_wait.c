/*
 * An answer handed to a socket has not arrived yet: a lost packet is sent again by TCP, but only while the app runs. lwIP's sockets cannot say
 * what is still on its way, so this looks at the connection itself, on lwIP's own task. The caller never waits for that task (it may be
 * stuck in a radio driver): the look is posted, and the time limit holds whether it is carried out or not.
 */
#include "leave_wait.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/tcp.h"
#include "lwip/tcpip.h"

#define LOOK_MS     20
#define AGAIN_MS    300     /* not confirmed by then: probably lost. Ordinary is a few ms, or 40 to 200 when the other side waits first */
#define BLIND_MS    600

/* One for the whole app, not on the caller's stack: a look may be carried out after the caller has given up. The caller writes it only
 * while `posted` is false, lwIP's task only while it is true. */
static struct {
    uint16_t here, peer;
    bool late, under_way;
    bool posted;
} s_look;

static void look(void *arg)
{
    (void)arg;
    bool under_way = false;
    for (struct tcp_pcb *p = tcp_active_pcbs; p; p = p->next) {
        /* By the ports only: another client with the same port number of its own at worst makes this one wait for its data too. */
        if (p->local_port != s_look.here || p->remote_port != s_look.peer || (!p->unsent && !p->unacked)) {
            continue;
        }
        under_way = true;
        /* lwIP repeats after 1.5 to 3 s on a young connection and then waits twice as long each time: too late here. One tick is half a
         * second; lwIP sets the time anew at each repeat, and the next look shortens it again. */
        if (s_look.late && p->rto > 1) {
            p->rto = 1;
        }
    }
    s_look.under_way = under_way;
    __atomic_store_n(&s_look.posted, false, __ATOMIC_RELEASE);
}

bool lw_wait(uint16_t here, uint16_t peer)
{
    if (!here || !peer) {
        vTaskDelay(pdMS_TO_TICKS(BLIND_MS));
        return false;
    }
    int64_t t0 = esp_timer_get_time();
    bool looked = false;                    /* the last look posted was for this answer */
    for (;;) {
        int64_t ms = (esp_timer_get_time() - t0) / 1000;
        if (!__atomic_load_n(&s_look.posted, __ATOMIC_ACQUIRE)) {
            if (looked && !s_look.under_way) {
                return true;
            }
            if (ms < LW_LIMIT_MS) {
                s_look.here = here;
                s_look.peer = peer;
                s_look.late = ms >= AGAIN_MS;
                __atomic_store_n(&s_look.posted, true, __ATOMIC_RELEASE);
                looked = tcpip_try_callback(look, NULL) == ERR_OK;
                if (!looked) {              /* its queue is full: try again */
                    __atomic_store_n(&s_look.posted, false, __ATOMIC_RELEASE);
                }
            }
        }
        if (ms >= LW_LIMIT_MS) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(LOOK_MS));
    }
}
