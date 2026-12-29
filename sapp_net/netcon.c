#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "sapp_console.h"
#include "sapp_net.h"
#include "sapp_settings.h"

/*
 * The console over TCP. Each connection is a console transport that starts
 * unauthenticated: until "auth <password>" succeeds only that command runs.
 *
 * Clear text: the app password and every command cross the network unencrypted, so anyone
 * who can see the traffic can read them. Off unless the user sets con_port (default 0).
 */
static const char *TAG = "netcon";

#define MAX_CLIENTS 3

/*
 * Output is queued and sent by the connection's own task: write() is called from the
 * console task for replies and from any task that logs, and lwIP's own thread must never
 * end up blocked in send() on itself.
 */
#define OUT_BUF 8192

typedef struct {
    console_tp_t tp;
    int fd;
    SemaphoreHandle_t wlock;    /* one writer at a time into `out` */
    StreamBufferHandle_t out;
    /* Static buffers for `out`, ours to free. Not xStreamBufferCreateWithCaps(): in ESP-IDF
     * v5.4.1 its delete deletes the stream buffer as a queue (vSemaphoreDelete), which can
     * free the struct a second time - a heap double free when a connection closed. */
    StaticStreamBuffer_t *out_struct;
    uint8_t *out_store;
    volatile bool dead;         /* the peer is gone: drop output at once */
} client_t;

static atomic_int s_clients;   /* changed by the server task and every client task */

static void client_write(console_tp_t *tp, const char *data, size_t len)
{
    client_t *c = tp->ctx;
    if (c->dead) {
        return;
    }
    /* A reply may wait for room (a screenshot is far larger than the buffer); a log line
     * from some other task is dropped rather than wait. */
    TickType_t wait = console_current() == tp ? pdMS_TO_TICKS(3000) : 0;
    if (xSemaphoreTake(c->wlock, wait) != pdTRUE) {
        return;
    }
    while (len) {
        size_t n = xStreamBufferSend(c->out, data, len, wait);
        if (n == 0) {
            break;
        }
        data += n;
        len -= n;
    }
    xSemaphoreGive(c->wlock);
}

static bool client_alloc_out(client_t *c)
{
    c->out_struct = heap_caps_calloc(1, sizeof(StaticStreamBuffer_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    c->out_store = heap_caps_malloc(OUT_BUF + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (c->out_struct && c->out_store) {
        c->out = xStreamBufferCreateStatic(OUT_BUF, 1, c->out_store, c->out_struct);
    }
    return c->out != NULL;
}

static void client_free_out(client_t *c)
{
    if (c->out) {
        vStreamBufferDelete(c->out);
    }
    heap_caps_free(c->out_struct);
    heap_caps_free(c->out_store);
}

static void client_task(void *arg)
{
    client_t *c = arg;
    console_tp_add(&c->tp);
    client_write(&c->tp, "@ sentinel console; send: auth <password>\n", 42);
    char buf[512];
    bool alive = true;
    uint8_t fails = 0;
    while (alive) {
        /* A wrong password ("auth" runs on the shared console task and answers at once): this
         * connection, and only it, waits a second before its next line is read. */
        if (c->tp.auth_fails != fails) {
            fails = c->tp.auth_fails;
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        /* Send what is queued, then wait briefly for input. */
        size_t n;
        while (alive && (n = xStreamBufferReceive(c->out, buf, sizeof(buf), 0)) > 0) {
            for (size_t o = 0; o < n;) {
                int w = send(c->fd, buf + o, n - o, 0);
                if (w <= 0) {
                    alive = false;
                    break;
                }
                o += (size_t)w;
            }
        }
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(c->fd, &rf);
        struct timeval tv = {.tv_sec = 0, .tv_usec = 20000};
        if (alive && select(c->fd + 1, &rf, NULL, NULL, &tv) > 0) {
            int r = recv(c->fd, buf, sizeof(buf), 0);
            if (r <= 0) {
                alive = false;
            } else {
                console_tp_input(&c->tp, buf, (size_t)r);
            }
        }
    }
    c->dead = true;             /* a command still running for us finishes quickly */
    console_tp_remove(&c->tp);
    close(c->fd);
    vSemaphoreDelete(c->wlock);
    client_free_out(c);
    free(c);
    atomic_fetch_sub(&s_clients, 1);
    vTaskDelete(NULL);
}

/* After the third wrong password ("auth", sapp_core): end the connection. */
static void client_drop(console_tp_t *tp)
{
    client_t *c = tp->ctx;
    shutdown(c->fd, SHUT_RDWR);
}

static void server_task(void *arg)
{
    int port = (int)(intptr_t)arg;
    int ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls < 0) {
        ESP_LOGE(TAG, "socket: %d", errno);
        vTaskDelete(NULL);
    }
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(ls, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(ls, 2) < 0) {
        ESP_LOGE(TAG, "bind/listen on %d: %d", port, errno);
        close(ls);
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "console on TCP port %d", port);
    while (1) {
        struct sockaddr_storage pa;
        socklen_t pal = sizeof(pa);
        int fd = accept(ls, (struct sockaddr *)&pa, &pal);
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (atomic_load(&s_clients) >= MAX_CLIENTS) {   /* only this task adds */
            send(fd, "@err too many connections\n", 26, 0);
            close(fd);
            continue;
        }
        struct timeval tv = {.tv_sec = 2};
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int ka = 1, idle = 30, intvl = 5, cnt = 3;
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &ka, sizeof(ka));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
        client_t *c = calloc(1, sizeof(*c));
        if (!c) {
            close(fd);
            continue;
        }
        c->fd = fd;
        c->wlock = xSemaphoreCreateMutex();
        if (!c->wlock || !client_alloc_out(c)) {
            close(fd);
            if (c->wlock) {
                vSemaphoreDelete(c->wlock);
            }
            client_free_out(c);
            free(c);
            continue;
        }
        c->tp.name = "net";
        if (pa.ss_family == AF_INET) {      /* the lockout counts per address (sapp_auth) */
            memcpy(c->tp.peer, &((struct sockaddr_in *)&pa)->sin_addr, 4);
            c->tp.peer_known = true;
#if LWIP_IPV6
        } else if (pa.ss_family == AF_INET6) {
            memcpy(c->tp.peer, &((struct sockaddr_in6 *)&pa)->sin6_addr, 16);
            c->tp.peer_known = true;
#endif
        }
        c->tp.write = client_write;
        c->tp.ctx = c;
        c->tp.drop = client_drop;
        atomic_fetch_add(&s_clients, 1);
        if (xTaskCreate(client_task, "netcon", 4096, c, 3, NULL) != pdPASS) {
            atomic_fetch_sub(&s_clients, 1);
            close(fd);
            vSemaphoreDelete(c->wlock);
            client_free_out(c);
            free(c);
        }
    }
}

void netcon_start(void)
{
    static bool started;
    int port = cfg_get_int("con_port", 0);      /* clear text: only when the user asks */
    if (started || port <= 0) {
        return;
    }
    started = true;
    xTaskCreate(server_task, "netcon-srv", 3072, (void *)(intptr_t)port, 3, NULL);
}
