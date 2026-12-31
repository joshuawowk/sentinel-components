/*
 * The card's transactions over SPI, repeated when one fails (sd_retry.h says why and how). An app cannot give ESP-IDF's
 * SPI driver the buffers it asks for: it allocates them inside each transfer, whatever the caller's buffer is. And FatFs
 * reports every failed read as the same disk error, after which the open file is unusable. So a read is made again here,
 * below FatFs, where the reason is still known.
 *
 * Want of memory in a write is met one level lower, transfer by transfer: the driver calls ESP-IDF's two transmit
 * functions with the card selected (sd_wraps.c), and a transfer that got no memory has sent nothing. Not before ESP-IDF 6:
 * there a transfer that got only one of its two buffers never frees it, so each repeat could cost more memory.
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
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sd_protocol_defs.h"
#include "sdmmc_cmd.h"
#include "sd_bus.h"
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
#define SD_RETRY_MS 0
#endif
#include "sd_retry.h"
#include "sd_wraps.h"

static const char *TAG = "sd_retry";

#define SD_CS GPIO_NUM_42      /* the card's D3 (PIN_D3 in sd.c); the driver holds it by software */

static bool s_read_failed;                  /* for good: the card may still be sending */

typedef struct {
    int slot;
    sdmmc_command_t *cmd;
    bool written;                       /* the status that tells whether a write worked */
    uint32_t tries;
    esp_err_t why;                      /* the first error */
} call_t;

static int64_t now_ms(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time() / 1000;
}

static int run(void *ctx)
{
    call_t *c = ctx;
    esp_err_t err = SD_FAULT_SD(!c->written, c->cmd, SD_FAULT_CMD(c->cmd, sdspi_host_do_transaction(c->slot, c->cmd)));
    if (err == ESP_OK && c->cmd->opcode == MMC_SEND_STATUS && c->cmd->datalen == 0 &&
        (SD_SPI_R1(c->cmd->response) & (SD_SPI_R1_CMD_CRC_ERR | SD_SPI_R1_ILLEGAL_CMD))) {
        err = ESP_ERR_INVALID_CRC;      /* the question did not arrive whole; the driver leaves that in the answer */
    }
    if (c->tries++ == 0) {
        c->why = err;
    }
    return err;
}

/* ---------------------------------------------------------------- writes */

/* The write under way. The driver lets one transaction at a time in, under its lock. */
static struct {
    spi_device_handle_t dev;        /* the card */
    esp_err_t why;                  /* the last error that was not memory */
    uint32_t waits;                 /* pauses for memory */
    int64_t until;                  /* ms: when waiting ends; 0 before the first pause */
} s_wr;

/* Whole cache lines in internal RAM: the driver uses these as they are and allocates nothing. */
static DMA_ATTR uint8_t s_tx[SD_WRITE_BURST] __attribute__((aligned(64)));
static DMA_ATTR uint8_t s_rx[SD_WRITE_BURST] __attribute__((aligned(64)));

static int burst(void *ctx, uint8_t first, uint8_t *last)
{
    memset(s_tx, 0xFF, sizeof(s_tx));
    s_tx[0] = first;
    spi_transaction_t t = {.length = sizeof(s_tx) * 8, .tx_buffer = s_tx, .rx_buffer = s_rx};
    esp_err_t err = spi_device_polling_transmit(ctx, &t);
    *last = s_rx[sizeof(s_rx) - 1];
    return err;
}

static void pause_step(void *ctx)
{
    (void)ctx;
    vTaskDelay(pdMS_TO_TICKS(SD_RETRY_STEP_MS));
}

/* sd_wraps.c calls this for each transfer of the write under way. */
static esp_err_t transmit(sd_spi_fn_t fn, spi_device_handle_t dev, spi_transaction_t *t)
{
    s_wr.dev = dev;
    while (true) {
        const esp_err_t err = SD_FAULT_SPI(fn(dev, t));
        if (err != ESP_ERR_NO_MEM) {
            return err;
        }
        if (!s_wr.until) {
            s_wr.until = now_ms(NULL) + SD_RETRY_MS;
        }
        if (now_ms(NULL) >= s_wr.until) {
            return err;             /* write_stop() brings the card out of the write */
        }
        s_wr.waits++;
        pause_step(NULL);
    }
}

/* The status after a write, read here so that an error it shows, or a damaged answer, is met by writing the blocks again.
 * ESP-IDF 6.1 reads it twice and looks at the second answer only, but reading clears it. */
static esp_err_t check_status(int slot)
{
    static const sd_retry_ops_t ops = {.run = run, .wait = pause_step, .now_ms = now_ms};
    sdmmc_command_t cmd = {.opcode = MMC_SEND_STATUS, .flags = SCF_CMD_AC | SCF_RSP_R1, .timeout_ms = 1000};
    call_t c = {.slot = slot, .cmd = &cmd, .written = true};
    const esp_err_t err = sd_retry_status(&ops, &c, ESP_ERR_NO_MEM);
    return err ? err : SD_SPI_R2(cmd.response) ? ESP_FAIL : ESP_OK;
}

static int write_run(void *ctx)
{
    call_t *c = ctx;
    c->tries++;
    sd_spi_transmit = transmit;
    sd_spi_writer = xTaskGetCurrentTaskHandle();
    esp_err_t err = SD_FAULT_CMD(c->cmd, sdspi_host_do_transaction(c->slot, c->cmd));
    sd_spi_writer = NULL;
    if (err == ESP_OK) {
        err = check_status(c->slot);
    }
    if (err != ESP_OK && err != ESP_ERR_NO_MEM) {
        s_wr.why = err;
    }
    return err;
}

/* The driver has let go of the card and the bus. */
static void write_stop(void *ctx)
{
    const call_t *c = ctx;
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
    /* What the broken block left in the status would fail a good repeat. Read until an answer is whole. */
    sdmmc_command_t cmd = {.opcode = MMC_SEND_STATUS, .flags = SCF_CMD_AC | SCF_RSP_R1, .timeout_ms = 1000};
    sd_retry_spi_do(c->slot, &cmd);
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
    if (err == ESP_ERR_NO_MEM) {
        ESP_LOGE(TAG, "card write (CMD%u) given up: not enough memory", (unsigned)cmd->opcode);
    } else if (s_wr.waits) {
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
