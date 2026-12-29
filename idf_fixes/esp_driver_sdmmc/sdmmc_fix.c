/*
 * Counters and the on/off switch for Sentinel's fix to ESP-IDF's SD/SDIO host driver (README.md).
 * The patched transaction code and interrupt handler update them; readers take a snapshot.
 *
 * Copyright (c) 2026 Joshua Wowk. PolyForm Noncommercial 1.0.0 (sentinel-components LICENSE).
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "sdmmc_fix.h"
#include "sdmmc_fix_priv.h"

volatile bool g_sdmmc_fix_on = true;
static sdmmc_fix_stats_t s_st;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

void sdmmc_fix_note_transfer(int slot, bool late)
{
    int i = slot == 1 ? 1 : 0;
    portENTER_CRITICAL(&s_mux);
    s_st.transfers[i]++;
    if (late) {
        s_st.late[i]++;
    }
    portEXIT_CRITICAL(&s_mux);
}

void sdmmc_fix_note_wait(uint32_t us)
{
    portENTER_CRITICAL(&s_mux);
    s_st.waits++;
    s_st.wait_total_us += us;
    if (us > s_st.wait_max_us) {
        s_st.wait_max_us = us;
    }
    portEXIT_CRITICAL(&s_mux);
}

void sdmmc_fix_note_timeout(void)
{
    portENTER_CRITICAL(&s_mux);
    s_st.timeouts++;
    portEXIT_CRITICAL(&s_mux);
}

void sdmmc_fix_note_stray(void)
{
    portENTER_CRITICAL(&s_mux);
    s_st.stray++;
    portEXIT_CRITICAL(&s_mux);
}

void sdmmc_fix_note_io_no_slot(void)
{
    portENTER_CRITICAL_ISR(&s_mux);
    s_st.io_no_slot++;
    portEXIT_CRITICAL_ISR(&s_mux);
}

void sdmmc_fix_get_stats(sdmmc_fix_stats_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_st;
    portEXIT_CRITICAL(&s_mux);
    out->patched = SDMMC_FIX_PATCHED;
    out->on = g_sdmmc_fix_on;
}

void sdmmc_fix_reset_stats(void)
{
    portENTER_CRITICAL(&s_mux);
    memset(&s_st, 0, sizeof(s_st));
    portEXIT_CRITICAL(&s_mux);
}

void sdmmc_fix_set_on(bool on)
{
    g_sdmmc_fix_on = on;
}
