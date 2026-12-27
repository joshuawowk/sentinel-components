/*
 * 1. The SDMMC controller that stops answering (issue 154).
 *
 * The Tab5 has one controller: slot 0 is the microSD card, slot 1 the ESP32-C6. Seen twice, in about 270 starts: the
 * card's first transaction sets the clock divider, and the clock command after it is never taken. Nothing else was
 * using the controller (ESP-Hosted waits 1.5 s for the C6 at that moment). Every later transaction, on either slot, begins with a
 * clock command, times out on it and returns before the driver would write the divider again. So it stays that way:
 * the card fell back to SPI mode, which only a power cut ends, and Wi-Fi did not start.
 *
 * Why the command hangs is not proven; the clock the divider makes is the suspect. So the driver's transactions go
 * through here (--wrap), and only when one timed out with the controller's start bit still set:
 *   - a clock command: stop and start that clock with the divider latched again. The registers keep their values.
 *   - if that does not help, or for another command: reset the controller as the driver does after a failed
 *     transfer (state machines, FIFO, DMA; not the registers, so slot 1 keeps its settings), which drops the command.
 * Then the transaction runs once more. The command was never taken, so it did not reach the card or the C6. A card or C6
 * that is missing or does not answer leaves the start bit clear, and nothing changes for it.
 *
 * The lock keeps the other slot out meanwhile. The driver runs one transaction at a time anyway. ESP-IDF 5 also sends
 * clock commands outside its own lock (sdmmc_host_set_card_clk(), sdmmc_host_init_slot()), so there they take it too.
 *
 * 2. The card's last transfer before a restart.
 *
 * A restart does not cut the card's power. Cut off in the middle of a write over SPI, the card waits for the rest and
 * answers nothing in the next app (sd_wake.c). So esp_restart(), whoever calls it, first lets the transfer in progress
 * end, for at most FINISH_MS, and keeps other tasks from starting another. A panic skips this.
 */
#include "sd_bus.h"
#include <stdbool.h>
#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_private/periph_ctrl.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/sdmmc_struct.h"
#include "board.h"

#define FINISH_MS 1000

static const char *TAG = "sd_bus";

/* ------------------------------------------------------- the controller */

static board_sdmmc_repairs_t s_repairs;
static StaticSemaphore_t s_bus_buf, s_card_buf;
static SemaphoreHandle_t s_bus, s_card;

static SemaphoreHandle_t get(SemaphoreHandle_t *m, StaticSemaphore_t *buf)
{
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&mux);
    if (!*m) {
        *m = xSemaphoreCreateMutexStatic(buf);
    }
    portEXIT_CRITICAL(&mux);
    return *m;
}

static void bus_lock(void) { xSemaphoreTake(get(&s_bus, &s_bus_buf), portMAX_DELAY); }
static void bus_unlock(void) { xSemaphoreGive(s_bus); }

void board_sdmmc_repairs(board_sdmmc_repairs_t *out) { *out = s_repairs; }

static void restart_clock(void)
{
    PERIPH_RCC_ATOMIC() {
        HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en = 0;
    }
    esp_rom_delay_us(10);
    PERIPH_RCC_ATOMIC() {
        HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_cfg_update = 1;
    }
    esp_rom_delay_us(10);
    PERIPH_RCC_ATOMIC() {
        HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_cfg_update = 0;
        HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en = 1;
    }
    esp_rom_delay_us(10);
}

/* Wait up to 10 ms until the controller has taken the command and ended a reset. */
static bool controller_free(void)
{
    for (int i = 0; i < 1000; i++) {
        if (!SDMMC.cmd.start_command && !SDMMC.ctrl.controller_reset && !SDMMC.ctrl.fifo_reset && !SDMMC.ctrl.dma_reset) {
            return true;
        }
        esp_rom_delay_us(10);
    }
    return false;
}

