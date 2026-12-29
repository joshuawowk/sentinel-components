#pragma once
#include "freertos/FreeRTOS.h"
void vTaskDelay(TickType_t t);
TickType_t xTaskGetTickCount(void);
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio, void *h);
