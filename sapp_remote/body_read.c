/* The bounded request-body read; see body_read.h. */
#include "body_read.h"

br_result_t br_read(br_recv_fn recv, br_clock_fn now, void *ctx, char *buf, size_t len)
{
    size_t got = 0;
    int64_t last = now(ctx);        /* the last time bytes arrived, or the start */
    while (got < len) {
        int n = recv(ctx, buf + got, len - got);
        if (n > 0) {
            got += (size_t)n;
            last = now(ctx);
            continue;
        }
        if (n != BR_RECV_TIMEOUT) {
            return BR_FAILED;
        }
        if (now(ctx) - last >= BR_STALL_US) {
            return BR_STALLED;
        }
    }
    return BR_OK;
}
