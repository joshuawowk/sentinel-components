/* Host test stub for test_netui.c: a task is noted and run by the test when it says so. */
#pragma once
#include "freertos/FreeRTOS.h"
#define pdPASS 1
typedef void (*TaskFunction_t)(void *);
BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, unsigned stack, void *arg, unsigned prio, void *handle);
static inline void vTaskDelete(void *task) { (void)task; }
