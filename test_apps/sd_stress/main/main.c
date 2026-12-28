/*
 * The SD card and Wi-Fi share one SDMMC controller: does the card start every time, and does the controller come back
 * when it stops (tab5_board/sd_bus.c, sd_wake.c, issue 154)? Not an app for people. Console commands:
 *
 *   starts N        restart the app N times; each start mounts the card and starts Wi-Fi together. The count is kept in the
 *                   settings. Stops at the first card in SPI mode or without a mount. "starts" shows the result.
 *   mounts N        unmount and mount N times, with the clock divider set before each mount as a fresh start has it
 *   mounts N wifi   the same with Wi-Fi scanning, and the divider as it is; a scan must still end after the last mount
 *   fix on|off      only built with -D FIX=1 (idf_fixes/esp_driver_sdmmc): the driver fixes on or off
 *   stall           stop the controller's clock by hand, then mount: with sd_bus.c it must be repaired
 *   stall wifi      the same between two scans, then scan: a command to the C6 hangs, as one to the card does in the real fault.
 *                   (Stopped while ESP-Hosted only waits for the C6, it is noticed with the next thing sent.)
 *   write           rewrite 1 MB of /sdcard/sdstress.tmp in place until the app ends
 *   tospi yes       put the card into SPI mode. It stays there until its power is cut.
 *   cut             reset the chip at once, as after a crash: with "write" running, in the middle of a transfer
 *   card            the state and the repairs so far
 * Only write and tospi, and starts for its count in the flash, change anything.
 */
#include <stdlib.h>
#include <string.h>
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/periph_ctrl.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "board.h"
#include "sapp_settings.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sapp_net.h"
#if __has_include("sdmmc_fix.h")
#include "sdmmc_fix.h"
#define HAVE_SDMMC_FIX 1
#endif

/* As in board.h; declared here so that the app also builds against components from before sd_bus.c. */
typedef struct {
    unsigned clock, reset, failed;
} repairs_t;
void repairs_api(void *out) __asm__("board_sdmmc_repairs") __attribute__((weak));

static volatile uint32_t s_scans, s_scan_errors, s_blocks, s_write_errors;
static bool s_net, s_scanning;
static volatile bool s_hold, s_held;

static repairs_t repairs(void)
{
    repairs_t r = {0};
    if (repairs_api) {
        repairs_api(&r);
    }
    return r;
}

static const char *card(void)
{
    return !board_sd_mounted() ? "none" : board_sd_is_spi() ? "SPI" : "SD";
}

static void show(void)
{
    repairs_t r = repairs();
    console_line("card %s, repairs: %s clock %u reset %u failed %u, scans %u errors %u, blocks written %u errors %u", card(),
                 repairs_api ? "built in," : "NOT BUILT IN,", r.clock, r.reset, r.failed, (unsigned)s_scans,
                 (unsigned)s_scan_errors, (unsigned)s_blocks, (unsigned)s_write_errors);
#ifdef HAVE_SDMMC_FIX
    sdmmc_fix_stats_t f;
    sdmmc_fix_get_stats(&f);
    console_line("driver fix %s: SDIO interrupts after the card's slot was removed %u", f.on ? "on" : "off",
                 (unsigned)f.io_no_slot);
#endif
}

#ifdef HAVE_SDMMC_FIX
static void cmd_fix(int argc, char **argv)
{
    if (argc > 1) {
        sdmmc_fix_set_on(!strcmp(argv[1], "on"));
    }
    show();
    console_ok("fix");
}
#endif

