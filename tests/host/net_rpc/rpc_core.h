/* The fields of esp_hosted 2.12.13's types that net_rpc.c uses. */
#pragma once
#include <stdint.h>
#define SUCCESS 0
#define FAILURE (-1)
#define RPC_RX_QUEUE_SIZE 3
#define H_PEER_DATA_TRANSFER 1
enum { RPC_ID__Req_Base = 256, RPC_ID__Resp_Base = 512, RPC_ID__Resp_CustomRpc = 644 };
enum { RPC_TYPE__Resp = 2, RPC_ERR_REQUEST_TIMEOUT = 1, RPC_ERR_TRANSPORT_SEND };
typedef struct Ctrl_cmd_t {
    uint16_t msg_id;
    uint32_t uid;
    uint8_t msg_type;
    int32_t resp_event_status;
    int (*rpc_rsp_cb)(struct Ctrl_cmd_t *resp);
    void *app_free_buff_hdl;
    void (*app_free_buff_func)(void *hdl);
    union { struct { uint8_t *data; void (*free_func)(void *p); } custom_rpc; } u;
    int value;                          /* the test's: what was asked, and answered */
} ctrl_cmd_t;
typedef struct { void *buf; int buf_len; } esp_queue_elem_t;
