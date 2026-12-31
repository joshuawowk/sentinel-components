/* Stubs for test_random.c: what sapp_core/random.c uses of ESP-IDF, with real threads and locks. The other headers here only include this one. */
#pragma once
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint32_t TickType_t;
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMAX_DELAY 0xffffffffu
typedef pthread_mutex_t portMUX_TYPE, StaticSemaphore_t, *SemaphoreHandle_t;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
#define portENTER_CRITICAL(m) pthread_mutex_lock(m)
#define portEXIT_CRITICAL(m) pthread_mutex_unlock(m)
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *b);
void xSemaphoreTake(SemaphoreHandle_t s, TickType_t t);
void xSemaphoreGive(SemaphoreHandle_t s);
void vTaskDelay(TickType_t t);
int64_t esp_timer_get_time(void);
void bootloader_random_enable(void);
void bootloader_random_disable(void);
void esp_fill_random(void *p, size_t n);
