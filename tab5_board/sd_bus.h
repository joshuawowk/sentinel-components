/* The SDMMC controller both the card and the ESP32-C6 use, and the card's last transfer before a restart (sd_bus.c). */
#pragma once
#include "esp_err.h"
#include "sdmmc_cmd.h"

/* do_transaction of the card's host, over SDMMC and over SPI. */
esp_err_t sd_card_do_sd(int slot, sdmmc_command_t *cmd);
esp_err_t sd_card_do_spi(int slot, sdmmc_command_t *cmd);
/* The transactions over SPI with failed ones made again (sd_retry.c); sd_card_do_spi() calls it. */
esp_err_t sd_retry_spi_do(int slot, sdmmc_command_t *cmd);
/* From the first mount on, esp_restart() lets the card finish its transfer. */
void sd_card_finish_on_restart(void);
