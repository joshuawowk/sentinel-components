/*
 * Copyright (c) 2026 Joshua Wowk
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 *
 * ESP32-P4, ESP-IDF 6: the crypto block never points at a clock that is off.
 *
 * At every start ESP-IDF 6 switches the 240 MHz reference clock off (esp_clk_tree_initialize()). Some hundredths of a
 * second later it switches it on again for the crypto block (esp_crypto_clk_init()) and selects it there. No reset of the
 * CPUs or of the digital core changes either setting. So from the second start on the block is still set to 240 MHz
 * while that clock is off. If a reset comes just then (USB, a hardware watchdog), the ROM cannot use SHA to check the
 * bootloader: it faults with MTVAL 0x50091000, its watchdog starts it again, and so on until the power is cut.
 * ESP-IDF 6.1.1 selects the crystal in esp_restart() and after a panic, which leaves the resets that skip that code.
 *
 * Here the crystal, the power-on setting, is selected before the clock goes off. ESP-IDF then selects 240 MHz as always,
 * after it has switched that clock on: from there on the crypto block is as fast as before.
 *
 * Linked into every app with tab5_board, see CMakeLists.txt. Not built with ESP-IDF 5, which leaves that clock on.
 */
#include "esp_idf_version.h"
#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32P4 && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/soc.h"

void __real_esp_clk_tree_initialize(void);
void __wrap_esp_clk_tree_initialize(void);

/* Runs on one core, before the scheduler and before anything uses the crypto block. */
void __wrap_esp_clk_tree_initialize(void)
{
    REG_SET_FIELD(HP_SYS_CLKRST_PERI_CLK_CTRL25_REG, HP_SYS_CLKRST_REG_CRYPTO_CLK_SRC_SEL, 0);     /* the crystal */
    __real_esp_clk_tree_initialize();
}
#endif
