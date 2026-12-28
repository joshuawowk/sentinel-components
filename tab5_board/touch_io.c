#include "touch_io.h"

#define ST712X_REG_SLOTS 0x0009
#define ST712X_SLOTS     10     /* what every ST7121 and ST7123 seen so far reports, and the driver's array */

static esp_err_t (*s_rx)(esp_lcd_panel_io_t *io, int cmd, void *param, size_t size);

static esp_err_t st712x_rx(esp_lcd_panel_io_t *io, int cmd, void *param, size_t size)
{
    esp_err_t err = s_rx(io, cmd, param, size);
    if (err == ESP_OK && cmd == ST712X_REG_SLOTS && size == 1 && *(uint8_t *)param > ST712X_SLOTS) {
        *(uint8_t *)param = ST712X_SLOTS;
    }
    return err;
}

void touch_io_guard_st712x(esp_lcd_panel_io_t *io)
{
    if (io->rx_param != st712x_rx) {
        s_rx = io->rx_param;
        io->rx_param = st712x_rx;
    }
}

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
