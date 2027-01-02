/* Just enough ESP-IDF and esp_codec_dev for tab5_audio.c, driven by test_audio_stop.c. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_TIMEOUT 0x107
#define ESP_LOGE(t, ...) ((void)(t), (void)snprintf(NULL, 0, __VA_ARGS__))
#define ESP_LOGW ESP_LOGE
#define ESP_LOGI ESP_LOGE
#define ESP_RETURN_ON_ERROR(x, t, ...) do { esp_err_t e_ = (x); if (e_ != ESP_OK) { ESP_LOGE(t, __VA_ARGS__); return e_; } } while (0)
#define ESP_RETURN_ON_FALSE(x, e, t, ...) do { if (!(x)) { ESP_LOGE(t, __VA_ARGS__); return e; } } while (0)

typedef struct { int held; } *SemaphoreHandle_t;
typedef uint32_t TickType_t;
typedef int BaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) (ms)
SemaphoreHandle_t xSemaphoreCreateMutex(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
void vTaskDelay(TickType_t t);
TickType_t xTaskGetTickCount(void);

/* I2S: the settings' contents do not matter here. */
typedef struct { bool on; } *i2s_chan_handle_t;
typedef struct { bool auto_clear; int dma_desc_num, dma_frame_num; } i2s_chan_config_t;
typedef struct { int mclk, bclk, ws, dout, din; } i2s_std_gpio_config_t;
typedef struct { int clk_cfg, slot_cfg; i2s_std_gpio_config_t gpio_cfg; } i2s_std_config_t;
typedef struct {
    struct { uint32_t sample_rate_hz; int clk_src, mclk_multiple, bclk_div; } clk_cfg;
    struct { int data_bit_width, slot_bit_width, slot_mode, slot_mask, ws_width; bool ws_pol, bit_shift, left_align, big_endian,
             bit_order_lsb, skip_mask; int total_slot; } slot_cfg;
    i2s_std_gpio_config_t gpio_cfg;
} i2s_tdm_config_t;
enum { I2S_NUM_1, I2S_ROLE_MASTER, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO, I2S_CLK_SRC_DEFAULT, I2S_MCLK_MULTIPLE_256,
       I2S_SLOT_BIT_WIDTH_AUTO, I2S_TDM_SLOT0 = 1, I2S_TDM_SLOT1 = 2, I2S_TDM_SLOT2 = 4, I2S_TDM_SLOT3 = 8,
       I2S_TDM_AUTO_WS_WIDTH = 0, I2S_TDM_AUTO_SLOT_NUM = 0 };
#define I2S_CHANNEL_DEFAULT_CONFIG(p, r) {.dma_desc_num = (p) + (r)}
#define I2S_STD_CLK_DEFAULT_CONFIG(r) (int)(r)
#define I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(b, m) ((b) + (m))
esp_err_t i2s_new_channel(const i2s_chan_config_t *c, i2s_chan_handle_t *tx, i2s_chan_handle_t *rx);
#define i2s_channel_init_std_mode(c, cfg) ((void)(cfg), ESP_OK)
#define i2s_channel_init_tdm_mode(c, cfg) ((void)(cfg), ESP_OK)
esp_err_t i2s_channel_enable(i2s_chan_handle_t c);
esp_err_t i2s_del_channel(i2s_chan_handle_t c);
esp_err_t i2s_channel_disable(i2s_chan_handle_t c);
esp_err_t i2s_channel_read(i2s_chan_handle_t c, void *b, size_t n, size_t *done, uint32_t ms);
esp_err_t i2s_channel_write(i2s_chan_handle_t c, const void *b, size_t n, size_t *done, uint32_t ms);

typedef int audio_codec_data_if_t, audio_codec_ctrl_if_t, audio_codec_gpio_if_t, audio_codec_if_t;
typedef struct { int port; void *rx_handle, *tx_handle; } audio_codec_i2s_cfg_t;
typedef struct { int port, addr; void *bus_handle; } audio_codec_i2c_cfg_t;
typedef struct { const int *ctrl_if, *gpio_if; int codec_mode; bool master_mode; int pa_pin;
                 struct { float pa_voltage, codec_dac_voltage; } hw_gain; } es8388_codec_cfg_t;
typedef struct { const int *ctrl_if; int mic_selected; } es7210_codec_cfg_t;
typedef struct { int dev_type; const int *codec_if, *data_if; } esp_codec_dev_cfg_t;
typedef struct { int bits_per_sample, channel; uint32_t sample_rate; } esp_codec_dev_sample_info_t;
typedef struct { bool open; } *esp_codec_dev_handle_t;
enum { ES8388_CODEC_DEFAULT_ADDR = 0x20, ES7210_CODEC_DEFAULT_ADDR = 0x80, ESP_CODEC_DEV_WORK_MODE_DAC = 1, ESP_CODEC_DEV_TYPE_OUT,
       ESP_CODEC_DEV_TYPE_IN, ES7210_SEL_MIC1 = 1, ES7210_SEL_MIC2 = 2, ES7210_SEL_MIC3 = 4, ES7210_SEL_MIC4 = 8,
       ESP_CODEC_DEV_OK = 0 };
extern const int fake_if;
extern int fake_deleted;                /* codec interfaces deleted */
#define audio_codec_delete_codec_if(p) ((void)(p), fake_deleted++)
#define audio_codec_delete_ctrl_if(p) ((void)(p), fake_deleted++)
#define audio_codec_delete_gpio_if(p) ((void)(p), fake_deleted++)
#define audio_codec_delete_data_if(p) ((void)(p), fake_deleted++)
#define audio_codec_new_i2s_data(c) ((void)(c), &fake_if)
#define audio_codec_new_i2c_ctrl(c) ((void)(c), &fake_if)
#define audio_codec_new_gpio() (&fake_if)
#define es8388_codec_new(c) ((void)(c), &fake_if)
#define es7210_codec_new(c) ((void)(c), &fake_if)
esp_codec_dev_handle_t esp_codec_dev_new(const esp_codec_dev_cfg_t *c);
int esp_codec_dev_open(esp_codec_dev_handle_t d, const esp_codec_dev_sample_info_t *i);
int esp_codec_dev_close(esp_codec_dev_handle_t d);
void esp_codec_dev_delete(esp_codec_dev_handle_t d);
static inline int esp_codec_dev_set_out_mute(esp_codec_dev_handle_t d, bool m) { return d && m ? 0 : 0; }
static inline int esp_codec_dev_set_out_vol(esp_codec_dev_handle_t d, int v) { return d && v ? 0 : 0; }
static inline int esp_codec_dev_set_in_gain(esp_codec_dev_handle_t d, float g) { return d && g > 0 ? 0 : 0; }

void *board_i2c(void);
esp_err_t board_set_speaker_amp(bool on);
int board_hp_detect_raw(void);
esp_err_t board_on_restart(void (*fn)(void));
