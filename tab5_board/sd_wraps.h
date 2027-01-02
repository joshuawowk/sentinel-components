/* Between the wrappers for the whole app (sd_wraps.c) and the card's transactions over SPI (sd_retry.c). */
#pragma once
#include <stdbool.h>
#include "driver/spi_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

/* Each SPI transfer of this task goes to sd_spi_transmit(); NULL: no write to the card is under way. */
typedef esp_err_t (*sd_spi_fn_t)(spi_device_handle_t dev, spi_transaction_t *t);
extern TaskHandle_t volatile sd_spi_writer;
extern esp_err_t (*sd_spi_transmit)(sd_spi_fn_t fn, spi_device_handle_t dev, spi_transaction_t *t);

/* Faults for a test build (-D BOARD_SD_FAULTS); the app defines the two functions. They run the call, or fail it. */
#ifdef BOARD_SD_FAULTS
bool sd_fault_spi(esp_err_t *err);                                  /* one transfer of a write: true: not sent, *err instead */
/* After a command in SD mode: may set cmd->error. After the status of a write in SPI mode: may change cmd->response. */
bool sd_fault_sd(sdmmc_command_t *cmd);
/* Optional. Before each try of a command in SPI mode: true: not sent, *err instead (ESP_ERR_NO_MEM: a shortage of memory).
 * The transfers of a write come after it. */
bool sd_fault_cmd(const sdmmc_command_t *cmd, esp_err_t *err) __attribute__((weak));
/* Optional. Before a read of board_sd_look() and board_sd_format(): true: not made, *err instead. */
bool sd_fault_read(uint32_t sector, esp_err_t *err) __attribute__((weak));
#define SD_FAULT_CMD(cmd, call) ({ esp_err_t f_; sd_fault_cmd && sd_fault_cmd(cmd, &f_) ? f_ : (call); })
#define SD_FAULT_SPI(call) ({ esp_err_t e_; sd_fault_spi(&e_) ? e_ : (call); })
#define SD_FAULT_SD(spi, cmd, call) ({ esp_err_t e_ = (call); if (!(spi) && e_ == ESP_OK) sd_fault_sd(cmd); e_; })
#else
#define SD_FAULT_CMD(cmd, call) (call)
#define SD_FAULT_SPI(call) (call)
#define SD_FAULT_SD(spi, cmd, call) (call)
#endif
