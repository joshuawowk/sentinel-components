/*
 * Sentinel's fix to ESP-IDF's SD/SDIO host driver (README.md in this component): counters, and a
 * switch for A/B tests. Only this copy of esp_driver_sdmmc has it; an app checks with
 * __has_include("sdmmc_fix.h").
 *
 * Copyright (c) 2026 Joshua Wowk. PolyForm Noncommercial 1.0.0 (sentinel-components LICENSE).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool patched;           /* false: this ESP-IDF's driver is not one the fix knows; it runs unchanged */
    bool on;                /* the fix waits (default); off only measures */
    uint32_t transfers[2];  /* data transfers that ended with DATA_OVER, per slot (0 SD card, 1 SDIO) */
    uint32_t late[2];       /* ...of those, the DMA was still busy at DATA_OVER */
    uint32_t waits;         /* times the fix waited (late transfers while on) */
    uint32_t wait_max_us;   /* longest wait */
    uint64_t wait_total_us;
    uint32_t timeouts;      /* the DMA never finished: the transfer failed with ESP_ERR_TIMEOUT */
    uint32_t stray;         /* lone DMA interrupts between transfers (logged as "unhandled" while off) */
    uint32_t io_no_slot;    /* SDIO interrupts that came after the other slot was removed (ESP-IDF 6.x drops them;
                             * while off they are dropped here too) */
} sdmmc_fix_stats_t;

void sdmmc_fix_get_stats(sdmmc_fix_stats_t *out);
void sdmmc_fix_reset_stats(void);
/* On by default. Off restores ESP-IDF's behaviour (the counters still count), for comparing. */
void sdmmc_fix_set_on(bool on);

#ifdef __cplusplus
}
#endif
