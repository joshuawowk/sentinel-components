/*
 * What stands between display.c and the touch drivers: a hung I2C bus is asked less often, and a corrupt read
 * from the ST712x cannot make its driver write or read past a buffer. Tested by tests/host/test_touch_io.c.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_lcd_panel_io_interface.h"

/*
 * Longest wait for one I2C transfer of the touch controller. The longest one (74 bytes at 400 kHz) takes 2 ms; the
 * rest is for other users of the system bus. The UI task reads touch with the screen lock held.
 */
#define TOUCH_XFER_MS 50

/* After TOUCH_FAILS failed reads in a row, one try every TOUCH_PAUSE_MS until one works. */
#define TOUCH_FAILS    3
#define TOUCH_PAUSE_MS 1000

/*
 * esp_lcd_touch_st7123 (1.0.2) reads register 0x0009, the number of touch slots, before every report. It then reads
 * that many slots of 7 bytes into an array of 10 on the caller's stack, and looks at that many. From here on, the
 * number it sees is at most 10. Call it on the panel IO before the driver gets it; one IO only.
 */
void touch_io_guard_st712x(esp_lcd_panel_io_t *io);

typedef struct {
    int fails;              /* in a row */
    uint32_t last_ms;       /* of the last failed one */
} touch_health_t;

/* May the controller be read now? */
bool touch_health_due(const touch_health_t *h, uint32_t now_ms);

typedef enum { TOUCH_SAME, TOUCH_LOST, TOUCH_BACK } touch_change_t;
/* The result of a read. TOUCH_LOST once when the pauses begin, TOUCH_BACK once when a read works again. */
touch_change_t touch_health_result(touch_health_t *h, bool ok, uint32_t now_ms);
