/* What net_rpc.c uses of esp_hosted's function table, and ESP-IDF's critical section, on the PC's kernel. */
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct {
    int (*_h_queue_item)(void *q, void *item, int timeout);
    void *(*_h_create_queue)(uint32_t n, uint32_t size);
    int (*_h_dequeue_item)(void *q, void *item, int timeout);
    void (*_h_free)(void *p);
    void *(*_h_calloc)(size_t n, size_t size);
} hosted_osi_funcs_t;
struct hosted_config_t { hosted_osi_funcs_t *funcs; };
extern struct hosted_config_t g_h;
#define portMUX_TYPE int
#define portMUX_INITIALIZER_UNLOCKED 0
#undef portENTER_CRITICAL
#undef portEXIT_CRITICAL
#define portENTER_CRITICAL(...) vPortEnterCritical()
#define portEXIT_CRITICAL(...) vPortExitCritical()
