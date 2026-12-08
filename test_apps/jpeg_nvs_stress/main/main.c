/*
 * JPEG encode + NVS write stress test (sentinel-components issue #83).
 *
 * Task "jpeg" encodes an RGB565 test picture held in PSRAM with the P4's hardware JPEG encoder,
 * back to back. Task "nvs" writes one NVS blob every STRESS_NVS_PERIOD_MS and commits it, which
 * erases and writes flash with the flash cache suspended. A third loop prints a status line every
 * 5 s. Kconfig (STRESS_RUN_JPEG, STRESS_RUN_NVS) picks which side runs, so a run with only one
 * side shows whether both are needed. The camera is not part of this test: JPEG alone is the
 * smallest case that keeps PSRAM busy through DMA.
 *
 * A reset by a watchdog nobody handled shows as "reset reason 7" (ESP_RST_WDT) in the first line after boot.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/jpeg_encode.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "stress";
static volatile uint32_t s_jpeg_ok, s_jpeg_err, s_nvs_ok, s_nvs_err;
static volatile uint32_t s_jpeg_bytes;

static void jpeg_task(void *arg)
{
    const uint32_t w = CONFIG_STRESS_JPEG_WIDTH, h = CONFIG_STRESS_JPEG_HEIGHT;
    const size_t in_size = (size_t)w * h * 2;
    jpeg_encode_memory_alloc_cfg_t in_cfg = { .buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER };
    jpeg_encode_memory_alloc_cfg_t out_cfg = { .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER };
    size_t in_got = 0, out_got = 0;
    uint8_t *in = jpeg_alloc_encoder_mem(in_size, &in_cfg, &in_got);
    uint8_t *out = jpeg_alloc_encoder_mem(in_size / 2, &out_cfg, &out_got);
    if (!in || !out) {
        ESP_LOGE(TAG, "no PSRAM for the picture buffers");
        vTaskDelete(NULL);
    }
    for (size_t i = 0; i < in_size; i++) {
        in[i] = (uint8_t)(i * 7 + (i >> 9));        /* busy pattern: a large JPEG, long DMA */
    }
    jpeg_encoder_handle_t enc;
    jpeg_encode_engine_cfg_t ecfg = { .timeout_ms = 2000 };
    ESP_ERROR_CHECK(jpeg_new_encoder_engine(&ecfg, &enc));
    jpeg_encode_cfg_t cfg = {
        .height = h, .width = w,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = 80,
    };
    for (;;) {
        uint32_t n = 0;
        esp_err_t e = jpeg_encoder_process(enc, &cfg, in, in_size, out, out_got, &n);
        if (e == ESP_OK) {
            s_jpeg_ok++;
            s_jpeg_bytes = n;
        } else {
            s_jpeg_err++;
        }
        taskYIELD();
    }
}

static void nvs_task(void *arg)
{
    nvs_handle_t h;
    ESP_ERROR_CHECK(nvs_open("stress", NVS_READWRITE, &h));
    uint8_t *blob = malloc(CONFIG_STRESS_NVS_BLOB_BYTES);
    if (!blob) {
        vTaskDelete(NULL);
    }
    uint32_t n = 0;
    for (;;) {
        memset(blob, (int)n, CONFIG_STRESS_NVS_BLOB_BYTES);   /* changes every write: no skip */
        memcpy(blob, &n, sizeof(n));
        esp_err_t e = nvs_set_blob(h, "k", blob, CONFIG_STRESS_NVS_BLOB_BYTES);
        if (e == ESP_OK) {
            e = nvs_commit(h);
        }
        if (e == ESP_OK) {
            s_nvs_ok++;
        } else {
            s_nvs_err++;
        }
        n++;
        vTaskDelay(pdMS_TO_TICKS(CONFIG_STRESS_NVS_PERIOD_MS));
    }
}

void app_main(void)
{
    printf("\nstress: reset reason %d (ESP_RST_*: 1 power on, 3 software, 4 panic, 5 int wdt, 6 task wdt, 7 other wdt = issue #83)\n",
           (int)esp_reset_reason());
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    /* A bool Kconfig option that is off is not defined at all, so print 0 or 1 from #ifdef (lane A, 2026-12-08). */
#ifdef CONFIG_STRESS_RUN_JPEG
    const int run_jpeg = 1;
#else
    const int run_jpeg = 0;
#endif
#ifdef CONFIG_STRESS_RUN_NVS
    const int run_nvs = 1;
#else
    const int run_nvs = 0;
#endif
    printf("stress: jpeg=%d nvs=%d period=%d ms blob=%d B picture=%dx%d\n",
           run_jpeg, run_nvs, CONFIG_STRESS_NVS_PERIOD_MS,
           CONFIG_STRESS_NVS_BLOB_BYTES, CONFIG_STRESS_JPEG_WIDTH, CONFIG_STRESS_JPEG_HEIGHT);
#if CONFIG_STRESS_RUN_JPEG
    xTaskCreatePinnedToCore(jpeg_task, "jpeg", 6144, NULL, 5, NULL, 1);
#endif
#if CONFIG_STRESS_RUN_NVS
    xTaskCreatePinnedToCore(nvs_task, "nvs", 6144, NULL, 4, NULL, 0);
#endif
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        printf("stress: t=%llu s jpeg ok=%u err=%u last=%u B  nvs ok=%u err=%u\n",
               (unsigned long long)(esp_timer_get_time() / 1000000),
               (unsigned)s_jpeg_ok, (unsigned)s_jpeg_err, (unsigned)s_jpeg_bytes,
               (unsigned)s_nvs_ok, (unsigned)s_nvs_err);
    }
}
