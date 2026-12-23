/* Stubs for test_camera_exit.c: what tab5_camera.c uses beyond exit/stub. The other headers here only include
 * this one. */
#pragma once
#include "fake_idf.h"
#include "esp_log.h"

typedef struct { int n; } StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;
typedef void *QueueHandle_t;
typedef void *TaskHandle_t;
SemaphoreHandle_t xSemaphoreCreateBinary(void);
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *b);
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
void vSemaphoreDelete(SemaphoreHandle_t s);
QueueHandle_t xQueueCreate(int n, size_t size);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
void xQueueReset(QueueHandle_t q);
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int stack, void *arg, UBaseType_t prio,
                                   TaskHandle_t *out, int core);
void vTaskDelete(TaskHandle_t t);
UBaseType_t uxTaskPriorityGet(TaskHandle_t t);

#define ESP_RETURN_ON_ERROR(x, tag, ...) do { esp_err_t e_ = (x); if (e_) { ESP_LOGE(tag, __VA_ARGS__); return e_; } } while (0)
#define ESP_RETURN_ON_FALSE(c, e, tag, ...) do { if (!(c)) { ESP_LOGE(tag, __VA_ARGS__); return (e); } } while (0)
#define ESP_GOTO_ON_ERROR(x, l, tag, ...) do { ret = (x); if (ret) { ESP_LOGE(tag, __VA_ARGS__); goto l; } } while (0)
#define ESP_GOTO_ON_FALSE(c, e, l, tag, ...) do { if (!(c)) { ESP_LOGE(tag, __VA_ARGS__); ret = (e); goto l; } } while (0)

typedef void *esp_ldo_channel_handle_t;
typedef struct { int chan_id, voltage_mv; } esp_ldo_channel_config_t;
esp_err_t esp_ldo_acquire_channel(const esp_ldo_channel_config_t *c, esp_ldo_channel_handle_t *out);
typedef void *i2c_master_bus_handle_t;
esp_err_t i2c_master_probe(i2c_master_bus_handle_t bus, int addr, int ms);
i2c_master_bus_handle_t board_i2c(void);
void board_camera_reset(void);
int board_display_dma_core(void);

#define ESP_VIDEO_MIPI_CSI_DEVICE_NAME "/dev/video0"
typedef struct {
    struct { bool init_sccb; int freq; void *i2c_handle; } sccb_config;
    int reset_pin, pwdn_pin;
    bool dont_init_ldo;
} esp_video_init_csi_config_t;
typedef struct { const esp_video_init_csi_config_t *csi; } esp_video_init_config_t;
esp_err_t esp_video_init(const esp_video_init_config_t *c);

/* The CSI bridge */
#define MIPI_CSI_BRG_LL_GET_HW(id) (id)
void fake_brg_enable(bool en);
#define mipi_csi_brg_ll_enable(dev, en) ((void)(dev), fake_brg_enable(en))
