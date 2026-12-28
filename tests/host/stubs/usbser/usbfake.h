/* Host test stand-in for what sapp_usbserial/usbserial.c needs of FreeRTOS, the USB host library
 * and the CDC-ACM and VCP drivers: just enough to open and close ports. test_usbser.c holds the
 * fake devices; nothing runs in the background. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include "esp_err.h"
#ifndef ESP_ERR_INVALID_STATE
#define ESP_ERR_INVALID_STATE 0x103
#endif
#ifndef ESP_ERR_NO_MEM
#define ESP_ERR_NO_MEM 0x101
#endif
#ifndef ESP_ERR_NOT_FOUND
#define ESP_ERR_NOT_FOUND 0x105
#endif
#ifndef ESP_ERR_NOT_SUPPORTED
#define ESP_ERR_NOT_SUPPORTED 0x106
#endif
#ifndef ESP_ERR_TIMEOUT
#define ESP_ERR_TIMEOUT 0x107
#endif
#define esp_err_to_name(e) ((void)(e), "error")

/* FreeRTOS */
typedef int BaseType_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define pdPASS 1
#define pdFAIL 0
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
typedef struct { int depth; } StaticSemaphore_t;
typedef StaticSemaphore_t *SemaphoreHandle_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
static inline SemaphoreHandle_t fake_sem(void) { static StaticSemaphore_t s[16]; static int n; return &s[n++ % 16]; }
#define xSemaphoreCreateMutex() fake_sem()
#define xSemaphoreCreateBinary() fake_sem()
#define xSemaphoreCreateRecursiveMutex() fake_sem()
#define xSemaphoreCreateMutexStatic(mem) (mem)
static inline int fake_take(SemaphoreHandle_t s) { s->depth++; return pdTRUE; }
static inline int fake_give(SemaphoreHandle_t s) { s->depth--; return pdTRUE; }
#define xSemaphoreTake(s, t) fake_take(s)
#define xSemaphoreGive(s) fake_give(s)
#define xSemaphoreTakeRecursive(s, t) fake_take(s)
#define xSemaphoreGiveRecursive(s) fake_give(s)
typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
static inline int fake_task(TaskFunction_t f) { (void)f; return pdPASS; }
#define xTaskCreate(f, n, s, a, p, h) ((void)(a), (void)(h), fake_task(f))
#define xTaskCreatePinnedToCore(f, n, s, a, p, h, c) ((void)(f), (void)(a), pdFAIL)
#define xTaskNotifyGive(t) ((void)(t))
#define ulTaskNotifyTake(c, t) ((void)(t))
#define vTaskDelay(t) ((void)(t))
#define vTaskDelete(t) ((void)(t))
typedef struct { size_t n; } StaticStreamBuffer_t;
typedef StaticStreamBuffer_t *StreamBufferHandle_t;
#define xStreamBufferCreateStatic(size, trig, mem, sb) ((void)(mem), (sb))
#define xStreamBufferReset(sb) ((void)(sb))
#define xStreamBufferSend(sb, d, len, t) ((void)(sb), (void)(d), (size_t)(len))
#define xStreamBufferReceive(sb, d, len, t) ((void)(sb), (void)(d), (void)(len), (size_t)0)

/* ESP-IDF */
#define MALLOC_CAP_SPIRAM 0
#define heap_caps_malloc(n, caps) fake_psram(n)
static inline void *fake_psram(size_t n) { static void *p; p = p ? p : malloc(n); return p; }
#define ESP_INTR_FLAG_LEVEL1 0
#define board_set_usb_a_5v(on) ((void)(on))

