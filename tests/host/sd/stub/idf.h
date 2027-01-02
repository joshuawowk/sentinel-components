/* What tab5_board/sd.c takes from ESP-IDF, for test_sd.c, which defines the functions. Every header that it includes is this one. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_RESPONSE 0x108
#define ESP_ERR_INVALID_CRC 0x109
#define ESP_LOGI(t, ...) ((void)(t))
#define ESP_LOGW(t, ...) ((void)(t))

typedef int SemaphoreHandle_t, StaticSemaphore_t, portMUX_TYPE;
typedef void *TaskHandle_t;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portMAX_DELAY 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
#define pdMS_TO_TICKS(ms) (ms)
int xSemaphoreCreateMutexStatic(StaticSemaphore_t *b);
void xSemaphoreTake(SemaphoreHandle_t s, int ticks);
void xSemaphoreGive(SemaphoreHandle_t s);
static inline void vTaskDelay(int t) { (void)t; }
static inline void esp_rom_delay_us(int us) { (void)us; }

#define MALLOC_CAP_DMA 1
#define MALLOC_CAP_INTERNAL 2
#define MALLOC_CAP_SPIRAM 4
void *heap_caps_aligned_alloc(size_t align, size_t size, int caps);

#define GPIO_MODE_OUTPUT 1
static inline int gpio_reset_pin(int p) { return p; }
static inline int gpio_set_level(int p, int v) { return p + v; }
static inline int gpio_get_level(int p) { (void)p; return 0; }
static inline int gpio_input_enable(int p) { return p; }
static inline int gpio_set_direction(int p, int m) { return p + m; }

typedef void *sd_pwr_ctrl_handle_t;
typedef struct {
    int ldo_chan_id;
} sd_pwr_ctrl_ldo_config_t;
static inline esp_err_t sd_pwr_ctrl_new_on_chip_ldo(const sd_pwr_ctrl_ldo_config_t *c, sd_pwr_ctrl_handle_t *h)
{
    *h = (void *)(uintptr_t)c->ldo_chan_id;
    return ESP_OK;
}

typedef struct {
    int opcode;
} sdmmc_command_t;
typedef struct {
    int slot, max_freq_khz;
    uint32_t flags;
    sd_pwr_ctrl_handle_t pwr_ctrl_handle;
    esp_err_t (*do_transaction)(int slot, sdmmc_command_t *cmd);
    esp_err_t (*deinit_p)(int slot);
} sdmmc_host_t;
typedef struct {
    int clk, cmd, d0, d1, d2, d3, width;
    uint32_t flags;
} sdmmc_slot_config_t;
typedef struct {
    sdmmc_host_t host;
    struct {
        int64_t capacity;
        int sector_size;
    } csd;
    struct {
        int mfg_id, oem_id, revision, serial, date;
        char name[8];
    } cid;
    uint32_t is_mem, is_mmc;
} sdmmc_card_t;
#define SDMMC_HOST_SLOT_0 0
#define SDMMC_HOST_FLAG_DEINIT_ARG 1
#define SDMMC_SLOT_FLAG_INTERNAL_PULLUP 1
#define SDMMC_FREQ_HIGHSPEED 40000
#define SDMMC_FREQ_DEFAULT 20000
#define SDMMC_FREQ_PROBING 400
#define SDMMC_HOST_DEFAULT() {.slot = 1}
#define SDMMC_SLOT_CONFIG_DEFAULT() {.width = 4}
esp_err_t sdmmc_host_init(void);
esp_err_t sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *c);
esp_err_t sdmmc_host_deinit_slot(int slot);
esp_err_t sdmmc_card_init(const sdmmc_host_t *host, sdmmc_card_t *card);
esp_err_t sdmmc_get_status(sdmmc_card_t *card);
esp_err_t sdmmc_read_sectors(sdmmc_card_t *card, void *dst, size_t sector, size_t n);
esp_err_t sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t sector, size_t n);

#define SPI3_HOST 2
#define SDSPI_DEFAULT_DMA 0
#define SDSPI_HOST_DEFAULT() {.slot = 2}
#define SDSPI_DEVICE_CONFIG_DEFAULT() {0}
typedef void *spi_device_handle_t;
typedef struct {
    int length;
} spi_transaction_t;
typedef struct {
    int mosi_io_num, miso_io_num, sclk_io_num, quadwp_io_num, quadhd_io_num, max_transfer_sz;
} spi_bus_config_t;
typedef struct {
    int gpio_cs, host_id;
} sdspi_device_config_t;
static inline esp_err_t spi_bus_initialize(int h, const spi_bus_config_t *c, int dma) { (void)h; (void)c; (void)dma; return ESP_OK; }
static inline esp_err_t spi_bus_free(int h) { (void)h; return ESP_OK; }

typedef void *i2c_master_bus_handle_t;

typedef unsigned char BYTE;
typedef struct {
    bool format_if_mount_failed;
    int max_files;
    size_t allocation_unit_size;
} esp_vfs_fat_sdmmc_mount_config_t;
esp_err_t esp_vfs_fat_sdmmc_mount(const char *at, const sdmmc_host_t *h, const sdmmc_slot_config_t *s, const esp_vfs_fat_sdmmc_mount_config_t *c,
                                  sdmmc_card_t **out);
esp_err_t esp_vfs_fat_sdspi_mount(const char *at, const sdmmc_host_t *h, const sdspi_device_config_t *s, const esp_vfs_fat_sdmmc_mount_config_t *c,
                                  sdmmc_card_t **out);
esp_err_t esp_vfs_fat_sdcard_unmount(const char *at, sdmmc_card_t *card);
static inline esp_err_t esp_vfs_fat_unregister_path(const char *at) { (void)at; return ESP_OK; }
static inline BYTE ff_diskio_get_pdrv_card(const sdmmc_card_t *c) { (void)c; return 0; }
static inline void ff_diskio_unregister(BYTE d) { (void)d; }
static inline int f_mount(void *fs, const char *drv, BYTE now) { (void)fs; (void)drv; return now; }
