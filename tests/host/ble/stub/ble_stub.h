/* Stub for test_ble_disc.c: what mode_ble.c takes from ESP-IDF and NimBLE, declared as there. The
 * test defines the functions it uses for real; the rest answer "done" and are never reached. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

/* ---- FreeRTOS ---- */
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef struct fake_queue *QueueHandle_t;
typedef int SemaphoreHandle_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item);
void vQueueDelete(QueueHandle_t q);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
#define xSemaphoreCreateMutex() 1
#define xSemaphoreCreateBinary() 1
static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { (void)s; (void)t; return pdTRUE; }
#define xSemaphoreGive(s) ((void)(s))
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio, void *h);
void vTaskDelete(void *h);
void vTaskDelay(TickType_t t);

/* ---- ESP-IDF ---- */
const char *esp_err_to_name(esp_err_t e);
#define MALLOC_CAP_DEFAULT 1
size_t heap_caps_get_free_size(uint32_t caps);
typedef int esp_power_level_t;
enum { ESP_BLE_PWR_TYPE_ADV, ESP_BLE_PWR_TYPE_SCAN, ESP_BLE_PWR_TYPE_DEFAULT };
enum { ESP_PWR_LVL_N24 = 0, ESP_PWR_LVL_P18 = 14, ESP_PWR_LVL_P20 = 15 };
esp_err_t esp_ble_tx_power_set(int type, esp_power_level_t level);

/* ---- NimBLE ---- */
#define BLE_HS_EALREADY 2
#define BLE_HS_ENOMEM 6
#define BLE_HS_ENOTCONN 7
#define BLE_HS_EDONE 14
#define BLE_HS_EBUSY 15
#define BLE_HS_ERR_ATT_BASE 0x100
#define BLE_HS_ERR_HCI_BASE 0x200
#define BLE_HS_FOREVER INT32_MAX
#define BLE_ERR_REM_USER_CONN_TERM 0x13
#define BLE_ADDR_PUBLIC 0
#define BLE_ADDR_RANDOM 1
#define BLE_OWN_ADDR_PUBLIC 0

typedef struct { uint8_t type, val[6]; } ble_addr_t;
enum { BLE_UUID_TYPE_16 = 16, BLE_UUID_TYPE_32 = 32, BLE_UUID_TYPE_128 = 128 };
typedef struct { uint8_t type; } ble_uuid_t;
typedef union {
    ble_uuid_t u;
    struct { ble_uuid_t u; uint16_t value; } u16;
    struct { ble_uuid_t u; uint32_t value; } u32;
    struct { ble_uuid_t u; uint8_t value[16]; } u128;
} ble_uuid_any_t;

struct os_mbuf;
int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max, uint16_t *out);
struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len);

struct ble_gap_disc_params {
    uint16_t itvl, window;
    uint8_t filter_policy, limited : 1, passive : 1, filter_duplicates : 1;
};
struct ble_gap_disc_desc {
    uint8_t event_type, length_data;
    ble_addr_t addr;
    int8_t rssi;
    const uint8_t *data;
};
enum { BLE_GAP_EVENT_CONNECT, BLE_GAP_EVENT_DISCONNECT, BLE_GAP_EVENT_DISC, BLE_GAP_EVENT_DISC_COMPLETE,
       BLE_GAP_EVENT_NOTIFY_RX, BLE_GAP_EVENT_MTU };
struct ble_gap_event {
    uint8_t type;
    union {
        struct { int status; uint16_t conn_handle; } connect;
        struct { int reason; struct { uint16_t conn_handle; } conn; } disconnect;
        struct ble_gap_disc_desc disc;
        struct { int reason; } disc_complete;
        struct { struct os_mbuf *om; uint16_t attr_handle, conn_handle; uint8_t indication : 1; } notify_rx;
        struct { uint16_t conn_handle, channel_id, value; } mtu;
    };
};
typedef int ble_gap_event_fn(struct ble_gap_event *ev, void *arg);
int ble_gap_disc(uint8_t own, int32_t ms, const struct ble_gap_disc_params *p, ble_gap_event_fn *cb, void *arg);
int ble_gap_disc_cancel(void);
int ble_gap_connect(uint8_t own, const ble_addr_t *peer, int32_t ms, const void *params, ble_gap_event_fn *cb, void *arg);
int ble_gap_conn_cancel(void);
int ble_gap_terminate(uint16_t conn, uint8_t reason);

struct ble_gatt_error { uint16_t status, att_handle; };
struct ble_gatt_svc { uint16_t start_handle, end_handle; ble_uuid_any_t uuid; };
struct ble_gatt_chr { uint16_t def_handle, val_handle; uint8_t properties; ble_uuid_any_t uuid; };
struct ble_gatt_dsc { uint16_t handle; ble_uuid_any_t uuid; };
struct ble_gatt_attr { uint16_t handle, offset; struct os_mbuf *om; };
typedef int ble_gatt_mtu_fn(uint16_t conn, const struct ble_gatt_error *e, uint16_t mtu, void *arg);
typedef int ble_gatt_disc_svc_fn(uint16_t conn, const struct ble_gatt_error *e, const struct ble_gatt_svc *s, void *arg);
typedef int ble_gatt_chr_fn(uint16_t conn, const struct ble_gatt_error *e, const struct ble_gatt_chr *c, void *arg);
typedef int ble_gatt_dsc_fn(uint16_t conn, const struct ble_gatt_error *e, uint16_t chr_val, const struct ble_gatt_dsc *d,
                            void *arg);
typedef int ble_gatt_attr_fn(uint16_t conn, const struct ble_gatt_error *e, struct ble_gatt_attr *a, void *arg);
int ble_gattc_exchange_mtu(uint16_t conn, ble_gatt_mtu_fn *cb, void *arg);
int ble_gattc_disc_all_svcs(uint16_t conn, ble_gatt_disc_svc_fn *cb, void *arg);
int ble_gattc_disc_all_chrs(uint16_t conn, uint16_t start, uint16_t end, ble_gatt_chr_fn *cb, void *arg);
int ble_gattc_disc_all_dscs(uint16_t conn, uint16_t start, uint16_t end, ble_gatt_dsc_fn *cb, void *arg);
int ble_gattc_read_long(uint16_t conn, uint16_t handle, uint16_t offset, ble_gatt_attr_fn *cb, void *arg);
int ble_gattc_write_flat(uint16_t conn, uint16_t handle, const void *data, uint16_t len, ble_gatt_attr_fn *cb, void *arg);
int ble_gattc_write_long(uint16_t conn, uint16_t handle, uint16_t offset, struct os_mbuf *om, ble_gatt_attr_fn *cb, void *arg);
int ble_gattc_write_no_rsp_flat(uint16_t conn, uint16_t handle, const void *data, uint16_t len);

extern struct ble_hs_cfg { void (*reset_cb)(int reason); void (*sync_cb)(void); } ble_hs_cfg;
int ble_hs_util_ensure_addr(int prefer_random);
int ble_hs_id_infer_auto(int privacy, uint8_t *type);
int ble_hs_id_copy_addr(uint8_t type, uint8_t *addr, int *nrpa);
int ble_att_set_preferred_mtu(uint16_t mtu);
esp_err_t nimble_port_init(void);
esp_err_t nimble_port_deinit(void);
void nimble_port_run(void);
int nimble_port_stop(void);
void nimble_port_freertos_init(void (*fn)(void *));
void nimble_port_freertos_deinit(void);
