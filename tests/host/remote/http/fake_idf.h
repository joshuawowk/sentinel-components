/* Stubs for test_remote_http.c: the types and names sapp_remote/remote.c uses from ESP-IDF, nothing more. The other headers here
 * only include this one. */
#pragma once
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x105
static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return "error"; }

typedef uint32_t TickType_t;
typedef unsigned UBaseType_t;
typedef int BaseType_t, portMUX_TYPE, SemaphoreHandle_t;
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
void xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t t);
void xSemaphoreGiveRecursive(SemaphoreHandle_t s);
void vTaskDelay(TickType_t t);
void vTaskDelete(void *t);
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio, void *h);

typedef struct { char project_name[32], version[32]; } esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0
#define heap_caps_calloc(n, s, c) calloc(n, s)
#define heap_caps_malloc(n, c) malloc(n)
#define heap_caps_free(p) free(p)
static inline uint32_t esp_random(void) { return 0x1234; }
void esp_fill_random(void *p, size_t n);

typedef struct { uint32_t size; } esp_partition_t;
#define ESP_PARTITION_TYPE_DATA 1
#define ESP_PARTITION_SUBTYPE_ANY 255
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label);
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n);

typedef struct esp_netif_obj esp_netif_t;
typedef struct { struct { uint32_t addr; } ip; } esp_netif_ip_info_t;
#define IPSTR "%u"
#define IP2STR(a) (unsigned)(a)->addr
static inline esp_netif_t *esp_netif_get_handle_from_ifkey(const char *k) { (void)k; return NULL; }
static inline esp_err_t esp_netif_get_ip_info(esp_netif_t *n, esp_netif_ip_info_t *i) { (void)n; (void)i; return ESP_FAIL; }

int64_t esp_timer_get_time(void);
typedef void *esp_timer_handle_t;
typedef struct { void (*callback)(void *); void *arg; const char *name; } esp_timer_create_args_t;
static inline esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *h) { (void)a; *h = NULL; return ESP_FAIL; }
static inline esp_err_t esp_timer_start_periodic(esp_timer_handle_t h, uint64_t us) { (void)h; (void)us; return ESP_OK; }
static inline esp_err_t esp_timer_stop(esp_timer_handle_t h) { (void)h; return ESP_OK; }

/* The server: one request at a time, made by the test. */
#define HTTP_GET 1
#define HTTP_POST 3
#define HTTP_ANY 99
#define HTTPD_RESP_USE_STRLEN -1
#define HTTPD_SOCK_ERR_TIMEOUT -3
#define HTTPD_408_REQ_TIMEOUT 408
typedef void *httpd_handle_t;
typedef struct httpd_req {
    int method;
    const char *uri;
    size_t content_len;
    const char *body, *token;       /* body as application/json; token as "Authorization: Bearer" */
    char status[40], answer[2000];
} httpd_req_t;
typedef struct { const char *uri; int method; esp_err_t (*handler)(httpd_req_t *); } httpd_uri_t;
typedef struct {
    struct {
        void *uri_match_fn;
        int max_uri_handlers, max_open_sockets, max_resp_headers, stack_size, recv_wait_timeout, send_wait_timeout, ctrl_port;
        bool lru_purge_enable;
    } httpd;
    const uint8_t *servercert, *prvtkey_pem;
    size_t servercert_len, prvtkey_len;
    int port_secure;
} httpd_ssl_config_t;
#define HTTPD_SSL_CONFIG_DEFAULT() {0}
#define httpd_uri_match_wildcard NULL
esp_err_t httpd_ssl_start(httpd_handle_t *h, httpd_ssl_config_t *c);
esp_err_t httpd_ssl_stop(httpd_handle_t h);
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u);
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *k, const char *v);
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s);
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t);
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, long n);
int httpd_send(httpd_req_t *r, const char *b, size_t n);
esp_err_t httpd_resp_send_err(httpd_req_t *r, int code, const char *m);
int httpd_req_recv(httpd_req_t *r, char *b, size_t n);
int httpd_req_to_sockfd(httpd_req_t *r);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *k, char *v, size_t n);
esp_err_t httpd_req_get_cookie_val(httpd_req_t *r, const char *k, char *v, size_t *n);
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *b, size_t n);
esp_err_t httpd_query_key_value(const char *q, const char *k, char *v, size_t n);
