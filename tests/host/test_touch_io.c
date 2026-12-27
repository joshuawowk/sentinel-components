/* tab5_board/touch_io.c: how often a touch controller that does not answer is asked. */
#include "t.h"
#include "touch_io.h"

/* Reads every 33 ms, as LVGL asks: how many of them reach a controller that never answers. */
static int reads_in(touch_health_t *h, uint32_t *now, uint32_t ms, bool ok, int *lost, int *back)
{
    int n = 0;
    for (uint32_t t = 0; t < ms; t += 33, *now += 33) {
        if (touch_health_due(h, *now)) {
            touch_change_t c = touch_health_result(h, ok, *now);
            *lost += c == TOUCH_LOST;
            *back += c == TOUCH_BACK;
            n++;
        }
    }
    return n;
}

static void test_health(void)
{
    touch_health_t h = {0};
    uint32_t now = 0xffffffff - 5000;           /* the clock wraps on the way */
    int lost = 0, back = 0;
    CHECK(reads_in(&h, &now, 1000, true, &lost, &back) == 31);
    int n = reads_in(&h, &now, 10000, false, &lost, &back);
    CHECK(n >= 10 && n <= 13);
    CHECK(lost == 1 && back == 0);              /* one line in the log, not one per read */
    reads_in(&h, &now, 1100, true, &lost, &back);
    CHECK(lost == 1 && back == 1);
    CHECK(reads_in(&h, &now, 1000, true, &lost, &back) == 31);      /* at once at full speed again */
    /* one or two failed reads change nothing */
    for (int i = 0; i < 10; i++) {
        CHECK(touch_health_due(&h, now) && touch_health_result(&h, i % 3 == 2, now) == TOUCH_SAME);
    }
}

int main(void)
{
    test_health();
    return DONE();
}
