/*
 * Wi-Fi data path trace (CONFIG_SAPP_NET_TRACE, development builds only).
 *
 * Timestamps every step a packet takes between lwIP and the ESP32-C6, so a stall seen on
 * the wire can be placed: lwIP handing a frame to the Wi-Fi netif (and whether it was
 * refused), each SDIO block write to the C6 and read from it, every read of the C6's
 * free-buffer count, the C6's "stop sending" flag (sampled every millisecond), and each
 * received frame handed to lwIP. The esp_hosted and esp_netif functions are wrapped at link
 * time (-Wl,--wrap, see CMakeLists.txt), so the managed components stay unmodified.
 *
 * Console: `wtrace` (state), `wtrace on|off|clear`, `wtrace mark N`, `wtrace dump [FROM_MS]`
 * (the events since FROM_MS as one binary blob of 8-byte records: u32 time in us, u8 event,
 * u8 a, u16 v; tools: tests/device/wtrace_read.py).
 */
#include "sdkconfig.h"
#if CONFIG_SAPP_NET_TRACE
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "sapp_console.h"
#include "net_priv.h"

enum {
    WT_TX = 1,      /* lwIP -> Wi-Fi netif: a = 0 sent on, else refused (low byte of the error); v = length */
    WT_RX = 2,      /* Wi-Fi netif -> lwIP: a = kind (see the wrap), v = length */
    WT_SWR = 3,     /* SDIO block write to the C6 done: a = blocks (512 B), v = microseconds it took */
    WT_SWR_ERR = 4, /* ... failed */
    WT_SRD = 5,     /* SDIO block read from the C6 done: a = blocks, v = microseconds */
    WT_SRD_ERR = 6,
    WT_TOK = 7,     /* the C6's buffer counter read: a = register, v = bits 16-31 of the value */
    WT_REG = 8,     /* any other register read: a = register, v = microseconds */
    WT_THR = 9,     /* the C6's throttle flag changed: a = new value */
    WT_MARK = 10,   /* `wtrace mark N`: v = N */
    WT_RXP = 11,    /* after a group-addressed or UDP WT_RX: a = its flags, v = UDP port or EtherType */
};

typedef struct __attribute__((packed)) {
    uint32_t t;
    uint8_t ev;
    uint8_t a;
    uint16_t v;
} wt_ev_t;

#define WT_N (256 * 1024)       /* 2 MB of PSRAM: several minutes of traffic */
#define WT_TOKEN_REG 0x44       /* ESP_SLAVE_TOKEN_RDATA's low byte (sdio_reg.h) */

static wt_ev_t *s_ring;
static volatile uint32_t s_n;
static volatile bool s_on;

static inline void wt_put(uint8_t ev, uint8_t a, uint32_t v)
{
    if (!s_on) {
        return;
    }
    uint32_t i = __atomic_fetch_add(&s_n, 1, __ATOMIC_RELAXED);
    wt_ev_t *e = &s_ring[i % WT_N];
    e->t = (uint32_t)esp_timer_get_time();
    e->ev = ev;
    e->a = a;
    e->v = v > 0xFFFF ? 0xFFFF : (uint16_t)v;
}

/* ---- link-time wraps ---- */

esp_err_t __real_esp_netif_transmit_wrap(esp_netif_t *esp_netif, void *data, size_t len, void *netstack_buf);
esp_err_t __wrap_esp_netif_transmit_wrap(esp_netif_t *esp_netif, void *data, size_t len, void *netstack_buf)
{
    esp_err_t r = __real_esp_netif_transmit_wrap(esp_netif, data, len, netstack_buf);
    wt_put(WT_TX, r == ESP_OK ? 0 : (uint8_t)(r & 0xFF) | 0x80, len);
    return r;
}

esp_err_t __real_esp_netif_receive(esp_netif_t *esp_netif, void *buffer, size_t len, void *eb);
esp_err_t __wrap_esp_netif_receive(esp_netif_t *esp_netif, void *buffer, size_t len, void *eb)
{
    /* a: bit 0 group-addressed, bit 1 broadcast, bits 2-3 IPv4 (1) / IPv6 (2) / other (0),
     * bit 4 UDP, bit 5 TCP; then a WT_RXP record with the UDP port (or the EtherType). */
    const uint8_t *p = buffer;
    uint8_t a = 0;
    uint16_t port = 0;
    if (len >= 14) {
        a |= (p[0] & 1) ? 1 : 0;
        a |= (p[0] == 0xFF && p[1] == 0xFF) ? 2 : 0;
        uint16_t et = (uint16_t)(p[12] << 8 | p[13]);
        port = et;
        size_t l4 = 0;
        uint8_t proto = 0;
        if (et == 0x0800 && len >= 34) {
            a |= 1 << 2;
            proto = p[23];
            l4 = 14 + (size_t)(p[14] & 0x0F) * 4;
        } else if (et == 0x86DD && len >= 54) {
            a |= 2 << 2;
            proto = p[20];
            l4 = 54;
        }
        if (proto == 17 && l4 + 4 <= len) {
            a |= 1 << 4;
            port = (uint16_t)(p[l4 + 2] << 8 | p[l4 + 3]);
        } else if (proto == 6) {
            a |= 1 << 5;
        }
    }
    wt_put(WT_RX, a, len);
    if (a & 0x13) {         /* group-addressed or UDP: say which */
        wt_put(WT_RXP, a, port);
    }
    return __real_esp_netif_receive(esp_netif, buffer, len, eb);
}

