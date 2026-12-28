/*
 * tab5_board/sd_bus.c over a fake SDMMC controller. A controller that stopped taking commands gets its clock back while
 * the driver still waits, so each command runs once, on both slots. After a reset only a clock command is repeated:
 * a repeated packet killed the link to the C6. An ordinary timeout (no card, no C6) is left alone, and before a
 * restart the card's transfer ends and no other starts.
 */
#include <string.h>
#include "fake.h"
#include "board.h"
#include "t.h"

fake_sdmmc_t SDMMC;
fake_clk_t HP_SYS_CLKRST;
static enum { RUNS, CLOCK_HELPS, RESET_HELPS, DEAD } s_hw;
static int s_retried;           /* what sd_retry_spi_do() ends with, after all its tries */
static int s_calls, s_missing, s_data_cmd, s_ran, s_waited, s_gated, s_latched, s_late;
static int64_t s_now;
static void (*s_look)(void *arg);
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *t) { CHECK(!s_look); s_look = a->callback; *t = (void *)1; return ESP_OK; }
esp_err_t esp_timer_start_periodic(esp_timer_handle_t t, uint64_t us) { CHECK(t && us == 100000); return ESP_OK; }
int64_t esp_timer_get_time(void) { return s_now; }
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
    if (s_hw == CLOCK_HELPS || (s_hw == RESET_HELPS && SDMMC.ctrl.controller_reset)) {
        s_ran += SDMMC.cmd.start_command;       /* as on the Tab5: a reset does not take the command back */
        SDMMC.cmd.start_command = 0;
        memset(&SDMMC.ctrl, 0, sizeof(SDMMC.ctrl));
        s_hw = RUNS;
    }
}

/* The driver: sends a command, waits up to 1 s until it is taken. The timer fires meanwhile. */
static esp_err_t drive(void)
{
    s_calls++;
    if (s_hw != RUNS) {
        SDMMC.cmd.start_command = 1;
        SDMMC.cmd.update_clk_reg = !s_data_cmd;
        for (int i = 0; i < 10 && SDMMC.cmd.start_command; i++) {
            s_now += 100000;
            if (!s_late || i == 5) {            /* late: all its calls come at once */
                for (int k = 0; k <= (s_late ? 5 : 0); k++) {
                    s_look(NULL);
                }
            }
        }
        return SDMMC.cmd.start_command ? ESP_ERR_TIMEOUT : ESP_OK;
    }
    s_ran++;
    if (s_during) {
        s_during();
    }
    return s_missing ? ESP_ERR_TIMEOUT : ESP_OK;
}

esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t __real_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t __real_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd) { (void)slot; (void)cmd; return drive(); }
esp_err_t sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd) { return __wrap_sdmmc_host_do_transaction(slot, cmd); }
esp_err_t sd_retry_spi_do(int slot, sdmmc_command_t *cmd) { (void)slot; (void)cmd; esp_err_t err = drive(); return s_retried ? s_retried : err; }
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
    s_calls = s_missing = s_data_cmd = s_ran = s_waited = s_gated = s_latched = s_late = 0;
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
        for (int data = 0; data < 2; data++) {
            reset(CLOCK_HELPS);         /* the driver does not even notice, and the command runs once */
            s_data_cmd = data;
            int64_t t = s_now;
            CHECK(sdmmc_host_do_transaction(slot, &cmd) == ESP_OK && s_calls == 1 && s_ran == 1);
            CHECK(s_now - t <= 300000);
            board_sdmmc_repairs(&r);
            CHECK(r.clock == 1 && r.reset == 0 && r.failed == 0);
            CHECK(HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en && !HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_cfg_update);

            reset(RESET_HELPS);         /* a clock command once more; a packet not, and its sender hears of it */
            s_data_cmd = data;
            CHECK(sdmmc_host_do_transaction(slot, &cmd) == (data ? ESP_ERR_TIMEOUT : ESP_OK));
            CHECK(s_calls == (data ? 1 : 2) && s_ran == (data ? 1 : 2));
            board_sdmmc_repairs(&r);
            CHECK(r.clock == 0 && r.reset == 1 && r.failed == 0);
            CHECK(sdmmc_host_do_transaction(slot, &cmd) == ESP_OK);
        }
    }

    reset(CLOCK_HELPS);                 /* timer calls that come late and together are not taken for 100 ms */
    s_late = 1;
    s_look(NULL);
    CHECK(sdmmc_host_do_transaction(0, &cmd) == ESP_OK);
    CHECK(s_repairs.clock == 0 && s_repairs.reset == 1);

    reset(RUNS);                        /* between calls the timer leaves the controller alone */
    SDMMC.cmd.start_command = 1;
    for (int i = 0; i < 5; i++) {
        s_now += 100000;
        s_look(NULL);
    }
    CHECK(!s_gated);

    reset(DEAD);                        /* the old error, once, and the next one is tried again */
    CHECK(sdmmc_host_do_transaction(0, &cmd) == ESP_ERR_TIMEOUT && s_calls == 1);
    board_sdmmc_repairs(&r);
    CHECK(r.failed == 1 && HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en);
    CHECK(sdmmc_host_do_transaction(1, &cmd) == ESP_ERR_TIMEOUT && s_calls == 2);

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
    reset(CLOCK_HELPS);
    CHECK(__wrap_sdmmc_host_set_card_clk(0, 400) == ESP_OK && s_calls == 1);
    reset(RESET_HELPS);
    CHECK(__wrap_sdmmc_host_init_slot(1, NULL) == ESP_OK && s_calls == 2);
#endif

    /* Transfers given up for want of memory are counted, whatever the command; nothing else is. */
    reset(RUNS);
    CHECK(board_sd_nomem_count() == 0);
    s_retried = ESP_ERR_NO_MEM;
    static const int ops[] = {17, 18, 24, 25, 13};
    for (unsigned i = 0; i < 5; i++) {
        cmd.opcode = ops[i];
        CHECK(sd_card_do_spi(0, &cmd) == ESP_ERR_NO_MEM && board_sd_nomem_count() == i + 1);
    }
    s_retried = ESP_ERR_TIMEOUT;
    CHECK(sd_card_do_spi(0, &cmd) == ESP_ERR_TIMEOUT && board_sd_nomem_count() == 5);
    s_retried = 0;
    CHECK(sd_card_do_spi(0, &cmd) == ESP_OK && sd_card_do_sd(0, &cmd) == ESP_OK && board_sd_nomem_count() == 5);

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
