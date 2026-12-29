#pragma once
typedef struct { unsigned clock, reset, failed; } board_sdmmc_repairs_t;
void board_sdmmc_repairs(board_sdmmc_repairs_t *out);
int board_on_restart(void (*fn)(void));
