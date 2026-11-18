/*
 * TCP helpers that need lwIP's own state (the pcb behind a socket). Run in the tcpip thread,
 * which owns every pcb.
 */
#include <stdint.h>
#include "lwip/tcpip.h"
#include "lwip/api.h"
#include "lwip/tcp.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/priv/sockets_priv.h"
#include "sapp_net.h"

static volatile uint32_t s_kicks;

static void kick_cb(void *arg)
{
    int fd = (int)(intptr_t)arg;
    struct lwip_sock *s = lwip_socket_dbg_get_socket(fd);
    if (!s || !s->conn || s->conn->type != NETCONN_TCP || !s->conn->pcb.tcp) {
        return;
    }
    struct tcp_pcb *p = s->conn->pcb.tcp;
    if (p->state != ESTABLISHED || !p->unacked || p->nrtx == 0) {
        return;                 /* not waiting on a backed-off retransmission timer */
    }
    /* The retransmission timer has fired at least once and backed off (up to 6 s and more
     * between tries). The peer has just sent us something, so the path works again: send the
     * oldest unacknowledged data now and start the timer again from its normal value. */
    s16_t base = (s16_t)((p->sa >> 3) + p->sv);
    p->rto = base > 0 ? base : 1;
    p->rtime = 0;
    tcp_rexmit_rto(p);
    p->nrtx = 0;
    s_kicks++;
}

void net_tcp_kick(int fd)
{
    tcpip_try_callback(kick_cb, (void *)(intptr_t)fd);
}

uint32_t net_tcp_kicks(void)
{
    return s_kicks;
}