static void scan_task(void *arg)
{
    (void)arg;
    for (;;) {
        s_held = s_hold;
        if (s_hold) {
            vTaskDelay(1);
            continue;
        }
        if (net_state() == NET_OFF) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        wifi_scan_config_t c = {.scan_time.active = {.min = 20, .max = 40}};
        esp_err_t err = esp_wifi_scan_start(&c, true);
        if (err == ESP_OK) {
            esp_wifi_clear_ap_list();
            s_scans++;
        } else if (err == ESP_ERR_WIFI_STATE) {
            vTaskDelay(pdMS_TO_TICKS(200));     /* it is joining: no scan meanwhile */
        } else {
            s_scan_errors++;
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
}

static bool wifi_runs(void)
{
    if (!s_net) {
        s_net = true;
        net_start();
    }
    if (!s_scanning) {
        s_scanning = xTaskCreate(scan_task, "scan", 4096, NULL, 4, NULL) == pdPASS;
    }
    uint32_t n = s_scans;
    for (int i = 0; i < 200 && (s_scans == n || net_state() == NET_CONNECTING); i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return s_scans != n;
}

/* What sdmmc_ll_set_clock_div(dev, 2) writes when the driver creates the controller. */
static void divider_as_at_start(void)
{
    PERIPH_RCC_ATOMIC() {
        HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_h = 0;
        HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_n = 1;
        HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_l = 1;
        HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_cfg_update = 1;
        HP_SYS_CLKRST.peri_clk_ctrl02.reg_sdio_ls_clk_edge_cfg_update = 0;
    }
    esp_rom_delay_us(10);
}

static void cmd_mounts(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 0;
    bool wifi = argc > 2 && !strcmp(argv[2], "wifi");
    if (n < 1) {
        console_err("usage: mounts N [wifi]");
        return;
    }
    if (wifi && !wifi_runs()) {
        console_err("mounts: Wi-Fi does not run");
        return;
    }
    if (!wifi && s_net) {
        console_err("mounts: Wi-Fi runs; restart the app for mounts without it");
        return;
    }
    repairs_t before = repairs();
    unsigned good = 0, slow = 0, max = 0;
    for (int i = 0; i < n; i++) {
        board_sd_unmount();
        if (!wifi) {
            divider_as_at_start();
        }
        int64_t t = esp_timer_get_time();
        esp_err_t err = board_sd_mount();
        unsigned ms = (unsigned)((esp_timer_get_time() - t) / 1000);
        max = ms > max ? ms : max;
        slow += ms > 500;
        if (err != ESP_OK || board_sd_is_spi()) {
            console_err("mounts: FAULT in mount %d of %d: %s, card %s, %u ms", i + 1, n, esp_err_to_name(err), card(), ms);
            show();
            return;
        }
        good++;
        if (good % 100 == 0) {
            console_line("mounts: %u good", good);
        }
    }
    repairs_t r = repairs();
    if (wifi && !wifi_runs()) {
        show();
        console_err("mounts: FAULT: %u mounts good, but no scan ends any more", good);
        return;
    }
    show();
    console_ok("mounts: %u good, %u slower than 500 ms, longest %u ms, repairs %u", good, slow, max,
               r.clock + r.reset - before.clock - before.reset);
}

static void cmd_stall(int argc, char **argv)
{
    bool wifi = argc > 1 && !strcmp(argv[1], "wifi");
    if (wifi && !wifi_runs()) {
        console_err("stall: Wi-Fi does not run");
        return;
    }
    net_state_t was = net_state();
    if (wifi) {
        s_hold = true;                  /* the scan under way ends first */
        for (int i = 0; i < 5000 && !s_held; i++) {
            vTaskDelay(1);
        }
    } else {
        board_sd_unmount();
    }
    PERIPH_RCC_ATOMIC() {
        HP_SYS_CLKRST.peri_clk_ctrl01.reg_sdio_ls_clk_en = 0;
    }
    int64_t t = esp_timer_get_time();
    bool ok;
    if (wifi) {
        s_hold = false;
        ok = wifi_runs() && net_state() == was;
    } else {
        ok = board_sd_mount() == ESP_OK && !board_sd_is_spi();
    }
    show();
    if (ok) {
        console_ok("stall: works again after %u ms, Wi-Fi state %d", (unsigned)((esp_timer_get_time() - t) / 1000), net_state());
    } else {
        console_err("stall: does not work, card %s", card());
    }
}

static void write_task(void *arg)
{
    FILE *f = arg;
    enum { BLOCK = 65536 };
    uint8_t *b = heap_caps_malloc(BLOCK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    for (uint32_t n = 0; b; n++) {
        if (n % 16 == 0) {
            fseek(f, 0, SEEK_SET);
        }
        memset(b, (int)n, BLOCK);
        if (fwrite(b, 1, BLOCK, f) == BLOCK) {
            s_blocks++;
        } else {
            s_write_errors++;
            vTaskDelay(10);
        }
    }
    vTaskDelete(NULL);
}

static void cmd_write(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    static bool on;
    FILE *f = on || board_sd_mount() != ESP_OK ? NULL : fopen(BOARD_SD_MOUNT "/sdstress.tmp", "wb");
    if (!f) {
        console_err("write: %s", on ? "runs already" : "no card or no file");
        return;
    }
    setvbuf(f, NULL, _IONBF, 0);
    on = xTaskCreate(write_task, "write", 4096, f, 4, NULL) == pdPASS;
    vTaskDelay(pdMS_TO_TICKS(1000));
    show();
    console_ok("write: runs until the app ends");
}

static void cmd_tospi(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "yes")) {
        console_err("tospi: the card then stays in SPI mode until its power is cut; say: tospi yes");
        return;
    }
    board_sd_mount();                   /* powers the pads */
    board_sd_unmount();
    spi_bus_config_t bus = {.mosi_io_num = 44, .miso_io_num = 39, .sclk_io_num = 43, .quadwp_io_num = -1, .quadhd_io_num = -1};
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.gpio_cs = 42;
    dev.host_id = SPI3_HOST;
    sdspi_dev_handle_t h;
    static sdmmc_card_t c;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    esp_err_t err = spi_bus_initialize(SPI3_HOST, &bus, SDSPI_DEFAULT_DMA);
    if (err == ESP_OK && (err = sdspi_host_init_device(&dev, &h)) == ESP_OK) {
        host.slot = h;
        err = sdmmc_card_init(&host, &c);
        sdspi_host_remove_device(h);
    }
    spi_bus_free(SPI3_HOST);
    board_sd_mount();
    show();
    console_ok("tospi: %s", esp_err_to_name(err));
}

static void cmd_cut(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    console_ok("cut: resetting now");
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_rom_software_reset_system();
}

static void cmd_card(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    board_sd_mount();
    show();
    console_ok("card %s", card());
}

static void cmd_starts(int argc, char **argv)
{
    if (argc > 1) {
        cfg_set_int("st_left", atoi(argv[1]));
        cfg_set_int("st_good", 0);
        cfg_set_int("st_fixed", 0);
        cfg_set_int("st_bad", 0);
        console_ok("starts: %s", argv[1]);
        vTaskDelay(pdMS_TO_TICKS(200));
        sapp_restart();
    }
    console_ok("starts: left %d good %d repaired %d faults %d", (int)cfg_get_int("st_left", 0), (int)cfg_get_int("st_good", 0),
               (int)cfg_get_int("st_fixed", 0), (int)cfg_get_int("st_bad", 0));
}

static void one_start(int left)
{
    s_net = true;
    net_start();
    esp_err_t err = board_sd_mount();
    repairs_t r = repairs();
    if (err != ESP_OK || board_sd_is_spi()) {
        cfg_set_int("st_bad", 1);
        cfg_set_int("st_left", 0);
        ESP_LOGE("starts", "FAULT: %s, card %s; %d good before it", esp_err_to_name(err), card(), (int)cfg_get_int("st_good", 0));
        return;
    }
    cfg_set_int("st_good", cfg_get_int("st_good", 0) + 1);
    if (r.clock + r.reset) {
        cfg_set_int("st_fixed", cfg_get_int("st_fixed", 0) + 1);
    }
    cfg_set_int("st_left", left - 1);
    ESP_LOGI("starts", "good, %d left", left - 1);
    if (left > 1) {
        vTaskDelay(pdMS_TO_TICKS(1500));        /* time to stop it with "starts 0" */
        if (cfg_get_int("st_left", 0) > 0) {
            sapp_restart();
        }
    }
}

void app_main(void)
{
    static const sapp_info_t info = {.name = "SD stress", .id = "sdstress"};
    sapp_init(&info);
    if (board_init() != ESP_OK) {
        ESP_LOGE("sdstress", "board init failed");
    }
    console_register("starts", "starts [N]: N restarts, each with card and Wi-Fi together", cmd_starts);
    console_register("mounts", "mounts N [wifi]: unmount and mount N times", cmd_mounts);
    console_register("stall", "stall [wifi]: stop the SDMMC clock by hand, then use the card or Wi-Fi", cmd_stall);
    console_register("write", "write: rewrite /sdcard/sdstress.tmp until the app ends", cmd_write);
    console_register("tospi", "tospi yes: the card into SPI mode, until its power is cut", cmd_tospi);
    console_register("cut", "cut: reset the chip at once, as after a crash", cmd_cut);
    console_register("card", "card: mount, and show the state and the repairs", cmd_card);
#ifdef HAVE_SDMMC_FIX
    console_register("fix", "fix [on|off]: the SD/SDIO driver fixes", cmd_fix);
#endif
    int left = (int)cfg_get_int("st_left", 0);
    if (left > 0) {
        one_start(left);
    }
}
