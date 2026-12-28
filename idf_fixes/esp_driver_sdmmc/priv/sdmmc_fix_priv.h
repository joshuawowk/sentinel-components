/* What the patched transaction code (patch_sdmmc.py) calls. Copyright (c) 2026 Joshua Wowk. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Longest wait for the IDMAC after DATA_OVER. Seen: well under a millisecond. */
#define SDMMC_FIX_WAIT_US 5000

extern volatile bool g_sdmmc_fix_on;
static inline bool sdmmc_fix_on(void)
{
    return g_sdmmc_fix_on;
}
void sdmmc_fix_note_transfer(int slot, bool late);
void sdmmc_fix_note_wait(uint32_t us);
void sdmmc_fix_note_timeout(void);
void sdmmc_fix_note_stray(void);
void sdmmc_fix_note_io_no_slot(void);      /* from the interrupt handler */
