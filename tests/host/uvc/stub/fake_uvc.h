/*
 * Stubs for test_uvc_ctrl.c: what uvc_host.c uses of ESP-IDF, FreeRTOS and the USB host library, with the library's
 * names and field names. The other headers here only include this one.
 */
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/queue.h>
#include "esp_err.h"
#include "esp_log.h"

#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_RESPONSE 0x108
#define ESP_ERR_NOT_FINISHED 0x10C
#define ESP_IDF_VERSION_VAL(a, b, c) ((a) << 16 | (b) << 8 | (c))
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(6, 1, 0)
#define ESP_STATIC_ASSERT _Static_assert
#define CONFIG_IDF_TARGET_ESP32P4 1
#define CONFIG_UVC_INTERVAL_ARRAY_SIZE 3
static inline const char *esp_err_to_name(esp_err_t e) { return e ? "an error" : "ESP_OK"; }
#define ESP_ERROR_CHECK(x) do { if ((x) != ESP_OK) { abort(); } } while (0)
#define ESP_ERROR_CHECK_WITHOUT_ABORT(x) ((void)(x))
#define ESP_RETURN_ON_ERROR(x, tag, ...) do { esp_err_t e_ = (x); if (e_) { return e_; } } while (0)
#define ESP_RETURN_ON_FALSE(c, e, tag, ...) do { if (!(c)) { return (e); } } while (0)
#define ESP_GOTO_ON_ERROR(x, l, tag, ...) do { ret = (x); if (ret) { goto l; } } while (0)
#define ESP_GOTO_ON_FALSE(c, e, l, tag, ...) do { if (!(c)) { ret = (e); goto l; } } while (0)
#define MALLOC_CAP_DEFAULT 0
#define heap_caps_calloc(n, size, caps) calloc(n, size)
#define SLIST_FOREACH_SAFE(v, head, field, t) for ((v) = SLIST_FIRST(head); (v) && ((t) = SLIST_NEXT(v, field), 1); (v) = (t))
#define BIT0 1
#define BIT1 2
#define BIT2 4

typedef uint32_t TickType_t;
typedef long BaseType_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
void fake_crit(int by);
#define portENTER_CRITICAL(m) ((void)(m), fake_crit(1))
#define portEXIT_CRITICAL(m) ((void)(m), fake_crit(-1))
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define tskNO_AFFINITY (-1)
typedef struct { int count; bool mutex; } fake_sem_t;
typedef fake_sem_t *SemaphoreHandle_t;
typedef void *QueueHandle_t;
typedef uint32_t EventBits_t;
typedef EventBits_t *EventGroupHandle_t;
typedef void *TaskHandle_t;
typedef struct { TickType_t start; } TimeOut_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
void vSemaphoreDelete(SemaphoreHandle_t s);
EventGroupHandle_t xEventGroupCreate(void);
EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t b);
EventBits_t xEventGroupGetBits(EventGroupHandle_t g);
EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t b, BaseType_t clear, BaseType_t all, TickType_t wait);
void vEventGroupDelete(EventGroupHandle_t g);
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, uint32_t stack, void *arg, unsigned prio,
                                   TaskHandle_t *out, int core);
void vTaskDelete(TaskHandle_t t);
void vTaskDelay(TickType_t t);
void vTaskSetTimeOutState(TimeOut_t *t);
BaseType_t xTaskCheckForTimeOut(TimeOut_t *t, TickType_t *left);
#define taskYIELD() ((void)0)
#define xTaskNotifyGive(t) ((void)(t))
#define ulTaskNotifyTake(clear, wait) ((void)(wait))

