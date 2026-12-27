/* Just enough ESP-IDF for tab5_board/sd_bus.c: a fake controller, clock and kernel, driven by test_sd_bus.c. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#ifndef ESP_OK
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#endif
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_TIMEOUT 0x107
#define ESP_IDF_VERSION_VAL(a, b, c) ((a) << 16 | (b) << 8 | (c))
#define ESP_LOGE(t, ...) ((void)(t), (void)snprintf(NULL, 0, __VA_ARGS__))
#define ESP_LOGW ESP_LOGE
typedef struct { int opcode; } sdmmc_command_t;
typedef struct { int width; } sdmmc_slot_config_t;
typedef int sdmmc_card_t;
typedef struct {
    union { struct { unsigned start_command : 1, update_clk_reg : 1; }; uint32_t val; } cmd;
    struct { unsigned controller_reset, fifo_reset, dma_reset; } ctrl;
    struct { uint32_t val; } status, clkdiv, clkena;
} fake_sdmmc_t;
extern fake_sdmmc_t SDMMC;
typedef struct {
    struct { uint32_t val; unsigned reg_sdio_ls_clk_en; } peri_clk_ctrl01;
    struct { uint32_t val; unsigned reg_sdio_ls_clk_edge_cfg_update; } peri_clk_ctrl02;
} fake_clk_t;
extern fake_clk_t HP_SYS_CLKRST;
#define PERIPH_RCC_ATOMIC() for (int once_ = 1; once_; once_ = 0)
void esp_rom_delay_us(unsigned us);
typedef struct { void (*callback)(void *arg); const char *name; bool skip_unhandled_events; } esp_timer_create_args_t;
typedef struct { int unused; } *esp_timer_handle_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *t);
esp_err_t esp_timer_start_periodic(esp_timer_handle_t t, uint64_t us);
int64_t esp_timer_get_time(void);
int esp_register_shutdown_handler(void (*fn)(void));
esp_err_t sdmmc_host_do_transaction(int slot, sdmmc_command_t *cmd);
esp_err_t sdspi_host_do_transaction(int slot, sdmmc_command_t *cmd);
typedef struct { int held; } StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;
typedef void *TaskHandle_t;
typedef uint32_t TickType_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
#define portMAX_DELAY 0xffffffffu
#define pdTRUE 1
#define pdMS_TO_TICKS(ms) (ms)
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b);
int xSemaphoreTake(SemaphoreHandle_t m, TickType_t t);
int xSemaphoreGive(SemaphoreHandle_t m);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
void vTaskDelay(TickType_t t);
