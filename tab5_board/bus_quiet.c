/*
 * The ESP32-P4's AHB bus: quiet before every reset, tested at every start.
 *
 * The SD host (the card, and the ESP32-C6 with Wi-Fi), the AHB DMA (I2S, UART and copies), both USB controllers and the
 * Ethernet MAC move their data over one bus. A software reset while one of them is in the middle of a transfer can
 * leave that bus dead: from then on no transfer of any of them ends, in this app and in all that start after it. The
 * registers and the display go on working, so the card and Wi-Fi answer commands and then time out. With the AHB DMA
 * copying to or from PSRAM, one esp_restart() was enough (measured on a Tab5, ESP32-P4 v1.3). No reset of a block, of the
 * CPUs or of the digital core brought the bus back; switching the digital core's power off does, as a deep sleep does.
 *
 *   - Before a reset (board_bus_quiet(), called by board_restart() and, through the linker, by every esp_restart() and
 *     panic): stop each of these DMA engines, wait until it is off the bus, then reset its block.
 *   - At the start, before anything uses the bus: copy 64 bytes. It takes microseconds. If the copy does not end, the
 *     reset before was not ours to prepare (a watchdog, an app with older components): sleep for a millisecond,
 *     once. Unlike a reset of the whole chip, that keeps Sentinel's launch marker, so the same app starts again.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_cpu.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "hal/ahb_dma_ll.h"
#include "hal/gdma_types.h"
#include "riscv/rv_utils.h"
#include "soc/ahb_dma_reg.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/lp_clkrst_struct.h"
#include "soc/lp_system_reg.h"
#include "soc/reset_reasons.h"
#include "soc/sdmmc_reg.h"
#include "soc/soc.h"
#include "board.h"
#include "bus_quiet.h"

static const char *TAG = "bus";

/* ------------------------------------------- before a reset
 * Registers only, in IRAM: the flash cache may be off. No function of the LL headers here: the compiler may leave a
 * copy of one in flash. */

#define CH(reg0, ch) ((reg0) + (ch) * 0xC0)     /* the three channels' registers */
#define DWC_GAHBCFG  0x08
#define DWC_GRSTCTL  0x10
#define EMAC_STATUS  (DR_REG_EMAC_BASE + 0x1014)
#define EMAC_OPMODE  (DR_REG_EMAC_BASE + 0x1018)

static IRAM_ATTR bool gdma_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_ahb_pdma_sys_clk_en; }
static IRAM_ATTR void gdma_stop(void)
{
    for (int ch = 0; ch < 3; ch++) {
        REG_SET_BIT(CH(AHB_DMA_OUT_LINK_CH0_REG, ch), AHB_DMA_OUTLINK_STOP_CH0);
        REG_SET_BIT(CH(AHB_DMA_IN_LINK_CH0_REG, ch), AHB_DMA_INLINK_STOP_CH0);
    }
}
static IRAM_ATTR bool gdma_idle(void)
{
    for (int ch = 0; ch < 3; ch++) {
        if (!(REG_READ(CH(AHB_DMA_OUT_LINK_CH0_REG, ch)) & AHB_DMA_OUTLINK_PARK_CH0) ||
            !(REG_READ(CH(AHB_DMA_IN_LINK_CH0_REG, ch)) & AHB_DMA_INLINK_PARK_CH0)) {
            return false;
        }
    }
    return true;
}
static IRAM_ATTR void gdma_reset(void)
{
    HP_SYS_CLKRST.hp_rst_en1.reg_rst_en_ahb_pdma = 1;
    HP_SYS_CLKRST.hp_rst_en1.reg_rst_en_ahb_pdma = 0;
}

static IRAM_ATTR bool sd_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_sdmmc_sys_clk_en; }
static IRAM_ATTR void sd_stop(void)
{
    REG_CLR_BIT(SDHOST_CTRL_REG, BIT(25) | BIT(5));     /* its FIFO asks the DMA for nothing more */
    REG_CLR_BIT(SDHOST_BMOD_REG, SDHOST_BMOD_DE);
}
static IRAM_ATTR bool sd_idle(void)
{
    uint32_t fsm = REG_READ(SDHOST_IDSTS_REG) >> 13 & 0xF;
    return fsm <= 1 || fsm == 4 || fsm == 5;            /* idle, suspended, or waiting for the FIFO to ask */
}
static IRAM_ATTR void sd_reset(void)
{
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_sdmmc = 1;
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_sdmmc = 0;
}

