#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "sn_time.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_ota_ops.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "nvs_flash.h"
#include "riscv/rv_utils.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/lp_clkrst_struct.h"
#include "soc/lp_system_reg.h"
#include "soc/lp_system_struct.h"
#include "soc/soc.h"
#include "soc/usb_serial_jtag_struct.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sapp_log.h"
#include "sapp_settings.h"

static const char *TAG = "sapp";

/* sapp_set_info() copies the app's info, strings and all: an app that passed a compound literal or a struct on
 * app_main's stack (gone when app_main returns) printed a garbled name (theme gallery, 2026-12-13). */
static const sapp_info_t *s_info;
static sapp_info_t s_info_copy;
static char s_info_name[48], s_info_id[24];

#define MAX_EXIT_FNS 8
static sapp_exit_fn_t s_exit_fns[MAX_EXIT_FNS];
static int s_nexit;

/*
 * USB-C from a USB device of the app's (keyboard, security key) back to the console. The computer has to see the device go: both have a
 * pull-up on the same line, and when one follows the other at once it goes on talking to the old device, which answers
 * nothing, and there is no console until somebody pulls the cable (found on a Tab5, 2027-01-01). So the line is held low for 20 ms.
 *
 * An app that leaves in order has let go before (usbhid.c), and esp_restart() comes through here. A crash and a watchdog's reset can't be
 * relied on for it, so they leave s_usb_device set, and the next start makes up for it, before anything else uses USB.
 * Registers and ROM only: see sapp_usb_hw_reset().
 */
#define USB_C_GONE_US 20000
#define USB_DEVICE_MAGIC 0x56454455u    /* "UDEV" */
static RTC_NOINIT_ATTR uint32_t s_usb_device;   /* USB_DEVICE_MAGIC: the computer last saw a device of the app's */

static void IRAM_ATTR usb_c_route_console(void)
{
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 0;
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 0;
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 1;
}

/* The values after a power-on. Without the pull-up the computer never sees the console, and neither esp_restart() nor a crash puts it back. */
static void IRAM_ATTR usb_c_pulls_default(void)
{
    USB_SERIAL_JTAG.conf0.dp_pulldown = 0;
    USB_SERIAL_JTAG.conf0.dm_pulldown = 0;
    USB_SERIAL_JTAG.conf0.dm_pullup = 0;
    USB_SERIAL_JTAG.conf0.dp_pullup = 1;
    USB_SERIAL_JTAG.conf0.pad_pull_override = 0;
}

static void IRAM_ATTR usb_c_let_go(void)
{
    if (s_usb_device != USB_DEVICE_MAGIC) {
        return;
    }
    USB_SERIAL_JTAG.conf0.dp_pullup = 0;
    USB_SERIAL_JTAG.conf0.dm_pullup = 0;
    USB_SERIAL_JTAG.conf0.dp_pulldown = 1;
    USB_SERIAL_JTAG.conf0.dm_pulldown = 1;
    USB_SERIAL_JTAG.conf0.pad_pull_override = 1;
    usb_c_route_console();
    esp_rom_delay_us(USB_C_GONE_US);
    usb_c_pulls_default();
    s_usb_device = 0;
}

/*
 * Both USB controllers to their reset state with their clocks off, and USB-C back to the
 * console. A session that crashed or restarted may have left one running - a TinyUSB
 * device on OTG FS, a USB host on the HS controller with its DMA - and their resets live in
 * LP_AON_CLKRST, which a software reset leaves alone. Register writes only: also called
 * from the panic handler (crashlog.c) and as the last step of leaving, so in IRAM.
 */
void IRAM_ATTR sapp_usb_hw_reset(void)
{
    if (HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg11_sys_clk_en) {
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg11 = 1;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg11 = 0;
        HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg11_sys_clk_en = 0;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl0.usb_otg11_48m_clk_en = 0;
    }
    if (HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en) {
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 1;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20_phy = 1;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20_phy = 0;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 0;
        HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en = 0;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.usb_otg20_phyref_clk_en = 0;
    }
    if (LP_SYS.usb_ctrl.sw_hw_usb_phy_sel || LP_SYS.usb_ctrl.sw_usb_phy_sel) {
        usb_c_route_console();
    }
}

/* Before app_main: nothing a previous session left running may run into this one. */
__attribute__((constructor(101))) static void sapp_early_usb_reset(void)
{
    sapp_usb_hw_reset();
    usb_c_let_go();
    usb_c_pulls_default();      /* whatever the last run did to them: every start of an app has its console */
}

