/*
 * tab5_board/sd_bus.c over a fake SDMMC controller: a controller that stopped taking commands is brought back for both
 * slots and the transaction runs once more, an ordinary timeout (no card, no C6) is left alone, and before a restart
 * the card's transfer ends and no other starts.
 */
#include <string.h>
#include "fake.h"
#include "board.h"
#include "t.h"

fake_sdmmc_t SDMMC;
fake_clk_t HP_SYS_CLKRST;
static enum { RUNS, CLOCK_HELPS, RESET_HELPS, DEAD } s_hw;
static int s_calls, s_missing, s_data_cmd, s_ran_stale, s_waited, s_gated, s_latched;
static void *s_me = (void *)1;
static void (*s_shutdown)(void);
static void (*s_during)(void);

/* The hardware moves on while the code waits. */
void esp_rom_delay_us(unsigned us)
{
    (void)us;
    s_gated |= !HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en;
    s_latched |= HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_cfg_update;
    if (!HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en || !s_gated || !s_latched || s_hw == DEAD) {
        return;
    }
    if (SDMMC.ctrl.controller_reset) {
        memset(&SDMMC.ctrl, 0, sizeof(SDMMC.ctrl));
        SDMMC.cmd.start_command = 0;
        s_hw = RUNS;
    } else if (s_hw == CLOCK_HELPS) {
        s_ran_stale += SDMMC.cmd.start_command && !SDMMC.cmd.update_clk_reg;
        SDMMC.cmd.start_command = 0;
        s_hw = RUNS;
    }
}

static esp_err_t drive(void)
{
    s_calls++;
    if (s_hw != RUNS) {
        SDMMC.cmd.start_command = 1;
        SDMMC.cmd.update_clk_reg = !s_data_cmd;
        return ESP_ERR_TIMEOUT;
    }
    if (s_during) {
        s_during();
    }
    return s_missing ? ESP_ERR_TIMEOUT : ESP_OK;
}

esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t __real_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t __real_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd) { (void)slot; (void)cmd; return drive(); }
esp_err_t sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd) { return __wrap_sdmmc_host_do_transaction(slot, cmd); }
esp_err_t sdspi_host_do_transaction(int slot, sdmmc_command_t *cmd) { (void)slot; (void)cmd; return drive(); }
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
esp_err_t __wrap_sdmmc_host_set_card_clk(int slot, uint32_t khz);
esp_err_t __real_sdmmc_host_set_card_clk(int slot, uint32_t khz);
esp_err_t __real_sdmmc_host_set_card_clk(int slot, uint32_t khz) { (void)slot; (void)khz; return drive(); }
esp_err_t __wrap_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *c);
esp_err_t __real_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *c);
esp_err_t __real_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *c) { (void)slot; (void)c; return drive(); }
#endif

SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b) { b->held = 0; return b; }
int xSemaphoreTake(SemaphoreHandle_t m, TickType_t t)
{
    if (m->held) {
        CHECK(t != portMAX_DELAY);      /* nobody would ever give it: a deadlock */
        s_waited += (int)t;
        return 0;
    }
    m->held = 1;
    return pdTRUE;
}
int xSemaphoreGive(SemaphoreHandle_t m) { CHECK(m->held); m->held = 0; return pdTRUE; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return s_me; }
void vTaskDelay(TickType_t t) { s_waited += (int)t; }
int board_on_restart(void (*fn)(void))
{
    if (s_shutdown == fn) {
        return ESP_ERR_INVALID_STATE;
    }
    s_shutdown = fn;
    return ESP_OK;
}

#include "../../tab5_board/sd_bus.c"

static void reset(int hw)
{
    memset(&SDMMC, 0, sizeof(SDMMC));
    memset(&s_repairs, 0, sizeof(s_repairs));
    HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en = 1;
    HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_cfg_update = 0;
    s_hw = hw;
    s_calls = s_missing = s_data_cmd = s_ran_stale = s_waited = s_gated = s_latched = 0;
}

static void leave_meanwhile(void)
{
    s_during = NULL;
    s_me = (void *)2;
    s_shutdown();                       /* another task calls esp_restart() while this one is in a transfer */
    CHECK(s_waited == FINISH_MS);       /* it waits for the transfer, and not forever */
    s_me = (void *)1;
}

int main(void)
{
    sdmmc_command_t cmd = {0};
    board_sdmmc_repairs_t r;

    reset(RUNS);
    CHECK(sdmmc_host_do_transaction(0, &cmd) == ESP_OK && s_calls == 1);
    CHECK(!s_gated);

    reset(RUNS);                        /* no card, or no C6: once, and the controller is left alone */
    s_missing = 1;
    CHECK(sdmmc_host_do_transaction(0, &cmd) == ESP_ERR_TIMEOUT && s_calls == 1);
    CHECK(!s_gated && !SDMMC.ctrl.controller_reset);

    for (int slot = 0; slot < 2; slot++) {
        reset(CLOCK_HELPS);
        CHECK(sdmmc_host_do_transaction(slot, &cmd) == ESP_OK && s_calls == 2);
        board_sdmmc_repairs(&r);
        CHECK(r.clock == 1 && r.reset == 0 && r.failed == 0);
        CHECK(HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en && !HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_cfg_update);

        reset(RESET_HELPS);
        CHECK(sdmmc_host_do_transaction(slot, &cmd) == ESP_OK && s_calls == 2);
        board_sdmmc_repairs(&r);
        CHECK(r.clock == 0 && r.reset == 1 && r.failed == 0);
    }

    reset(CLOCK_HELPS);                 /* a transfer the driver gave up must not start after all */
    s_data_cmd = 1;
    CHECK(sdmmc_host_do_transaction(1, &cmd) == ESP_OK && s_calls == 2);
    CHECK(s_ran_stale == 0);

    reset(DEAD);                        /* the old error, once, and the next one is tried again */
    CHECK(sdmmc_host_do_transaction(0, &cmd) == ESP_ERR_TIMEOUT && s_calls == 1);
    board_sdmmc_repairs(&r);
    CHECK(r.failed == 1 && HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en);
    CHECK(sdmmc_host_do_transaction(1, &cmd) == ESP_ERR_TIMEOUT && s_calls == 2);

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
    reset(CLOCK_HELPS);
    CHECK(__wrap_sdmmc_host_set_card_clk(0, 400) == ESP_OK && s_calls == 2);
    reset(RESET_HELPS);
    CHECK(__wrap_sdmmc_host_init_slot(1, NULL) == ESP_OK && s_calls == 2);
#endif

    reset(RUNS);
    sd_card_finish_on_restart();
    sd_card_finish_on_restart();
    CHECK(sd_card_do_sd(0, &cmd) == ESP_OK && sd_card_do_spi(0, &cmd) == ESP_OK && s_calls == 2);
    s_during = leave_meanwhile;
    CHECK(sd_card_do_spi(0, &cmd) == ESP_OK && s_calls == 3);       /* the transfer in progress ends as usual */
    CHECK(sd_card_do_spi(0, &cmd) == ESP_ERR_INVALID_STATE && s_calls == 3);
    CHECK(sd_card_do_sd(0, &cmd) == ESP_ERR_INVALID_STATE && s_calls == 3);
    CHECK(sdmmc_host_do_transaction(1, &cmd) == ESP_OK);            /* the C6 is not held up */
    s_me = (void *)2;
    CHECK(sd_card_do_sd(0, &cmd) == ESP_OK);                        /* the leaving task may still use the card */
    s_waited = 0;
    s_shutdown();                                                   /* called twice: no second wait */
    s_shutdown();
    CHECK(s_waited == 0);
    return DONE();
}