int __real_hosted_sdio_write_block(void *ctx, uint32_t reg, uint8_t *data, uint16_t size, bool lock_required);
int __wrap_hosted_sdio_write_block(void *ctx, uint32_t reg, uint8_t *data, uint16_t size, bool lock_required)
{
    int64_t t = esp_timer_get_time();
    int r = __real_hosted_sdio_write_block(ctx, reg, data, size, lock_required);
    wt_put(r ? WT_SWR_ERR : WT_SWR, (size + 511) / 512, (uint32_t)(esp_timer_get_time() - t));
    return r;
}

int __real_hosted_sdio_read_block(void *ctx, uint32_t reg, uint8_t *data, uint16_t size, bool lock_required);
int __wrap_hosted_sdio_read_block(void *ctx, uint32_t reg, uint8_t *data, uint16_t size, bool lock_required)
{
    int64_t t = esp_timer_get_time();
    int r = __real_hosted_sdio_read_block(ctx, reg, data, size, lock_required);
    wt_put(r ? WT_SRD_ERR : WT_SRD, (size + 511) / 512, (uint32_t)(esp_timer_get_time() - t));
    return r;
}

int __real_hosted_sdio_read_reg(void *ctx, uint32_t reg, uint8_t *data, uint16_t size, bool lock_required);
int __wrap_hosted_sdio_read_reg(void *ctx, uint32_t reg, uint8_t *data, uint16_t size, bool lock_required)
{
    int64_t t = esp_timer_get_time();
    int r = __real_hosted_sdio_read_reg(ctx, reg, data, size, lock_required);
    if ((reg & 0xFF) == WT_TOKEN_REG && size >= 4 && !r) {
        uint32_t v;
        memcpy(&v, data, 4);
        wt_put(WT_TOK, reg & 0xFF, v >> 16);
    } else {
        wt_put(WT_REG, reg & 0xFF, (uint32_t)(esp_timer_get_time() - t));
    }
    return r;
}

/* ---- the C6's throttle flag ---- */

extern volatile uint8_t wifi_tx_throttling;     /* esp_hosted transport_drv.c */

static void sampler(void *arg)
{
    uint8_t last = 0;
    for (;;) {
        uint8_t now = wifi_tx_throttling;
        if (now != last) {
            wt_put(WT_THR, now, 0);
            last = now;
        }
        vTaskDelay(1);
    }
}

/* ---- console ---- */

static void cmd_wtrace(int argc, char **argv)
{
    if (!s_ring) {
        console_err("no trace buffer");
        return;
    }
    if (argc >= 2 && !strcmp(argv[1], "on")) {
        s_on = true;
    } else if (argc >= 2 && !strcmp(argv[1], "off")) {
        s_on = false;
    } else if (argc >= 2 && !strcmp(argv[1], "clear")) {
        bool was = s_on;
        s_on = false;
        vTaskDelay(pdMS_TO_TICKS(5));
        s_n = 0;
        s_on = was;
    } else if (argc >= 3 && !strcmp(argv[1], "mark")) {
        wt_put(WT_MARK, 0, (uint32_t)strtoul(argv[2], NULL, 0));
    } else if (argc >= 2 && !strcmp(argv[1], "dump")) {
        uint32_t from_us = argc >= 3 ? (uint32_t)strtoul(argv[2], NULL, 0) * 1000u : 0;
        bool was = s_on;
        s_on = false;
        vTaskDelay(pdMS_TO_TICKS(5));
        uint32_t n = s_n, first = n > WT_N ? n - WT_N : 0;
        uint32_t i = first;
        while (i < n && s_ring[i % WT_N].t < from_us) {
            i++;
        }
        /* In pieces so a wrap of the ring is handled and lines stay short. */
        while (i < n) {
            uint32_t k = n - i, at = i % WT_N;
            if (k > 1536) {
                k = 1536;
            }
            if (at + k > WT_N) {
                k = WT_N - at;
            }
            console_send_blob((const uint8_t *)&s_ring[at], k * sizeof(wt_ev_t));
            i += k;
        }
        s_on = was;
        console_ok("wtrace dump %lu events", (unsigned long)(n - first));
        return;
    }
    console_ok("wtrace %s events %lu (ring %u) throttle %u now_ms %lld", s_on ? "on" : "off", (unsigned long)s_n,
               (unsigned)WT_N, (unsigned)wifi_tx_throttling, (long long)(esp_timer_get_time() / 1000));
}

void net_trace_init(void)
{
    s_ring = heap_caps_calloc(WT_N, sizeof(wt_ev_t), MALLOC_CAP_SPIRAM);
    if (!s_ring) {
        return;
    }
    xTaskCreatePinnedToCore(sampler, "wtrace", 2048, NULL, 22, NULL, 1);
    console_register("wtrace", "wtrace [on|off|clear|mark N|dump [FROM_MS]]: Wi-Fi data path trace", cmd_wtrace);
    s_on = true;
}
#else
void net_trace_init(void)
{
}
#endif