static IRAM_ATTR bool usb_hs_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en; }
static IRAM_ATTR void usb_hs_stop(void) { REG_CLR_BIT(DR_REG_USB2_BASE + DWC_GAHBCFG, BIT(5) | BIT(0)); }  /* DMA, interrupts */
static IRAM_ATTR bool usb_hs_idle(void) { return REG_READ(DR_REG_USB2_BASE + DWC_GRSTCTL) >> 31; }
static IRAM_ATTR void usb_hs_reset(void)
{
    LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 1;
    LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 0;
}

static IRAM_ATTR bool usb_fs_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg11_sys_clk_en; }
static IRAM_ATTR void usb_fs_stop(void) { REG_CLR_BIT(DR_REG_USB11_BASE + DWC_GAHBCFG, BIT(5) | BIT(0)); }
static IRAM_ATTR bool usb_fs_idle(void) { return REG_READ(DR_REG_USB11_BASE + DWC_GRSTCTL) >> 31; }
static IRAM_ATTR void usb_fs_reset(void)
{
    LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg11 = 1;
    LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg11 = 0;
}

static IRAM_ATTR bool emac_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_emac_sys_clk_en; }
static IRAM_ATTR void emac_stop(void) { REG_CLR_BIT(EMAC_OPMODE, BIT(13) | BIT(1)); }     /* start/stop transmit, receive */
static IRAM_ATTR bool emac_idle(void) { return !(REG_READ(EMAC_STATUS) >> 17 & 0x3F); }    /* both "stopped" */
static IRAM_ATTR void emac_reset(void)
{
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_emac = 1;
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_emac = 0;
}

static DRAM_ATTR const bus_master_t s_masters[] = {
    {gdma_on, gdma_stop, gdma_idle, gdma_reset},
    {sd_on, sd_stop, sd_idle, sd_reset},
    {usb_hs_on, usb_hs_stop, usb_hs_idle, usb_hs_reset},
    {usb_fs_on, usb_fs_stop, usb_fs_idle, usb_fs_reset},
    {emac_on, emac_stop, emac_idle, emac_reset},
};

uint32_t IRAM_ATTR board_bus_quiet(void)
{
    static DRAM_ATTR bool s_busy;
    if (s_busy) {
        return 0;               /* a panic in here comes back on its way to its reset */
    }
    s_busy = true;
    rv_utils_intr_global_disable();
    esp_cpu_stall(!esp_cpu_get_core_id());      /* it may be about to start the next transfer */
    return bus_quiet_run(s_masters, sizeof(s_masters) / sizeof(s_masters[0]));
}

void IRAM_ATTR board_core_reset(void)
{
    board_bus_quiet();
    /* The stall outlives the reset, and the ROM needs core 0. */
    esp_cpu_unstall(!esp_cpu_get_core_id());
    esp_rom_software_reset_system();
    while (1) {
    }
}

/* The last step of every esp_restart() and of a panic. In an app sapp_core has its own (sapp.c). */
void __real_esp_restart_noos(void) __attribute__((noreturn));
void __wrap_esp_restart_noos(void) __attribute__((noreturn, weak));
void IRAM_ATTR __wrap_esp_restart_noos(void)
{
    board_bus_quiet();
    __real_esp_restart_noos();
}

/* ------------------------------------------- at the start */

static RTC_NOINIT_ATTR bus_heal_t s_heal;
static bus_start_t s_start;
static uint32_t s_why;

#define UNCACHED 0x40000000u     /* ESP-IDF 5.4.1 has no public name for it */