const sapp_info_t *sapp_info(void)
{
    return s_info;
}

void sapp_on_exit(sapp_exit_fn_t fn)
{
    if (s_nexit < MAX_EXIT_FNS) {
        s_exit_fns[s_nexit++] = fn;
    }
}

/*
 * Both bits 0 (the power-on value): USB-Serial-JTAG on PHY 0 (USB-C), OTG FS on PHY 1.
 * sw_hw_usb_phy_sel = 1 hands the choice to sw_usb_phy_sel; sw_usb_phy_sel = 1 swaps them.
 * ESP-IDF v5.4.1's usb_*_ll_phy_select() fall through their `case 0`, so write the bits.
 */
void sapp_usb_c_to_console(void)
{
    usb_c_let_go();
    usb_c_route_console();
}

void sapp_usb_c_to_otg(void)
{
    /* USB-Serial-JTAG ends up on PHY 1, whose pads double as I2S pins on the Tab5: keep
     * its pull-ups and drivers off them. */
    s_usb_device = USB_DEVICE_MAGIC;
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 0;
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 1;
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 1;
}

bool sapp_usb_c_is_otg(void)
{
    return LP_SYS.usb_ctrl.sw_hw_usb_phy_sel && LP_SYS.usb_ctrl.sw_usb_phy_sel;
}

bool sapp_under_sentinel(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *fac = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    return run && run->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 && !fac;
}

/* In tab5_camera, sapp_gfx and tab5_board. Weak: NULL in an app without that component, and sapp_core needs none. */
void camera_exit_stop(void) __attribute__((weak));
void gfx_exit_hold(void) __attribute__((weak));
esp_err_t board_on_restart(void (*fn)(void)) __attribute__((weak));
uint32_t board_bus_quiet(void) __attribute__((weak));

/*
 * Before the first flash write of a way out (an exit function that saves settings, the handoff mailbox,
 * otadata): stop the camera. In a build with a cache-safe display interrupt (CONFIG_LCD_DSI_ISR_CACHE_SAFE, in
 * ESP-IDF 5.4.1 CONFIG_LCD_DSI_ISR_IRAM_SAFE; most apps set it) the camera's frame interrupt, which shares it, is
 * served while the flash cache is off too, and works on PSRAM. With ESP-IDF 6.1 and the camera streaming about 1
 * exit in 4 hung there, before esp_restart(), until the interrupt watchdog reset the chip 2.4 s later (issue 83).
 * With 5.4.1 that interrupt also calls a function in flash, so a "Cache error" panic is likelier than a hang (from
 * reading, not seen). Without the option the interrupt waits until the cache is back.
 */
void sapp_exit_begin(void)
{
    if (camera_exit_stop) {
        camera_exit_stop();
    }
}

/* The screen stays as it is from here on. esp_restart() resets the other core wherever it is and then writes
 * the cache back; the one fault recorded in that write-back had the UI task drawing through PSRAM. */
