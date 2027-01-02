/* Tasks are threads here: test_qrscan.c has the functions. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef int BaseType_t;
typedef uint32_t TickType_t;
typedef uint8_t StackType_t;
#define pdTRUE 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
