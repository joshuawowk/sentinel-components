/* Stubs for test_leave_wait.c: what sapp_remote/leave_wait.c uses of lwIP, FreeRTOS and esp_timer. The other headers here only include this one. */
#pragma once
#include <stdint.h>
#include <stddef.h>
typedef uint32_t TickType_t;
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
void vTaskDelay(TickType_t t);
int64_t esp_timer_get_time(void);
struct tcp_seg { int dummy; };
struct tcp_pcb {
    struct tcp_pcb *next;
    uint16_t local_port, remote_port;
    int16_t rto;
    struct tcp_seg *unsent, *unacked;
};
extern struct tcp_pcb *tcp_active_pcbs;
typedef signed char err_t;
#define ERR_OK 0
#define ERR_MEM -1
typedef void (*tcpip_callback_fn)(void *ctx);
err_t tcpip_try_callback(tcpip_callback_fn fn, void *ctx);
