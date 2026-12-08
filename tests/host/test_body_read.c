/* sapp_remote's bounded request-body read (body_read.c), driven by a scripted recv and a clock. */
#include <string.h>
#include "body_read.h"
#include "t.h"

#define S(x) ((int64_t)(x) * 1000000LL)

/* One scripted recv result: a timeout, an error, or `n` bytes of `data`. Each recv takes the next
 * step and advances the clock by `dt_us`; after the script ends it times out forever. */
typedef struct {
    int n;                  /* bytes, BR_RECV_TIMEOUT, or <= 0 for an error */
    const char *data;
} step_t;

typedef struct {
    const step_t *steps;
    int n_steps, i;
    int64_t now, dt_us;
    int calls;
} sim_t;

static int sim_recv(void *ctx, char *buf, size_t max)
{
    sim_t *s = ctx;
    s->calls++;
    s->now += s->dt_us;
    if (s->i >= s->n_steps) {
        return BR_RECV_TIMEOUT;
    }
    const step_t *st = &s->steps[s->i++];
    if (st->n > 0) {
        CHECK((size_t)st->n <= max);
        memcpy(buf, st->data, (size_t)st->n);
    }
    return st->n;
}

static int64_t sim_clock(void *ctx)
{
    return ((sim_t *)ctx)->now;
}

static br_result_t run(sim_t *s, const step_t *steps, int n, int64_t dt_us, char *buf, size_t len)
{
    memset(s, 0, sizeof(*s));
    s->steps = steps;
    s->n_steps = n;
    s->dt_us = dt_us;
    s->now = S(1000);
    return br_read(sim_recv, sim_clock, s, buf, len);
}

#define TMO {BR_RECV_TIMEOUT, 0}

int main(void)
{
    char buf[16];
    sim_t s;

    /* In one piece. */
    step_t one[] = {{5, "hello"}};
    CHECK(run(&s, one, 1, S(1), buf, 5) == BR_OK && !memcmp(buf, "hello", 5));

    /* In pieces, with timeouts between: 5 s each, far more than 15 s in all, but never 15 s
     * without a byte, so it completes. */
    step_t pieces[] = {{2, "he"}, TMO, TMO, {1, "l"}, TMO, TMO, {2, "lo"}};
    CHECK(run(&s, pieces, 7, S(5), buf, 5) == BR_OK && !memcmp(buf, "hello", 5));
    CHECK(s.calls == 7);

    /* Timeouts first, then the whole body. */
    step_t late[] = {TMO, TMO, {5, "hello"}};
    CHECK(run(&s, late, 3, S(5), buf, 5) == BR_OK && !memcmp(buf, "hello", 5));

    /* Endless timeouts: gives up at 15 s with no bytes (three 5 s timeouts), and no sooner. */
    CHECK(run(&s, NULL, 0, S(5), buf, 5) == BR_STALLED);
    CHECK(s.calls == 3);
    CHECK(run(&s, NULL, 0, S(1), buf, 5) == BR_STALLED);
    CHECK(s.calls == 15);
    CHECK(run(&s, NULL, 0, S(1) - 1, buf, 5) == BR_STALLED);   /* 14.99 s is not yet 15 s */
    CHECK(s.calls == 16);

    /* The limit counts from the last byte, not from the start: a trickle then silence. */
    step_t trickle[] = {{1, "a"}, TMO, {1, "b"}};
    CHECK(run(&s, trickle, 3, S(5), buf, 5) == BR_STALLED);
    CHECK(s.calls == 3 + 3);        /* 3 steps, then three timeouts after "b" */

    /* A socket error, at the start and after some bytes. */
    step_t err[] = {{-1, 0}};
    CHECK(run(&s, err, 1, S(1), buf, 5) == BR_FAILED);
    step_t err2[] = {{2, "he"}, TMO, {-1, 0}};
    CHECK(run(&s, err2, 3, S(1), buf, 5) == BR_FAILED);
    step_t closed[] = {{2, "he"}, {0, 0}};      /* a peer that closed reads 0 */
    CHECK(run(&s, closed, 2, S(1), buf, 5) == BR_FAILED);

    return DONE();
}