/* One copy of 64 bytes within the internal RAM by the AHB DMA. All through the RAM's uncached address. */
static bool copy_ends(void)
{
    static struct {
        uint32_t out[4], in[4], from[16], to[16];
    } __attribute__((aligned(128))) s_buf;
    volatile __typeof__(s_buf) *m = (volatile __typeof__(s_buf) *)((uintptr_t)&s_buf + UNCACHED);
    esp_cache_msync(&s_buf, sizeof(s_buf), ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    for (int i = 0; i < 16; i++) {
        m->from[i] = 0x5A17C3E9u * (i + 1);
        m->to[i] = 0;
    }
    m->out[0] = 0xC0000000u | 64 << 12 | 64;    /* the DMA's; the last */
    m->out[1] = (uint32_t)s_buf.from;
    m->out[2] = 0;
    m->in[0] = 0x80000000u | 64;
    m->in[1] = (uint32_t)s_buf.to;
    m->in[2] = 0;
    uint32_t gate = HP_SYS_CLKRST.soc_clk_ctrl1.reg_ahb_pdma_sys_clk_en;
    HP_SYS_CLKRST.soc_clk_ctrl1.reg_ahb_pdma_sys_clk_en = 1;
    gdma_reset();
    ahb_dma_dev_t *d = &AHB_DMA;
    ahb_dma_ll_force_enable_reg_clock(d, true);
    ahb_dma_ll_set_default_memory_range(d);
    ahb_dma_ll_rx_reset_channel(d, 0);
    ahb_dma_ll_tx_reset_channel(d, 0);
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    ahb_dma_ll_rx_connect_to_mem(d, 0, 1);
    ahb_dma_ll_tx_connect_to_mem(d, 0, 1);
#else
    ahb_dma_ll_rx_connect_to_periph(d, 0, GDMA_TRIG_PERIPH_M2M, 1);
    ahb_dma_ll_tx_connect_to_periph(d, 0, GDMA_TRIG_PERIPH_M2M, 1);
#endif
    ahb_dma_ll_rx_set_desc_addr(d, 0, (uint32_t)s_buf.in);
    ahb_dma_ll_tx_set_desc_addr(d, 0, (uint32_t)s_buf.out);
    ahb_dma_ll_rx_start(d, 0);
    ahb_dma_ll_tx_start(d, 0);
    for (int us = 0; us < 1000 && m->in[0] >> 31; us++) {
        esp_rom_delay_us(1);
    }
    bool ok = !(m->in[0] >> 31);
    for (int i = 0; i < 16; i++) {
        ok = ok && m->to[i] == 0x5A17C3E9u * (i + 1);
    }
    gdma_reset();
    HP_SYS_CLKRST.soc_clk_ctrl1.reg_ahb_pdma_sys_clk_en = gate;
    return ok;
}

/* What esp_reset_reason() will say of this start. ESP-IDF works it out later, and then clears its hint (LP_STORE6). */
static uint32_t reason_now(soc_reset_reason_t rom)
{
    uint32_t hint = REG_READ(LP_SYSTEM_REG_LP_STORE6_REG);
    uint32_t lo = hint & 0x7FFF;
    switch (rom) {
    case RESET_REASON_CORE_SW:
    case RESET_REASON_CPU0_SW:
        return hint >> 31 && lo == (hint >> 16 & 0x7FFF) && lo ? lo : ESP_RST_SW;
    case RESET_REASON_CORE_DEEP_SLEEP:
        return ESP_RST_DEEPSLEEP;
    case RESET_REASON_CPU_LOCKUP:
        return ESP_RST_CPU_LOCKUP;
    default:
        return ESP_RST_WDT;
    }
}

/* The first task to run, and none of lower priority runs on this core before it sleeps: the start after it is then this
 * app's first, crash record and all. ESP-IDF's deep sleep needs the scheduler, and the other core's too. */
static void sleep_task(void *arg)
{
    (void)arg;
    esp_rom_delay_us(2000);
    esp_sleep_enable_timer_wakeup(1000);
    esp_deep_sleep_start();
}

/* Before the constructors of drivers (ESP-Hosted starts the SD host in one), after sapp_core's of the USB controllers. */
__attribute__((constructor(102))) static void bus_test(void)
{
    soc_reset_reason_t rom = esp_rom_get_reset_reason(0);
    /* A Tab5 comes back from a deep sleep with the main watchdog's reason, not with its own. */
    bool after = rom == RESET_REASON_CORE_DEEP_SLEEP || rom == RESET_REASON_CORE_MWDT;
    s_why = reason_now(rom);
    s_start = bus_heal_step(&s_heal, copy_ends() || copy_ends(), after, &s_why);
    if (s_start == BUS_RESET) {
        ESP_EARLY_LOGW(TAG, "no DMA transfer to the SD host or USB ends: restarting the chip");
        xTaskCreatePinnedToCore(sleep_task, "bus_reset", 4096, NULL, configMAX_PRIORITIES - 1, NULL, 0);
    }
}

/* Our own reset is no news to the app or the launcher, which take a watchdog's for a crash: the reason of the start
 * before it stands. */
esp_reset_reason_t __real_esp_reset_reason(void);
esp_reset_reason_t __wrap_esp_reset_reason(void);
esp_reset_reason_t __wrap_esp_reset_reason(void)
{
    return s_start == BUS_HEALED ? (esp_reset_reason_t)s_why : __real_esp_reset_reason();
}

void board_bus_log(void)
{
    if (s_start == BUS_HEALED) {
        ESP_LOGW(TAG, "the chip's DMA bus was dead at the start; a restart of the whole chip cleared it");
    } else if (s_start == BUS_STUCK) {
        ESP_LOGE(TAG, "the chip's DMA bus is dead, and a restart did not clear it: no SD card, Wi-Fi or USB. Switch the power off and on");
    }
}
