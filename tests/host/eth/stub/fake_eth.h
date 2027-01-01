/*
 * Stubs for test_eth_usb.c: what sapp_net/eth_usb.c uses of ESP-IDF, FreeRTOS and the USB host library, with their
 * names and field names. The other headers here only include this one.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_TIMEOUT 0x107
static inline const char *esp_err_to_name(esp_err_t e) { return e ? "an error" : "ESP_OK"; }

/* ---- FreeRTOS */
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef int portMUX_TYPE;
typedef struct { int count; } *SemaphoreHandle_t;
typedef struct fake_queue *QueueHandle_t;
typedef void *TaskHandle_t;
#define portMUX_INITIALIZER_UNLOCKED 0
void fake_crit(int by);
#define portENTER_CRITICAL(m) ((void)(m), fake_crit(1))
#define portEXIT_CRITICAL(m) ((void)(m), fake_crit(-1))
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
QueueHandle_t xQueueCreate(unsigned n, unsigned size);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, unsigned prio, TaskHandle_t *out);
void vTaskDelay(TickType_t t);
void xTaskNotifyGive(TaskHandle_t t);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);

/* ---- heap, MAC, events, netif, mDNS */
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
void *heap_caps_malloc_prefer(size_t size, size_t n, ...);
void heap_caps_free(void *p);
#define MACSTR "%02x:%02x:%02x:%02x:%02x:%02x"
#define MAC2STR(a) (a)[0], (a)[1], (a)[2], (a)[3], (a)[4], (a)[5]
#define ESP_MAC_ETH 3
esp_err_t esp_read_mac(uint8_t *mac, int type);
typedef const char *esp_event_base_t;
#define IP_EVENT "IP_EVENT"
enum { IP_EVENT_ETH_GOT_IP = 4, IP_EVENT_ETH_LOST_IP = 5 };
esp_err_t esp_event_handler_register(esp_event_base_t b, int32_t id,
                                     void (*fn)(void *, esp_event_base_t, int32_t, void *), void *arg);
typedef struct { uint32_t addr; } esp_ip4_addr_t;
#define IPSTR "%d.%d.%d.%d"
#define IP2STR(a) (int)((a)->addr & 255), (int)((a)->addr >> 8 & 255), (int)((a)->addr >> 16 & 255), (int)((a)->addr >> 24)
typedef struct esp_netif_obj esp_netif_t;
typedef struct { struct { unsigned addr; } ip, netmask, gw; } esp_netif_ip_info_t;
typedef struct { struct { esp_ip4_addr_t ip; } ip_info; esp_netif_t *esp_netif; } ip_event_got_ip_t;
typedef struct esp_netif_driver_base_s {
    esp_err_t (*post_attach)(esp_netif_t *netif, void *h);
    esp_netif_t *netif;
} esp_netif_driver_base_t;
typedef struct {
    void *handle;
    esp_err_t (*transmit)(void *h, void *buffer, size_t len);
    void (*driver_free_rx_buffer)(void *h, void *buffer);
} esp_netif_driver_ifconfig_t;
typedef struct { const char *if_key, *if_desc; int route_prio; } esp_netif_inherent_config_t;
#define ESP_NETIF_INHERENT_DEFAULT_ETH() {0}
#define ESP_NETIF_NETSTACK_DEFAULT_ETH NULL
typedef struct { const esp_netif_inherent_config_t *base; const void *driver, *stack; } esp_netif_config_t;
esp_netif_t *esp_netif_new(const esp_netif_config_t *c);
esp_err_t esp_netif_attach(esp_netif_t *n, void *driver);
esp_err_t esp_netif_set_driver_config(esp_netif_t *n, const esp_netif_driver_ifconfig_t *c);
esp_err_t esp_netif_set_hostname(esp_netif_t *n, const char *h);
esp_err_t esp_netif_set_mac(esp_netif_t *n, uint8_t *mac);
esp_err_t esp_netif_receive(esp_netif_t *n, void *buffer, size_t len, void *eb);
void esp_netif_action_start(void *n, const char *b, int32_t id, void *d);
void esp_netif_action_connected(void *n, const char *b, int32_t id, void *d);
void esp_netif_action_disconnected(void *n, const char *b, int32_t id, void *d);
typedef enum { MDNS_EVENT_ENABLE_IP4 = 1, MDNS_EVENT_ANNOUNCE_IP4 = 2, MDNS_EVENT_DISABLE_IP4 = 4 } mdns_event_actions_t;
esp_err_t mdns_register_netif(esp_netif_t *n);
esp_err_t mdns_netif_action(esp_netif_t *n, int a);

