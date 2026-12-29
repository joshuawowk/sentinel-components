/* The fields of esp_hosted 2.12.13's types that net_rpc.c uses. */
#pragma once
#include <stdint.h>
#define SUCCESS 0
#define FAILURE (-1)
typedef struct Ctrl_cmd_t {
    uint16_t msg_id;
    uint32_t uid;
    int (*rpc_rsp_cb)(struct Ctrl_cmd_t *resp);
    void *app_free_buff_hdl;
    void (*app_free_buff_func)(void *hdl);
    int value;                          /* the test's: what was asked, and answered */
} ctrl_cmd_t;
typedef struct { void *buf; int buf_len; } esp_queue_elem_t;