/* True: the controller was stuck and works again, and the command it hung on did not run. */
static bool unstick(int slot)
{
    if (!SDMMC.cmd.start_command) {
        return false;
    }
    bool clock_cmd = SDMMC.cmd.update_clk_reg;
    ESP_LOGE(TAG, "SDMMC controller stuck (slot %d, cmd %08x status %08x clkdiv %08x clkena %08x clk01 %08x clk02 %08x)", slot,
             (unsigned)SDMMC.cmd.val, (unsigned)SDMMC.status.val, (unsigned)SDMMC.clkdiv.val, (unsigned)SDMMC.clkena.val,
             (unsigned)HP_SYS_CLKRST.peri_clk_ctrl01.val, (unsigned)HP_SYS_CLKRST.peri_clk_ctrl02.val);
    if (clock_cmd) {
        restart_clock();
        if (controller_free()) {
            s_repairs.clock++;
            ESP_LOGW(TAG, "SDMMC controller works again: clock restarted");
            return true;
        }
    }
    /* The reset is asked for before the clock runs, so a transfer that was given up cannot start now. */
    SDMMC.ctrl.controller_reset = 1;
    SDMMC.ctrl.dma_reset = 1;
    SDMMC.ctrl.fifo_reset = 1;
    restart_clock();
    if (controller_free()) {
        s_repairs.reset++;
        ESP_LOGW(TAG, "SDMMC controller works again: reset");
        return true;
    }
    s_repairs.failed++;
    ESP_LOGE(TAG, "SDMMC controller still stuck");
    return false;
}

esp_err_t __real_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd)
{
    bus_lock();
    esp_err_t err = __real_sdmmc_host_do_transaction(slot, cmd);
    if (err == ESP_ERR_TIMEOUT && unstick(slot)) {
        err = __real_sdmmc_host_do_transaction(slot, cmd);
    }
    bus_unlock();
    return err;
}

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
esp_err_t __real_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz);
esp_err_t __wrap_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz);
esp_err_t __wrap_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz)
{
    bus_lock();
    esp_err_t err = __real_sdmmc_host_set_card_clk(slot, freq_khz);
    if (err == ESP_ERR_TIMEOUT && unstick(slot)) {
        err = __real_sdmmc_host_set_card_clk(slot, freq_khz);
    }
    bus_unlock();
    return err;
}

esp_err_t __real_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *cfg);
esp_err_t __wrap_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *cfg);
esp_err_t __wrap_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *cfg)
{
    bus_lock();
    esp_err_t err = __real_sdmmc_host_init_slot(slot, cfg);
    if (err == ESP_ERR_TIMEOUT && unstick(slot)) {
        err = __real_sdmmc_host_init_slot(slot, cfg);
    }
    bus_unlock();
    return err;
}
#endif

/* ------------------------------------------- the card's last transfer */

static TaskHandle_t volatile s_leaver;      /* the task in esp_restart(): it may still use the card */

static esp_err_t card_do(esp_err_t (*fn)(int, sdmmc_command_t *), int slot, sdmmc_command_t *cmd)
{
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    if (s_leaver == me) {
        return fn(slot, cmd);
    }
    SemaphoreHandle_t m = get(&s_card, &s_card_buf);
    while (!s_leaver) {
        if (xSemaphoreTake(m, pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }
        if (s_leaver) {
            xSemaphoreGive(m);
            break;
        }
        esp_err_t err = fn(slot, cmd);
        xSemaphoreGive(m);
        return err;
    }
    /* The restart comes before this ends. An error at once would only have the app report a broken card. */
    vTaskDelay(pdMS_TO_TICKS(2 * FINISH_MS));
    return ESP_ERR_INVALID_STATE;
}

esp_err_t sd_card_do_sd(int slot, sdmmc_command_t *cmd) { return card_do(sdmmc_host_do_transaction, slot, cmd); }
esp_err_t sd_card_do_spi(int slot, sdmmc_command_t *cmd) { return card_do(sdspi_host_do_transaction, slot, cmd); }

static void finish(void)
{
    if (s_leaver == xTaskGetCurrentTaskHandle()) {
        return;         /* called twice: the card is held already, and waiting for it again would only cost FINISH_MS */
    }
    s_leaver = xTaskGetCurrentTaskHandle();
    if (xSemaphoreTake(get(&s_card, &s_card_buf), pdMS_TO_TICKS(FINISH_MS)) != pdTRUE) {
        ESP_LOGW(TAG, "restarting in the middle of a card transfer: it did not end in %d ms", FINISH_MS);
    }
}

void sd_card_finish_on_restart(void)
{
    esp_err_t err = board_on_restart(finish);       /* again: it still runs once */
    if (err == ESP_ERR_NO_MEM) {
        ESP_LOGW(TAG, "no room for a shutdown handler: a restart may cut off a card write");
    }
}