/* ---- usb/usb_host.h */
#define USB_BM_REQUEST_TYPE_DIR_OUT (0 << 7)
#define USB_BM_REQUEST_TYPE_DIR_IN (1 << 7)
#define USB_BM_REQUEST_TYPE_TYPE_STANDARD 0
#define USB_BM_REQUEST_TYPE_RECIP_INTERFACE 1
#define USB_BM_REQUEST_TYPE_RECIP_ENDPOINT 2
#define USB_B_REQUEST_CLEAR_FEATURE 1
#define USB_B_REQUEST_SET_INTERFACE 11
#define USB_B_DESCRIPTOR_TYPE_INTERFACE 4
#define USB_CLASS_VIDEO 0x0e
#define USB_BM_ATTRIBUTES_XFER_ISOC 1
#define USB_EP_DESC_GET_MPS(d) ((d)->wMaxPacketSize)
#define USB_EP_DESC_GET_MULT(d) (0 * (d)->wMaxPacketSize)
#define USB_EP_DESC_GET_XFERTYPE(d) ((d)->bmAttributes & 3)
typedef enum { USB_TRANSFER_TYPE_CTRL, USB_TRANSFER_TYPE_ISOCHRONOUS, USB_TRANSFER_TYPE_BULK } usb_transfer_type_t;
typedef enum { USB_TRANSFER_STATUS_COMPLETED, USB_TRANSFER_STATUS_ERROR, USB_TRANSFER_STATUS_TIMED_OUT,
               USB_TRANSFER_STATUS_CANCELED, USB_TRANSFER_STATUS_STALL, USB_TRANSFER_STATUS_OVERFLOW,
               USB_TRANSFER_STATUS_SKIPPED, USB_TRANSFER_STATUS_NO_DEVICE } usb_transfer_status_t;
typedef struct { uint8_t bmRequestType, bRequest; uint16_t wValue, wIndex, wLength; } __attribute__((packed)) usb_setup_packet_t;
typedef struct { uint16_t idVendor, idProduct; } usb_device_desc_t;
typedef struct { uint8_t bInterfaceNumber, bAlternateSetting, bInterfaceClass, bInterfaceSubClass; } usb_intf_desc_t;
typedef struct { uint8_t bEndpointAddress, bmAttributes; uint16_t wMaxPacketSize; } usb_ep_desc_t;
typedef struct { uint16_t wTotalLength; } usb_config_desc_t;
typedef struct { uint8_t bLength, bDescriptorType; } __attribute__((packed)) usb_standard_desc_t;
const usb_standard_desc_t *usb_parse_next_descriptor_of_type(const usb_standard_desc_t *d, uint16_t total, uint8_t type, int *offset);
static inline int usb_round_up_to_mps(int n, int mps) { return (n + mps - 1) / mps * mps; }
typedef struct fake_dev *usb_device_handle_t;
typedef struct { int unused; } *usb_host_client_handle_t;
typedef struct { uint8_t dev_addr; } usb_device_info_t;
typedef struct { int num_bytes; } usb_isoc_packet_desc_t;
typedef struct usb_transfer_s usb_transfer_t;
struct usb_transfer_s {
    uint8_t *data_buffer;
    size_t data_buffer_size;
    int num_bytes, actual_num_bytes;
    usb_device_handle_t device_handle;
    uint8_t bEndpointAddress;
    usb_transfer_status_t status;
    uint32_t timeout_ms;
    void (*callback)(usb_transfer_t *t);
    void *context;
    int num_isoc_packets;
    usb_isoc_packet_desc_t isoc_packet_desc[1];
};
typedef enum { USB_HOST_CLIENT_EVENT_NEW_DEV, USB_HOST_CLIENT_EVENT_DEV_GONE } usb_host_client_event_t;
typedef struct {
    usb_host_client_event_t event;
    struct { uint8_t address; } new_dev;
    struct { usb_device_handle_t dev_hdl; } dev_gone;
} usb_host_client_event_msg_t;
typedef struct {
    bool is_synchronous;
    int max_num_event_msg;
    struct { void (*client_event_callback)(const usb_host_client_event_msg_t *m, void *arg); void *callback_arg; } async;
} usb_host_client_config_t;
esp_err_t usb_host_client_register(const usb_host_client_config_t *c, usb_host_client_handle_t *out);
esp_err_t usb_host_client_deregister(usb_host_client_handle_t c);
esp_err_t usb_host_client_handle_events(usb_host_client_handle_t c, TickType_t wait);
esp_err_t usb_host_client_unblock(usb_host_client_handle_t c);
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *out);
esp_err_t usb_host_device_close(usb_host_client_handle_t c, usb_device_handle_t d);
esp_err_t usb_host_device_addr_list_fill(int n, uint8_t *list, int *out);
esp_err_t usb_host_device_info(usb_device_handle_t d, usb_device_info_t *out);
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out);
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out);
esp_err_t usb_host_interface_claim(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t i, uint8_t alt);
esp_err_t usb_host_interface_release(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t i);
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_clear(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_reset_data_toggle(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_transfer_alloc(size_t size, int isoc, usb_transfer_t **out);
esp_err_t usb_host_transfer_free(usb_transfer_t *t);
esp_err_t usb_host_transfer_submit(usb_transfer_t *t);
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t c, usb_transfer_t *t);
