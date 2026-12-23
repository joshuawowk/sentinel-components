#pragma once
#include "freertos/FreeRTOS.h"
typedef int SemaphoreHandle_t;
#define xSemaphoreCreateMutex() 1
static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { (void)s; (void)t; return pdTRUE; }
#define xSemaphoreGive(s) ((void)(s))