static void __attribute__((noreturn)) restart_quietly(void)
{
    if (gfx_exit_hold) {
        gfx_exit_hold();
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_restart();
}

/*
 * Leaving for Sentinel's launcher: the last step of esp_restart(), after the shutdown handlers.
 *
 * With the launch marker still set, Sentinel's bootloader (up to feature level 3) answers the end of
 * an app with a reset of the whole chip, low-power domain included, and that one can hang for good,
 * out of reach of a reset over USB (sentinel-bootloader issue 194). Without the marker it starts the launcher
 * straight away. So the app takes over what that reset is for:
 *   - it opens the PSRAM controller's clock gates, which an app built without PSRAM closes, no core
 *     reset opens again, and the launcher needs; and the main watchdog's that guards the ROM's start,
 *   - it clears the marker (LP_STORE15), so whatever the reset's reason, the launcher starts and the
 *     crash guard counts nothing,
 *   - it stops the DMA of the USB controllers, the SD card host and the rest of their bus, waits for its end and resets
 *     them (board_bus_quiet()): it would otherwise write into the launcher as it starts, and a reset in the middle of
 *     a transfer can leave that bus dead for all that follows,
 *   - it resets the digital core, not only the CPUs: the other peripherals and their DMA stop, as when the
 *     launcher starts an app. The low-power domain stays as it is.
 * In that order: whatever hangs after the marker is cleared, the next boot is the launcher. Registers only,
 * no flash, PSRAM or lock: the cache may be off, and the other core may be stopped anywhere. board_bus_quiet() stalls
 * it, so that it starts no transfer; the stall is lifted just before the core reset, because it is a register of the
 * low-power domain, which outlives that reset, and an app that leaves from core 1 would hand the ROM a core 0 that
 * never starts. Should the core reset not come, the RTC watchdog, which board_bus_quiet() arms in place of
 * the others, resets the digital core after a second and the whole chip after another one: the launcher starts.
 * A panic comes through here too, on its way to the old reset: ESP-IDF has then left its reset hint
 * (bit 31 of LP_STORE6), and the marker must stay for the bootloader to count the crash. In IRAM for the
 * same reason.
 * The old reset, of the CPUs only, gets a quiet bus too, in a panic as well.
 */
static DRAM_ATTR bool s_leaving;

/* From the panic handler (crashlog.c), first of all. ESP-IDF's hint comes late in a panic, and not at all when the
 * handler itself keeps failing: it then restarts with the other core stalled, which the old way lifts and ours does not. */
void sapp_leaving_cancel(void) { s_leaving = false; }

void __real_esp_restart_noos(void) __attribute__((noreturn));
void __wrap_esp_restart_noos(void) __attribute__((noreturn));

void IRAM_ATTR __wrap_esp_restart_noos(void)
{
    if (!s_leaving || (REG_READ(LP_SYSTEM_REG_LP_STORE6_REG) & 0x80000000u)) {
        if (board_bus_quiet) {
            board_bus_quiet();
        }
        __real_esp_restart_noos();
    }
    rv_utils_intr_global_disable();
    HP_SYS_CLKRST.soc_clk_ctrl0.reg_psram_sys_clk_en = 1;
    HP_SYS_CLKRST.peri_clk_ctrl00.reg_psram_pll_clk_en = 1;
    HP_SYS_CLKRST.peri_clk_ctrl00.reg_psram_core_clk_en = 1;
    HP_SYS_CLKRST.soc_clk_ctrl2.reg_timergrp0_apb_clk_en = 1;
    HP_SYS_CLKRST.peri_clk_ctrl20.reg_timergrp0_wdt_clk_en = 1;
    REG_WRITE(LP_SYSTEM_REG_LP_STORE15_REG, 0);
    if (board_bus_quiet) {
        board_bus_quiet();
    }
    sapp_usb_hw_reset();
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_sdmmc = 1;
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_sdmmc = 0;
    esp_cpu_unstall(!esp_cpu_get_core_id());
    esp_rom_software_reset_system();
    while (1) {
    }
}

/*
 * Return to Sentinel on the screen and from the phone (sapp_remote) can come at the same moment, on two tasks. The
 * first one runs the exit functions and restarts; the second waits here until the restart ends it. Not for ever: it may
 * hold what an exit function waits for (the UI task holds gfx_lock), and then it leaves by itself, without them. So an
 * app's exit functions together must take less than this (Audio Toolkit's, which finish a recording on the card, take
 * up to 15 s). A task that the task watchdog watches (Audio Toolkit's UI task) would set it off here, at the same 20 s in
 * most apps: it is taken off first.
 */
#define LEAVE_WAIT_MS 20000
static TaskHandle_t s_leaver;

static bool first_to_leave(void)
{
    TaskHandle_t me = xTaskGetCurrentTaskHandle(), who = NULL;
    if (__atomic_compare_exchange_n(&s_leaver, &who, me, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        return true;
    }
    if (who == me) {
        return false;                       /* an exit function that leaves by itself */
    }
    if (esp_task_wdt_status(NULL) == ESP_OK) {
        esp_task_wdt_delete(NULL);
    }
    for (int ms = 0; ms < LEAVE_WAIT_MS; ms += 100) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}

static void run_exit_fns(void)
{
    if (!first_to_leave()) {
        return;
    }
    sapp_exit_begin();
    for (int i = s_nexit - 1; i >= 0; i--) {
        s_exit_fns[i]();
    }
    s_nexit = 0;
    sapp_usb_c_to_console();
}

void sapp_restart(void)
{
    ESP_LOGW(TAG, "restarting");
    run_exit_fns();
    restart_quietly();
}

void sapp_return_to_launcher(void)
{
    ESP_LOGW(TAG, "returning to the launcher");
    run_exit_fns();
    /* A blank otadata makes Sentinel's bootloader start its launcher. */
    const esp_partition_t *otadata =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    if (otadata) {
        esp_partition_erase_range(otadata, 0, otadata->size);
    }
    s_leaving = sapp_under_sentinel();      /* another launcher keeps the plain esp_restart() */
    restart_quietly();
}

/* Any esp_restart() not made through the functions above. A panic skips shutdown handlers;
 * then the next boot fixes the mapping in sapp_init(), and Sentinel's launcher does the same
 * when it starts. */
static void on_shutdown(void)
{
    sapp_usb_c_to_console();
}

const char *sapp_reset_reason_str(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT: return "brown-out";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu lockup";
    default: return "unknown";
    }
}

void cmds_core_register(void);
void crashlog_persist(void);
void handoff_load(void);
void sapp_random_init(void);

/* The time zone, from the app's settings or the launcher's (sn_time.h): a rule with daylight saving (tz), or whole hours from
 * UTC (tz_h). An app that sets TZ itself afterwards overrides this. */
static void apply_tz(void)
{
    char own[2][SN_TZ_LEN] = {"", ""}, shared[2][SN_TZ_LEN] = {"", ""}, tz[SN_TZ_LEN];
    static const char *const keys[] = {SN_TZ_KEY, "tz_h"};
    for (int i = 0; i < 2; i++) {
        cfg_get_shared(keys[i], shared[i], SN_TZ_LEN);
        if (!cfg_is_shared(keys[i])) {
            cfg_get_str(keys[i], own[i], SN_TZ_LEN);
        }
    }
    if (sn_tz_pick(own[0], own[1], shared[0], shared[1], tz)) {
        setenv("TZ", tz, 1);
        tzset();
    }
}

int sapp_utc_offset_min(time_t t)
{
    struct tm l, g;
    localtime_r(&t, &l);
    gmtime_r(&t, &g);
    int days = l.tm_year != g.tm_year ? (l.tm_year > g.tm_year ? 1 : -1) : l.tm_yday - g.tm_yday;
    return (days * 24 + l.tm_hour - g.tm_hour) * 60 + l.tm_min - g.tm_min;
}

void sapp_set_info(const sapp_info_t *info)
{
    if (info) {
        strlcpy(s_info_name, info->name ? info->name : "", sizeof(s_info_name));
        strlcpy(s_info_id, info->id ? info->id : "", sizeof(s_info_id));
        s_info_copy = *info;                /* any later field too; the strings point at the copies */
        s_info_copy.name = s_info_name;
        s_info_copy.id = s_info_id;
        s_info = &s_info_copy;
    }
}

esp_err_t sapp_init(const sapp_info_t *info)
{
    sapp_set_info(info);
    if (LP_SYS.usb_ctrl.sw_hw_usb_phy_sel || LP_SYS.usb_ctrl.sw_usb_phy_sel) {
        sapp_usb_c_to_console();
    }
    logring_init();
    sapp_random_init();     /* before the console and the servers, which make passwords, and before the app uses the ADC */
    /* An app never erases NVS, not even when nvs_flash_init() asks for it (no free pages, or
     * pages written by a newer NVS format): that would throw away the app password, the TLS
     * and WireGuard keys and every setting without asking. The app runs on without its
     * settings (the error is returned and logged) and the user decides what to do. */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGE(TAG, "NVS unreadable (%s): not erased; settings are unavailable this run",
                 esp_err_to_name(err));
    }
    if (err == ESP_OK) {
        err = cfg_init();
        crashlog_persist();
    }
    apply_tz();
    handoff_load();         /* an argument from the app that asked the launcher to start this one */
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings unavailable: %s", esp_err_to_name(err));
    }
    esp_err_t reg = board_on_restart ? board_on_restart(on_shutdown) : esp_register_shutdown_handler(on_shutdown);
    if (reg != ESP_OK) {
        ESP_LOGE(TAG, "no shutdown handler (%s): USB-C may not be the console after a restart", esp_err_to_name(reg));
    }
    cmds_core_register();
    console_start();
    const esp_app_desc_t *d = esp_app_get_description();
    ESP_LOGI(TAG, "%s %s (%s) starting: reset %s, %s", info->name, d->version, d->project_name,
             sapp_reset_reason_str(), sapp_under_sentinel() ? "under Sentinel" : "standalone");
    return err;
}
