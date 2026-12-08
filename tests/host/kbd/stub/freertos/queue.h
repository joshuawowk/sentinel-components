/* Host test stub for test_kbd_sync.c: a queue that is always empty and takes nothing. */
#pragma once
#include "FreeRTOS.h"
typedef void *QueueHandle_t;
static inline QueueHandle_t xQueueCreate(unsigned n, unsigned size)
{
    (void)n;
    (void)size;
    return (QueueHandle_t)1;
}
static inline BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    (void)q;
    (void)item;
    (void)wait;
    return pdFALSE;
}
static inline BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    (void)q;
    (void)item;
    (void)wait;
    return pdFALSE;
}
