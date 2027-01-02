#pragma once
#include "freertos/FreeRTOS.h"
typedef struct sim_task *TaskHandle_t;
typedef struct { int x; } StaticTask_t;
typedef enum { eRunning, eSuspended } eTaskState;
TaskHandle_t xTaskCreateStaticPinnedToCore(void (*fn)(void *), const char *name, uint32_t depth, void *arg, int prio, StackType_t *stack, StaticTask_t *tcb, int core);
void vTaskDelete(TaskHandle_t t);
void vTaskSuspend(TaskHandle_t t);
void vTaskDelay(TickType_t t);
eTaskState eTaskGetState(TaskHandle_t t);
void xTaskNotifyGive(TaskHandle_t t);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t t);
uint32_t uxTaskGetStackHighWaterMark(TaskHandle_t t);
