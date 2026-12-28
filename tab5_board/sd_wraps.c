/*
 * The ESP-IDF functions tab5_board replaces for the whole app because of the SD card (--wrap, CMakeLists.txt). --wrap
 * holds for every call in the app, also when nothing else of tab5_board's card is linked, so these wrappers are linked
 * always (-u) and need nothing that the app does not have: the functions they replace are weak here. An app that never
 * calls them does not get ESP-IDF's drivers for it.
 *
 * 1. The two SPI transmit functions. sd_retry.c handles the transfers of a write to the card; all others pass.
 *
 * 2. sdmmc_write_sectors(): a write that failed stays failed (sd_retry.h), for a card in SD mode as in SPI mode, and for
 *    every caller: FatFs, a USB share, an app with card code of its own.
 */
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sd_protocol_defs.h"
#include "sd_retry.h"
#include "sd_wraps.h"

/* ------------------------------------------------------------------- SPI */

TaskHandle_t volatile sd_spi_writer;
esp_err_t (*sd_spi_transmit)(sd_spi_fn_t fn, spi_device_handle_t dev, spi_transaction_t *t);

esp_err_t __real_spi_device_transmit(spi_device_handle_t dev, spi_transaction_t *t) __attribute__((weak));
esp_err_t __wrap_spi_device_transmit(spi_device_handle_t dev, spi_transaction_t *t);
esp_err_t __real_spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *t) __attribute__((weak));
esp_err_t __wrap_spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *t);

/* In internal RAM, as an app may have ESP-IDF's (CONFIG_SPI_MASTER_IN_IRAM). */
static IRAM_ATTR bool card_write(void)
{
    return sd_spi_writer && sd_spi_writer == xTaskGetCurrentTaskHandle();
}

IRAM_ATTR esp_err_t __wrap_spi_device_transmit(spi_device_handle_t dev, spi_transaction_t *t)
{
    return card_write() ? sd_spi_transmit(__real_spi_device_transmit, dev, t) : __real_spi_device_transmit(dev, t);
}

IRAM_ATTR esp_err_t __wrap_spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *t)
{
    return card_write() ? sd_spi_transmit(__real_spi_device_polling_transmit, dev, t) : __real_spi_device_polling_transmit(dev, t);
}

/* ------------------------------------------- a failed write stays failed */

static struct {
    esp_err_t (*real)(int slot, sdmmc_command_t *cmd);
    TaskHandle_t volatile task;
    bool spi;
    sd_keep_t keep;
} s_keep;

/* The card's do_transaction during sdmmc_write_sectors(). */
static esp_err_t noting(int slot, sdmmc_command_t *cmd)
{
    if (s_keep.task != xTaskGetCurrentTaskHandle()) {
        return s_keep.real(slot, cmd);          /* another task reads meanwhile */
    }
    const esp_err_t err = SD_FAULT_SD(s_keep.spi, cmd, s_keep.real(slot, cmd));
    sd_keep_note(&s_keep.keep, cmd->opcode, cmd->datalen, err, cmd->error);
    if (!s_keep.spi && err == ESP_OK && cmd->error == ESP_OK && cmd->opcode == MMC_SEND_STATUS && cmd->datalen == 0 &&
        sd_status_failed(cmd->response[0])) {
        ESP_LOGE("sd_keep", "the card reports a failed write: status %08x", (unsigned)cmd->response[0]);
        sd_keep_note(&s_keep.keep, MMC_WRITE_BLOCK_MULTIPLE, 1, ESP_FAIL, 0);
    }
    return err;
}

esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t start, size_t count) __attribute__((weak));
esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t start, size_t count);
esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t start, size_t count)
{
    static SemaphoreHandle_t lock;              /* FatFs writes one at a time; a USB share or raw writes may come beside it */
    static StaticSemaphore_t buf;
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&mux);
    if (!lock) {
        lock = xSemaphoreCreateMutexStatic(&buf);
    }
    portEXIT_CRITICAL(&mux);
    xSemaphoreTake(lock, portMAX_DELAY);
    s_keep.keep.err = 0;
    s_keep.real = card->host.do_transaction;
    s_keep.spi = (card->host.flags & SDMMC_HOST_FLAG_SPI) != 0;
    s_keep.task = xTaskGetCurrentTaskHandle();
    card->host.do_transaction = noting;
    esp_err_t err = __real_sdmmc_write_sectors(card, src, start, count);
    card->host.do_transaction = s_keep.real;
    s_keep.task = NULL;
    const esp_err_t res = sd_keep_result(&s_keep.keep, err);
    if (res != err) {
        ESP_LOGE("sd_keep", "a card write failed (%s) and the driver called it done: reported as failed", esp_err_to_name(res));
    }
    xSemaphoreGive(lock);
    return res;
}