/* ---- USB host library */
#define USB_CLASS_HUB 9
#define USB_B_REQUEST_CLEAR_FEATURE 1
#define USB_B_REQUEST_GET_DESCRIPTOR 6
#define USB_B_REQUEST_SET_INTERFACE 11
#define USB_W_VALUE_DT_STRING 3
#define USB_TRANSFER_FLAG_ZERO_PACK 1
typedef enum { USB_TRANSFER_STATUS_COMPLETED, USB_TRANSFER_STATUS_ERROR, USB_TRANSFER_STATUS_CANCELED,
               USB_TRANSFER_STATUS_NO_DEVICE } usb_transfer_status_t;
typedef struct { uint8_t bmRequestType, bRequest; uint16_t wValue, wIndex, wLength; } __attribute__((packed)) usb_setup_packet_t;
typedef struct { uint16_t idVendor, idProduct; uint8_t bDeviceClass, bNumConfigurations; } usb_device_desc_t;
typedef struct {
    uint8_t bLength, bDescriptorType;
    uint16_t wTotalLength;
    uint8_t bNumInterfaces, bConfigurationValue, iConfiguration, bmAttributes, bMaxPower;
} __attribute__((packed)) usb_config_desc_t;
typedef struct { uint8_t bLength, bDescriptorType; uint16_t wData[]; } __attribute__((packed)) usb_str_desc_t;
typedef struct { const usb_str_desc_t *str_desc_product; } usb_device_info_t;
typedef struct fake_dev *usb_device_handle_t;
typedef void *usb_host_client_handle_t;
typedef struct usb_transfer_s usb_transfer_t;
typedef void (*usb_transfer_cb_t)(usb_transfer_t *t);
struct usb_transfer_s {
    uint8_t *data_buffer;
    size_t data_buffer_size;
    int num_bytes, actual_num_bytes;
    uint32_t flags;
    usb_device_handle_t device_handle;
    uint8_t bEndpointAddress;
    usb_transfer_status_t status;
    uint32_t timeout_ms;
    usb_transfer_cb_t callback;
    void *context;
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
esp_err_t usb_host_client_handle_events(usb_host_client_handle_t c, TickType_t wait);
esp_err_t usb_host_lib_set_root_port_power(bool on);
esp_err_t usb_host_device_addr_list_fill(int n, uint8_t *list, int *out);
esp_err_t usb_host_device_open(usb_host_client_handle_t c, uint8_t addr, usb_device_handle_t *out);
esp_err_t usb_host_device_close(usb_host_client_handle_t c, usb_device_handle_t d);
esp_err_t usb_host_device_info(usb_device_handle_t d, usb_device_info_t *out);
esp_err_t usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **out);
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **out);
esp_err_t usb_host_get_config_desc(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t n, const usb_config_desc_t **out);
esp_err_t usb_host_free_config_desc(const usb_config_desc_t *d);
esp_err_t usb_host_interface_claim(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t i, uint8_t alt);
esp_err_t usb_host_interface_release(usb_host_client_handle_t c, usb_device_handle_t d, uint8_t i);
esp_err_t usb_host_endpoint_halt(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_flush(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_endpoint_clear(usb_device_handle_t d, uint8_t ep);
esp_err_t usb_host_transfer_alloc(size_t size, int isoc, usb_transfer_t **out);
esp_err_t usb_host_transfer_free(usb_transfer_t *t);
esp_err_t usb_host_transfer_submit(usb_transfer_t *t);
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t c, usb_transfer_t *t);
