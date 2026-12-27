/*
 * tab5_board/touch_io.c: the number of touch slots a ST712x driver sees after a corrupt read, and how often a
 * controller that does not answer is asked. read_data() below is the driver's (esp_lcd_touch_st7123 1.0.2), cut
 * down to its buffer: without the guard, ASan stops the test in it.
 */
#include <string.h>
#include "t.h"
#include "touch_io.h"

static uint8_t s_regs[0x14 + 300];
static esp_err_t s_err;
static esp_err_t fake_rx(esp_lcd_panel_io_t *io, int cmd, void *param, size_t size)
{
    (void)io;
    if (s_err == ESP_OK) {
        memcpy(param, s_regs + cmd, size);
    }
    return s_err;
}

static int read_data(esp_lcd_panel_io_t *io)
{
    uint8_t report[10][7], max = 0;
    int n = 0;
    if (io->rx_param(io, 0x0009, &max, 1) != ESP_OK ||
        io->rx_param(io, 0x0014, report, (uint8_t)(sizeof(report[0]) * max)) != ESP_OK) {
        return -1;
    }
    for (int i = 0; i < max; i++) {
        n += report[i][0] >> 7;
    }
    return n;
}

static void test_slots(void)
{
    esp_lcd_panel_io_t io = {.rx_param = fake_rx};
    touch_io_guard_st712x(&io);
    touch_io_guard_st712x(&io);                 /* twice: still only one step in front of the real one */
    s_regs[0x14] = s_regs[0x14 + 9 * 7] = 0x80;     /* the first and the last slot are touched */
    for (int max = 1; max < 256; max++) {       /* 37 slots are 259 bytes, 3 in the driver's uint8_t */
        s_regs[9] = (uint8_t)max;
        CHECK(read_data(&io) == (max < 10 ? 1 : 2));
    }
    /* other reads pass unchanged, and so does an error */
    uint8_t info[5];
    s_regs[9] = 200;
    CHECK(io.rx_param(&io, 0x0005, info, 5) == ESP_OK && info[4] == 200);
    s_err = ESP_FAIL;
    CHECK(read_data(&io) == -1);
    s_err = ESP_OK;
}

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
    test_slots();
    test_health();
    return DONE();
}
