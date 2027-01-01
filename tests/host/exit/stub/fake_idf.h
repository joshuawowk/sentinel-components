/* Stubs for test_exit.c and test_camera_exit.c: the types and names sapp_core/sapp.c, sapp_core/handoff.c and
 * tab5_camera.c use from ESP-IDF, nothing more. The other headers here only include this one. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_NVS_NO_FREE_PAGES 0x110d
#define ESP_ERR_NVS_NEW_VERSION_FOUND 0x1110
static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return "error"; }

/* FreeRTOS */
typedef uint32_t TickType_t;
typedef unsigned UBaseType_t;
typedef int BaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
void vTaskDelay(TickType_t t);

/* Flash */
typedef struct {
    int type, subtype;
    uint32_t size;
    const char *label;
} esp_partition_t;
#define ESP_PARTITION_TYPE_APP 0
#define ESP_PARTITION_TYPE_DATA 1
#define ESP_PARTITION_SUBTYPE_APP_FACTORY 0
#define ESP_PARTITION_SUBTYPE_APP_OTA_0 16
#define ESP_PARTITION_SUBTYPE_DATA_OTA 0
#define ESP_PARTITION_SUBTYPE_ANY 255
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label);
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n);
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n);
esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *src, size_t n);
const esp_partition_t *esp_ota_get_running_partition(void);
esp_err_t nvs_flash_init(void);
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0
static inline void *heap_caps_malloc(size_t n, int caps) { (void)caps; return malloc(n); }

/* The system */
typedef struct {
    char project_name[32], version[32], idf_ver[32], date[16], time[16];
} esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
void esp_restart(void) __attribute__((noreturn));
esp_err_t esp_register_shutdown_handler(void (*fn)(void));
enum {
    ESP_RST_POWERON = 1, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT,
    ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO, ESP_RST_USB, ESP_RST_JTAG, ESP_RST_EFUSE, ESP_RST_PWR_GLITCH,
    ESP_RST_CPU_LOCKUP,
};
int esp_reset_reason(void);

/* The registers sapp.c writes */
extern struct fake_hp_sys {
    struct { int reg_psram_sys_clk_en; } soc_clk_ctrl0;
    struct { int reg_usb_otg11_sys_clk_en, reg_usb_otg20_sys_clk_en; } soc_clk_ctrl1;
    struct { int reg_timergrp0_apb_clk_en; } soc_clk_ctrl2;
    struct { int reg_psram_pll_clk_en, reg_psram_core_clk_en; } peri_clk_ctrl00;
    struct { int reg_timergrp0_wdt_clk_en; } peri_clk_ctrl20;
} HP_SYS_CLKRST;
extern uint32_t fake_lp_store[16];
#define LP_SYSTEM_REG_LP_STORE6_REG 6
#define LP_SYSTEM_REG_LP_STORE15_REG 15
#define REG_READ(r) (fake_lp_store[r])
#define REG_WRITE(r, v) (fake_lp_store[r] = (v))
#define DRAM_ATTR
#define IRAM_ATTR
#define RTC_NOINIT_ATTR
void rv_utils_intr_global_disable(void);
void esp_rom_delay_us(uint32_t us);
int esp_cpu_get_core_id(void);
void esp_cpu_unstall(int core);
void esp_rom_software_reset_system(void);
struct fake_lp_aon {
    struct { int usb_otg11_48m_clk_en; } hp_usb_clkrst_ctrl0;
    struct { int rst_en_usb_otg11, rst_en_usb_otg20, rst_en_usb_otg20_phy, usb_otg20_phyref_clk_en; } hp_usb_clkrst_ctrl1;
    struct { int rst_en_sdmmc; } hp_sdmmc_emac_rst_ctrl;
};
struct fake_lp_aon *fake_lp_aon(void);      /* called before every access: the test sees each write, in order */
#define LP_AON_CLKRST (*fake_lp_aon())
extern struct fake_lp_sys { struct { int sw_hw_usb_phy_sel, sw_usb_phy_sel; } usb_ctrl; } LP_SYS;
extern struct fake_usj { struct { int usb_pad_enable, pad_pull_override, dp_pullup, dm_pullup, dp_pulldown, dm_pulldown; } conf0; } USB_SERIAL_JTAG;
typedef void *TaskHandle_t;
TaskHandle_t xTaskGetCurrentTaskHandle(void);
