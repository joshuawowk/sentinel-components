/*
 * The card's transactions, repeated when one fails over SPI (sd_retry.h says why and how), and a failed write that stays
 * failed. An app cannot give ESP-IDF's SPI driver the buffers it asks for: it allocates them inside each transfer, whatever
 * the caller's buffer is. And FatFs reports every failed read as the same disk error, after which the open file is
 * unusable. So a read is made again here, below FatFs, where the reason is still known.
 *
 * A write is repeated one level lower, transfer by transfer: the driver calls ESP-IDF's two transmit functions with
 * the card selected (--wrap, CMakeLists.txt), and a transfer that got no memory has sent nothing.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sd_protocol_defs.h"
#include "sdmmc_cmd.h"
#include "sd_bus.h"
#include "sd_retry.h"

static const char *TAG = "sd_retry";

#define SD_CS GPIO_NUM_42      /* the card's D3 (PIN_D3 in sd.c); the driver holds it by software */

static bool s_read_failed;                  /* for good: the card may still be sending */

typedef struct {
    int slot;
    sdmmc_command_t *cmd;
    uint32_t tries;
    esp_err_t why;                      /* the first error */
} call_t;

static int64_t now_ms(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time() / 1000;
}

/* ---------------------------------------------------------------- writes */

/* The write under way. The driver lets one transaction at a time in, under its lock. */
static struct {
    TaskHandle_t volatile task;     /* that makes it; NULL: none */
    spi_device_handle_t dev;        /* the card */
    esp_err_t why;                  /* the last error that was not memory */
    uint32_t sent, waits;           /* transfers done; pauses for memory */
    int64_t until;                  /* ms: when waiting ends; 0 before the first pause */
} s_wr;

typedef esp_err_t (*transmit_t)(spi_device_handle_t dev, spi_transaction_t *t);
esp_err_t __real_spi_device_transmit(spi_device_handle_t dev, spi_transaction_t *t);
esp_err_t __wrap_spi_device_transmit(spi_device_handle_t dev, spi_transaction_t *t);
esp_err_t __real_spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *t);
esp_err_t __wrap_spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *t);

/* Whole cache lines in internal RAM: the driver uses these as they are and allocates nothing. */
static DMA_ATTR uint8_t s_tx[SD_WRITE_BURST] __attribute__((aligned(64)));
static DMA_ATTR uint8_t s_rx[SD_WRITE_BURST] __attribute__((aligned(64)));

static int burst(void *ctx, uint8_t first, uint8_t *last)
{
    memset(s_tx, 0xFF, sizeof(s_tx));
    s_tx[0] = first;
    spi_transaction_t t = {.length = sizeof(s_tx) * 8, .tx_buffer = s_tx, .rx_buffer = s_rx};
    esp_err_t err = __real_spi_device_polling_transmit(ctx, &t);
    *last = s_rx[sizeof(s_rx) - 1];
    return err;
}

static void pause_step(void *ctx)
{
    (void)ctx;
    vTaskDelay(pdMS_TO_TICKS(SD_RETRY_STEP_MS));
}

static esp_err_t transmit(transmit_t fn, spi_device_handle_t dev, spi_transaction_t *t)
{
    if (s_wr.task != xTaskGetCurrentTaskHandle()) {
        return fn(dev, t);          /* no write, or another SPI device */
    }
    s_wr.dev = dev;
    while (true) {
        esp_err_t err = fn(dev, t);
        if (err == ESP_OK) {
            s_wr.sent++;
        }
        if (err != ESP_ERR_NO_MEM) {
            return err;
        }
        if (!s_wr.until) {
            s_wr.until = now_ms(NULL) + SD_RETRY_MS;
        }
        if (now_ms(NULL) >= s_wr.until) {
            static const sd_write_ops_t ops = {burst, pause_step, now_ms};
            const bool ended = !s_wr.sent || sd_write_end(&ops, dev);
            ESP_LOGE(TAG, "card write given up: not enough memory; the card is %s", ended ? "ready again" : "stuck");
            s_wr.task = NULL;       /* what follows is not part of the write any more */
            return err;
        }
        s_wr.waits++;
        pause_step(NULL);
    }
}

esp_err_t __wrap_spi_device_transmit(spi_device_handle_t dev, spi_transaction_t *t)
{
    return transmit(__real_spi_device_transmit, dev, t);
}

esp_err_t __wrap_spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *t)
{
    return transmit(__real_spi_device_polling_transmit, dev, t);
}

static int write_run(void *ctx)
{
    call_t *c = ctx;
    c->tries++;
    s_wr.sent = 0;
    s_wr.task = xTaskGetCurrentTaskHandle();
    esp_err_t err = sdspi_host_do_transaction(c->slot, c->cmd);
    s_wr.task = NULL;
    if (err != ESP_OK && err != ESP_ERR_NO_MEM) {
        s_wr.why = err;
    }
    return err;
}

