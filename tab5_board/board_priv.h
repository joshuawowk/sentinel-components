#pragma once
#include "driver/i2c_master.h"

esp_err_t board_i2c_add(uint8_t addr, uint32_t hz, i2c_master_dev_handle_t *out);
void board_reset_panel(void);

extern const uint8_t panel_init_st7123[];
extern const uint8_t panel_init_st7121[];
extern const uint8_t panel_init_ili9881c[];