/* USB host library */
typedef void *usb_host_client_handle_t;
typedef struct fake_dev *usb_device_handle_t;
typedef struct { uint8_t bDeviceClass; uint16_t idVendor, idProduct; } usb_device_desc_t;
typedef struct { uint16_t wTotalLength; } usb_config_desc_t;
typedef struct { uint8_t bLength; uint16_t wData[32]; } usb_str_desc_t;
typedef struct { uint8_t dev_addr; const usb_str_desc_t *str_desc_product; } usb_device_info_t;
typedef struct { uint8_t bInterfaceNumber; } usb_intf_desc_t;
#define USB_CLASS_HUB 9
typedef struct { bool skip_phy_setup; int intr_flags; } usb_host_config_t;
enum { USB_HOST_CLIENT_EVENT_NEW_DEV };
typedef struct { int event; } usb_host_client_event_msg_t;
typedef struct {
    bool is_synchronous;
    int max_num_event_msg;
    struct { void (*client_event_callback)(const usb_host_client_event_msg_t *, void *); void *callback_arg; } async;
} usb_host_client_config_t;
#define usb_host_install(c) ((void)(c), ESP_OK)
#define usb_host_client_register(c, h) ((void)(c), *(h) = NULL, ESP_OK)
#define usb_host_lib_handle_events(t, f) ((void)(f), ESP_OK)
#define usb_host_client_handle_events(c, t) ((void)(c))
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *dev);
#define usb_host_device_close(c, d) ((void)(c), (void)(d))
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out);
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out);
esp_err_t usb_host_device_info(usb_device_handle_t d, usb_device_info_t *out);
esp_err_t usb_host_device_addr_list_fill(int cap, uint8_t *list, int *n);

/* CDC-ACM driver */
typedef struct cdc_dev_s *cdc_acm_dev_hdl_t;
typedef struct { uint32_t dwDTERate; uint8_t bCharFormat, bParityType, bDataBits; } cdc_acm_line_coding_t;
typedef struct { int kind; } cdc_acm_intf_t;                /* which driver's functions */
struct cdc_dev_s {
    cdc_acm_intf_t intf_func;
    usb_device_handle_t dev_hdl;
    struct { const usb_intf_desc_t *intf_desc; } data;
};
enum { CDC_ACM_HOST_SERIAL_STATE, CDC_ACM_HOST_DEVICE_DISCONNECTED };
typedef struct {
    int type;
    union { struct { bool bFraming, bParity, bOverRun; } serial_state; } data;
} cdc_acm_host_dev_event_data_t;
typedef void (*cdc_event_t)(const cdc_acm_host_dev_event_data_t *, void *);
typedef bool (*cdc_data_t)(const uint8_t *, size_t, void *);
#define CDC_FAKE_CONFIG uint32_t connection_timeout_ms; size_t out_buffer_size, in_buffer_size; \
    cdc_event_t event_cb; cdc_data_t data_cb; void *user_arg
typedef struct { CDC_FAKE_CONFIG; } cdc_acm_host_device_config_t;
typedef struct { uint16_t vid, pid; uint8_t interface_idx, dev_addr; CDC_FAKE_CONFIG; } cdc_acm_host_open_config_t;
typedef struct { size_t driver_task_stack_size; unsigned driver_task_priority; int xCoreID; void *new_dev_cb; }
    cdc_acm_host_driver_config_t;
#define cdc_acm_host_install(c) ((void)(c), ESP_OK)
esp_err_t cdc_acm_host_open(const cdc_acm_host_open_config_t *c, cdc_acm_dev_hdl_t *h);
esp_err_t cdc_acm_host_close(cdc_acm_dev_hdl_t h);
#define cdc_acm_host_data_tx_blocking(h, d, l, t) ((void)(h), (void)(d), (void)(l), ESP_OK)
#define cdc_acm_host_line_coding_set(h, lc) ((void)(h), (void)(lc), ESP_OK)
#define cdc_acm_host_set_control_line_state(h, d, r) ((void)(h), (void)(d), (void)(r), ESP_OK)
esp_err_t cdc_acm_host_send_custom_request(cdc_acm_dev_hdl_t h, uint8_t type, uint8_t req, uint16_t value,
                                           uint16_t index, uint16_t len, uint8_t *data);
#define cdc_acm_host_send_break(h, ms) ((void)(h), (void)(ms), ESP_OK)

/* VCP drivers: like the real ones, they open the first device with the product ID. */
esp_err_t cp210x_vcp_open(uint16_t pid, uint8_t intf, const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *h);
esp_err_t ch34x_vcp_open(uint16_t pid, uint8_t intf, const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *h);
