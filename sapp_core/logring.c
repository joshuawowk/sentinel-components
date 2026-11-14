#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sapp_console.h"
#include "sapp_log.h"

/*
 * Every log line also goes into a ring buffer (for the "log" command, which works over the
 * network when USB-C is busy being a HID device) and to transports that asked for the log.
 */
#define RING_SIZE (24 * 1024)

static char *s_ring;
static size_t s_head;           /* next write position */
static uint64_t s_total;        /* bytes ever written */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_prev;
static __thread int s_depth;    /* a transport that logs while writing must not recurse */

static void ring_put(const char *s, size_t n)
{
    if (!s_ring) {
        return;
    }
    if (n > RING_SIZE) {
        s += n - RING_SIZE;
        n = RING_SIZE;
    }
    portENTER_CRITICAL(&s_mux);
    size_t first = RING_SIZE - s_head < n ? RING_SIZE - s_head : n;
    memcpy(s_ring + s_head, s, first);
    memcpy(s_ring, s + first, n - first);
    s_head = (s_head + n) % RING_SIZE;
    s_total += n;
    portEXIT_CRITICAL(&s_mux);
}

static int log_vprintf(const char *fmt, va_list ap)
{
    char buf[256];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(buf, sizeof(buf), fmt, copy);
    va_end(copy);
    if (n > 0) {
        size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
        ring_put(buf, len);
        if (s_depth == 0) {
            s_depth++;
            console_broadcast_log(buf, len, console_usj());
            s_depth--;
        }
    }
    return s_prev ? s_prev(fmt, ap) : vprintf(fmt, ap);
}

void logring_init(void)
{
    if (s_ring) {
        return;
    }
    s_ring = heap_caps_malloc(RING_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_prev = esp_log_set_vprintf(log_vprintf);
}

size_t logring_tail(char *out, size_t cap, int max_lines)
{
    if (!s_ring || cap == 0) {
        return 0;
    }
    portENTER_CRITICAL(&s_mux);
    bool wrapped = s_total > RING_SIZE;
    size_t avail = wrapped ? RING_SIZE : (size_t)s_total;
    size_t n = avail < cap - 1 ? avail : cap - 1;
    size_t from = (s_head + RING_SIZE - n) % RING_SIZE;
    size_t first = RING_SIZE - from < n ? RING_SIZE - from : n;
    memcpy(out, s_ring + from, first);
    memcpy(out + first, s_ring, n - first);
    portEXIT_CRITICAL(&s_mux);
    out[n] = 0;
    /* Start at a line boundary, then keep only the last max_lines lines. */
    char *p = out;
    if (n < avail || wrapped) {
        char *nl = memchr(p, '\n', n);
        if (nl) {
            p = nl + 1;
        }
    }
    if (max_lines > 0) {
        int lines = 0;
        char *q = out + n;
        while (q > p) {
            q--;
            if (*q == '\n' && q != out + n - 1 && ++lines == max_lines) {
                p = q + 1;
                break;
            }
        }
    }
    size_t len = (size_t)(out + n - p);
    memmove(out, p, len + 1);
    return len;
}