/* The driver has let go of the card and the bus. */
static void write_stop(void *ctx)
{
    (void)ctx;
    if (!s_wr.dev || spi_device_acquire_bus(s_wr.dev, portMAX_DELAY) != ESP_OK) {
        return;
    }
    static const sd_write_ops_t ops = {burst, pause_step, now_ms};
    uint8_t last;
    gpio_set_level(SD_CS, 0);
    if (!sd_write_end(&ops, s_wr.dev)) {
        ESP_LOGE(TAG, "the card does not come out of a write");
    }
    gpio_set_level(SD_CS, 1);
    burst(s_wr.dev, 0xFF, &last);       /* the card lets go of its data line with a clock */
    spi_device_release_bus(s_wr.dev);
}

static esp_err_t write_blocks(int slot, sdmmc_command_t *cmd)
{
    /* The card's transactions come one at a time already (sd_bus.c), so this is the only write. */
    static const sd_retry_ops_t ops = {write_run, write_stop, pause_step, now_ms};
    call_t c = {.slot = slot, .cmd = cmd};
    s_wr.waits = 0;
    s_wr.until = 0;
    s_wr.why = ESP_OK;
    esp_err_t err = sd_retry_write(&ops, &c, ESP_ERR_NO_MEM);
    if (err != ESP_ERR_NO_MEM && s_wr.waits) {
        ESP_LOGW(TAG, "card write (CMD%u) waited %u ms for memory", (unsigned)cmd->opcode,
                 (unsigned)(s_wr.waits * SD_RETRY_STEP_MS));
    }
    if (s_wr.why != ESP_OK) {
        ESP_LOGW(TAG, "card write (CMD%u) %s on try %u, after %s", (unsigned)cmd->opcode, err ? "given up" : "worked",
                 (unsigned)c.tries, esp_err_to_name(s_wr.why));
    }
    return err;
}

/* ----------------------------------------------------------------- reads */

static int run(void *ctx)
{
    call_t *c = ctx;
    esp_err_t err = sdspi_host_do_transaction(c->slot, c->cmd);
    if (c->tries++ == 0) {
        c->why = err;
    }
    return err;
}

static void stop(void *ctx)
{
    call_t *c = ctx;
    sdmmc_command_t cmd = {.opcode = MMC_STOP_TRANSMISSION, .flags = SCF_CMD_AC | SCF_RSP_R1B, .timeout_ms = 500};
    sdspi_host_do_transaction(c->slot, &cmd);    /* a card that sends nothing calls it illegal: no matter */
}

esp_err_t sd_retry_spi_do(int slot, sdmmc_command_t *cmd)
{
    static const sd_retry_ops_t ops = {run, stop, pause_step, now_ms};
    call_t c = {.slot = slot, .cmd = cmd};
    if (sd_retry_is_write(cmd->opcode, cmd->datalen)) {
        if (s_read_failed) {
            s_read_failed = false;
            stop(&c);               /* once more: the stop after that read may have failed as well */
        }
        return write_blocks(slot, cmd);
    }
    esp_err_t err = sd_retry(&ops, &c, cmd->opcode, cmd->datalen, ESP_ERR_NO_MEM);
    if (c.tries > 1) {
        ESP_LOGW(TAG, "card read (CMD%u) %s on try %u, after %s", (unsigned)cmd->opcode, err ? "given up" : "worked",
                 (unsigned)c.tries, esp_err_to_name(c.why));
    }
    if (sd_retry_is_read(cmd->opcode, cmd->datalen) && cmd->datalen) {
        s_read_failed = err != ESP_OK;
    }
    return err;
}

/* ------------------------------------------- a failed write stays failed */

static struct {
    esp_err_t (*real)(int slot, sdmmc_command_t *cmd);
    TaskHandle_t volatile task;
    sd_keep_t keep;
} s_keep;

/* The card's do_transaction during sdmmc_write_sectors(), for a card in SD mode as in SPI mode. */
static esp_err_t noting(int slot, sdmmc_command_t *cmd)
{
    if (s_keep.task != xTaskGetCurrentTaskHandle()) {
        return s_keep.real(slot, cmd);          /* another task reads meanwhile */
    }
    const esp_err_t err = s_keep.real(slot, cmd);
    sd_keep_note(&s_keep.keep, cmd->opcode, cmd->datalen, err, cmd->error);
    return err;
}

esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t start, size_t count);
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
    s_keep.task = xTaskGetCurrentTaskHandle();
    card->host.do_transaction = noting;
    esp_err_t err = __real_sdmmc_write_sectors(card, src, start, count);
    card->host.do_transaction = s_keep.real;
    s_keep.task = NULL;
    const esp_err_t res = sd_keep_result(&s_keep.keep, err);
    if (res != err) {
        ESP_LOGE(TAG, "a card write failed (%s) and the driver called it done: reported as failed", esp_err_to_name(res));
    }
    xSemaphoreGive(lock);
    return res;
}
