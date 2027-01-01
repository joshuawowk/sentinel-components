/* Stubs for test_net_leave.c: the types and names sapp_net/net.c uses from ESP-IDF, esp_hosted and
 * tab5_board, nothing more. The other headers here only include this one. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_NVS_INVALID_STATE 0x1105
static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return "error"; }

/* FreeRTOS */
typedef uint32_t TickType_t;
typedef uint32_t EventBits_t;
typedef int BaseType_t;
typedef int portMUX_TYPE;
typedef void *EventGroupHandle_t;
typedef void *SemaphoreHandle_t;
#define BIT0 1u
#define BIT1 2u
#define BIT2 4u
#define BIT3 8u
#define BIT4 16u
#define BIT5 32u
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMUX_INITIALIZER_UNLOCKED 0
#define taskENTER_CRITICAL(m) ((void)(m))
#define taskEXIT_CRITICAL(m) ((void)(m))
void vTaskDelay(TickType_t t);
void vTaskDelete(void *t);
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, unsigned prio, void *h);
EventGroupHandle_t xEventGroupCreate(void);
EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t b);
EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t b);
EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t b, int clear, int all, TickType_t t);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);

/* esp_system, esp_timer */
typedef void (*shutdown_handler_t)(void);
esp_err_t esp_unregister_shutdown_handler(shutdown_handler_t h);
typedef void *esp_timer_handle_t;
typedef struct {
    void (*callback)(void *);
    const char *name;
} esp_timer_create_args_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *h);
esp_err_t esp_timer_start_periodic(esp_timer_handle_t h, uint64_t us);
int64_t esp_timer_get_time(void);

/* esp_event */
typedef const char *esp_event_base_t;
typedef void (*esp_event_handler_t)(void *, esp_event_base_t, int32_t, void *);
#define ESP_EVENT_DEFINE_BASE(b) const char *const b = #b
#define ESP_EVENT_ANY_ID -1
extern const char *const WIFI_EVENT, *const IP_EVENT, *const ESP_HOSTED_EVENT;
esp_err_t esp_event_loop_create_default(void);
esp_err_t esp_event_handler_instance_register(esp_event_base_t b, int32_t id, esp_event_handler_t h, void *a, void *i);
esp_err_t esp_event_post(esp_event_base_t b, int32_t id, const void *d, size_t n, TickType_t t);

/* esp_netif, SNTP, mDNS */
typedef struct esp_netif_obj esp_netif_t;
typedef struct { struct { unsigned addr; } ip, netmask, gw; } esp_netif_ip_info_t;
typedef struct { uint32_t addr; } esp_ip4_addr_t;
typedef struct { struct { esp_ip4_addr_t ip; } ip_info; } ip_event_got_ip_t;
#define IP_EVENT_STA_GOT_IP 0
#define IPSTR "%d.%d.%d.%d"
#define IP2STR(a) (int)((a)->addr & 255), (int)((a)->addr >> 8 & 255), (int)((a)->addr >> 16 & 255), (int)((a)->addr >> 24)
esp_err_t esp_netif_init(void);
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *k);
esp_netif_t *esp_netif_create_default_wifi_sta(void);
esp_err_t esp_netif_set_hostname(esp_netif_t *n, const char *h);
int esp_netif_get_route_prio(esp_netif_t *n);
typedef struct { void (*sync_cb)(struct timeval *); } esp_sntp_config_t;
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(s) {0}
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *c);
esp_err_t mdns_init(void);
esp_err_t mdns_hostname_set(const char *h);
esp_err_t mdns_instance_name_set(const char *n);

/* esp_wifi */
typedef enum { WIFI_PHY_MODE_LR, WIFI_PHY_MODE_11B, WIFI_PHY_MODE_11G, WIFI_PHY_MODE_11A, WIFI_PHY_MODE_HT20,
               WIFI_PHY_MODE_HT40, WIFI_PHY_MODE_HE20, WIFI_PHY_MODE_VHT20 } wifi_phy_mode_t;
typedef struct {
    uint8_t ssid[33], primary;
    int8_t rssi;
    int second, authmode;
    unsigned phy_11b : 1, phy_11g : 1, phy_11n : 1, phy_11ax : 1;
} wifi_ap_record_t;
typedef struct { uint8_t reason; } wifi_event_sta_disconnected_t;
typedef struct { struct { uint8_t ssid[32], password[64]; int scan_method, sort_method, failure_retry_cnt, sae_pwe_h2e; } sta; } wifi_config_t;
enum { WPA3_SAE_PWE_BOTH = 3 };
typedef struct { int x; } wifi_init_config_t;
typedef struct { bool show_hidden; } wifi_scan_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() {0}
enum { WIFI_EVENT_STA_START = 2, WIFI_EVENT_STA_CONNECTED = 4, WIFI_EVENT_STA_DISCONNECTED = 5 };
enum { WIFI_REASON_ASSOC_LEAVE = 8, WIFI_REASON_NO_AP_FOUND = 201, WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY = 210,
       WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD, WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD };
enum { WIFI_ALL_CHANNEL_SCAN, WIFI_CONNECT_AP_BY_SIGNAL, WIFI_IF_STA, WIFI_STORAGE_RAM, WIFI_MODE_STA, WIFI_PS_NONE,
       WIFI_PS_MIN_MODEM, WIFI_AUTH_OPEN };
enum { WIFI_PROTOCOL_11B = 1, WIFI_PROTOCOL_11G = 2, WIFI_PROTOCOL_11N = 4, WIFI_PROTOCOL_11AX = 8 };
esp_err_t esp_wifi_init(const wifi_init_config_t *c);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_stop(void);
esp_err_t esp_wifi_connect(void);
esp_err_t esp_wifi_disconnect(void);
esp_err_t esp_wifi_set_config(int i, wifi_config_t *c);
esp_err_t esp_wifi_set_storage(int s);
esp_err_t esp_wifi_set_mode(int m);
esp_err_t esp_wifi_set_protocol(int i, uint8_t p);
esp_err_t esp_wifi_set_ps(int p);
esp_err_t esp_wifi_set_max_tx_power(int8_t p);
esp_err_t esp_wifi_get_max_tx_power(int8_t *p);
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *c, bool block);
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *n, wifi_ap_record_t *r);
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *r);
esp_err_t esp_wifi_sta_get_negotiated_phymode(wifi_phy_mode_t *m);

/* esp_hosted */
#define ESP_HOSTED_VERSION_MAJOR_1 2
#define ESP_HOSTED_VERSION_MINOR_1 12
#define ESP_HOSTED_EVENT_TRANSPORT_FAILURE 3
typedef struct { uint32_t major1, minor1, patch1; } esp_hosted_coprocessor_fwver_t;
int esp_hosted_connect_to_slave(void);
esp_err_t esp_hosted_get_coprocessor_fwversion(esp_hosted_coprocessor_fwver_t *v);

/* usb */
typedef struct { int x; } usb_device_desc_t;

/* tab5_board */
esp_err_t board_set_wifi_power(bool on);
esp_err_t board_set_ext_antenna(bool on);
bool board_rtc_set(int64_t t);
