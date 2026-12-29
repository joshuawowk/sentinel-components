/* Host test stub for test_touch_io.c: the one call of ESP-IDF's panel IO that touch_io.c stands in front of. */
#pragma once
#include <stddef.h>
#include "esp_err.h"
typedef struct esp_lcd_panel_io_t esp_lcd_panel_io_t;
struct esp_lcd_panel_io_t {
    esp_err_t (*rx_param)(esp_lcd_panel_io_t *io, int lcd_cmd, void *param, size_t param_size);
};
