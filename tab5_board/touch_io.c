#include "touch_io.h"

bool touch_health_due(const touch_health_t *h, uint32_t now_ms)
{
    return h->fails < TOUCH_FAILS || now_ms - h->last_ms >= TOUCH_PAUSE_MS;
}

touch_change_t touch_health_result(touch_health_t *h, bool ok, uint32_t now_ms)
{
    if (ok) {
        bool lost = h->fails >= TOUCH_FAILS;
        h->fails = 0;
        return lost ? TOUCH_BACK : TOUCH_SAME;
    }
    h->last_ms = now_ms;
    if (h->fails >= TOUCH_FAILS) {
        return TOUCH_SAME;
    }
    return ++h->fails == TOUCH_FAILS ? TOUCH_LOST : TOUCH_SAME;
}
