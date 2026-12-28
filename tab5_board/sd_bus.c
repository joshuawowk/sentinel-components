/*
 * 1. The SDMMC controller that stops answering (issue 154).
 *
 * The Tab5 has one controller: slot 0 is the microSD card, slot 1 the ESP32-C6. Seen twice, in about 270 starts: the
 * card's first transaction sets the clock divider, and the clock command after it is never taken. Nothing else was
 * using the controller (ESP-Hosted waits 1.5 s for the C6 at that moment). Every later transaction, on either slot, begins with a
 * clock command, times out on it and returns before the driver would write the divider again. So it stays that way:
 * the card fell back to SPI mode, which only a power cut ends, and Wi-Fi did not start.
 *
 * Why the command hangs is not proven; the clock the divider makes is the suspect. The driver waits 1 s for a command to
 * be taken. So its transactions go through here (--wrap), and meanwhile a timer looks at the controller ten times a second:
 *   - a command not taken for 100 ms: stop and start that clock with the divider latched again. Then the controller takes
 *     the command and the driver goes on as if nothing had happened: nothing is reset, repeated or lost, on either slot.
 *     A card that is busy can hold a command up as well. It does not mind a clock that pauses for 30 us.
 *   - if that did not help and the driver gave up: reset the controller as the driver does after a failed transfer (state
 *     machines, FIFO, DMA; not the registers). A clock command is then sent once more. A command to the card or the C6 is
 *     not. Tried on a Tab5 with a packet to the C6: the reset left the controller's settings as they were, but the
 *     repeated packet never completed and the link stayed dead. Why is not known; the C6 may have had part of the
 *     first one. So it fails, and its caller decides.
 * A card or C6 that is missing or does not answer leaves the start bit clear, and nothing changes for it.
 *
 * The lock keeps the other slot out of a repair. The driver runs one transaction at a time anyway. ESP-IDF 5 also sends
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
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/sdmmc_struct.h"
#include "board.h"

#define FINISH_MS 1000
#define LOOK_US   100000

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

static void report(const char *what, unsigned cmd)
{
    ESP_LOGW(TAG, "SDMMC controller stuck: %s (cmd %08x status %08x clkdiv %08x clkena %08x clk01 %08x clk02 %08x)", what, cmd,
             (unsigned)SDMMC.status.val, (unsigned)SDMMC.clkdiv.val, (unsigned)SDMMC.clkena.val,
             (unsigned)HP_SYS_CLKRST.peri_clk_ctrl01.val, (unsigned)HP_SYS_CLKRST.peri_clk_ctrl02.val);
}

static volatile bool s_in_driver;       /* a call into the driver is under way, so the controller exists */
static volatile uint32_t s_call;

/* Timer: has the same command of the same call been waiting since the last look? */
static void look(void *arg)
{
    (void)arg;
    static uint32_t cmd, call;
    static int64_t since;               /* 0: nothing waits. Late timer calls come close together, so go by the time. */
    if (!s_in_driver || !SDMMC.cmd.start_command) {
        since = 0;
        return;
    }
    uint32_t now = SDMMC.cmd.val;
    if (!since || now != cmd || s_call != call) {
        cmd = now;
        call = s_call;
        since = esp_timer_get_time();
        return;
    }
    if (esp_timer_get_time() - since < LOOK_US * 9 / 10) {
        return;
    }
    unsigned clk01 = (unsigned)HP_SYS_CLKRST.peri_clk_ctrl01.val, clk02 = (unsigned)HP_SYS_CLKRST.peri_clk_ctrl02.val;
    restart_clock();
    since = 0;
    for (int i = 0; i < 20; i++) {
        if (!SDMMC.cmd.start_command) {
            s_repairs.clock++;
            ESP_LOGW(TAG, "SDMMC controller works again: clock restarted (cmd %08x clkdiv %08x clkena %08x clk01 %08x clk02 %08x)",
                     (unsigned)now, (unsigned)SDMMC.clkdiv.val, (unsigned)SDMMC.clkena.val, clk01, clk02);
            return;
        }
        esp_rom_delay_us(10);
    }
}

static void enter(void)
{
    bus_lock();
    static bool on;
    if (!on) {
        static esp_timer_handle_t t;
        const esp_timer_create_args_t a = {.callback = look, .name = "sd_bus", .skip_unhandled_events = true};
        on = (t || esp_timer_create(&a, &t) == ESP_OK) && esp_timer_start_periodic(t, LOOK_US) == ESP_OK;
    }
    s_call++;
    s_in_driver = true;
}

static void leave(void)
{
    s_in_driver = false;
    bus_unlock();
}

/* The driver gave up. True: the controller was stuck and works again, and the call may be made once more. */
static bool unstick(void)
{
    if (!SDMMC.cmd.start_command) {
        return false;
    }
    bool again = SDMMC.cmd.update_clk_reg;
    unsigned cmd = (unsigned)SDMMC.cmd.val;
    s_in_driver = false;                /* the timer keeps out */
    SDMMC.ctrl.controller_reset = 1;
    SDMMC.ctrl.dma_reset = 1;
    SDMMC.ctrl.fifo_reset = 1;
    restart_clock();
    bool works = controller_free();
    *(works ? &s_repairs.reset : &s_repairs.failed) += 1;
    report(works ? "works again after a reset" : "a reset does not help", cmd);
    s_in_driver = true;
    return works && again;
}

esp_err_t __real_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd)
{
    enter();
    esp_err_t err = __real_sdmmc_host_do_transaction(slot, cmd);
    if (err == ESP_ERR_TIMEOUT && unstick()) {
        err = __real_sdmmc_host_do_transaction(slot, cmd);
    }
    leave();
    return err;
}

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
esp_err_t __real_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz);
esp_err_t __wrap_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz);
esp_err_t __wrap_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz)
{
    enter();
    esp_err_t err = __real_sdmmc_host_set_card_clk(slot, freq_khz);
    if (err == ESP_ERR_TIMEOUT && unstick()) {
        err = __real_sdmmc_host_set_card_clk(slot, freq_khz);
    }
    leave();
    return err;
}

esp_err_t __real_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *cfg);
esp_err_t __wrap_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *cfg);
esp_err_t __wrap_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *cfg)
{
    enter();
    esp_err_t err = __real_sdmmc_host_init_slot(slot, cfg);
    if (err == ESP_ERR_TIMEOUT && unstick()) {
        err = __real_sdmmc_host_init_slot(slot, cfg);
    }
    leave();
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

static uint32_t s_nomem;                    /* the card's transactions one at a time, but a restart's beside them */

uint32_t board_sd_nomem_count(void) { return __atomic_load_n(&s_nomem, __ATOMIC_RELAXED); }

/* Counted here and not in sd_retry_spi_do(), which also asks for the status inside a write that then works. */
esp_err_t sd_card_do_spi(int slot, sdmmc_command_t *cmd)
{
    const esp_err_t err = card_do(sd_retry_spi_do, slot, cmd);
    if (err == ESP_ERR_NO_MEM) {
        __atomic_fetch_add(&s_nomem, 1, __ATOMIC_RELAXED);
    }
    return err;
}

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
