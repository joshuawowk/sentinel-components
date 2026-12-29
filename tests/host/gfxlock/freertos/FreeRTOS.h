/* ESP-IDF's names on the plain kernel: its critical sections take a spinlock. */
#pragma once
#include <FreeRTOS.h>
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#undef portENTER_CRITICAL
#undef portEXIT_CRITICAL
#define portENTER_CRITICAL(m) ((void)(m), vPortEnterCritical())
#define portEXIT_CRITICAL(m) ((void)(m), vPortExitCritical())
