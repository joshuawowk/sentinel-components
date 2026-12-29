#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sapp.h"
#include "sapp_console.h"

#define MAX_CMDS 64
#define LINE_MAX_LEN 512
#define QUEUE_LEN 4

static struct {
    const char *name, *help;
    console_fn_t fn;
} s_cmds[MAX_CMDS];
static int s_ncmds;

typedef struct {
    console_tp_t *tp;
    char line[LINE_MAX_LEN];
} pending_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_tp_lock;     /* the transport list */
static console_tp_t *s_tps;
static console_tp_t *volatile s_cur;    /* transport of the running command */
static console_tp_t s_usj;
static bool s_started;

/* The data console_send_blob() sent for the running command: its last line, "@ok", carries the
 * length and the CRC-32, so the host can tell a transfer that lost lines. */
static struct {
    bool sent;
    size_t len;
    uint32_t crc;       /* running value, before the final inversion */
} s_blob;

/* What the USB-Serial-JTAG writers waited for and dropped; see console_usj_stats_t. */
static console_usj_stats_t s_usj_stats;
/* Time the running command's replies have waited since the host last took something. */
static TickType_t s_usj_idle;

/* CRC-32 (IEEE 802.3, as zlib's crc32) in pieces: start with ~0, invert the result. */
static uint32_t crc32_add(uint32_t crc, const uint8_t *p, size_t n)
{
    static const uint32_t T[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ T[crc & 15];
        crc = (crc >> 4) ^ T[crc & 15];
    }
    return crc;
}

static void reply_begin(void)
{
    memset(&s_blob, 0, sizeof(s_blob));
    s_usj_idle = 0;
}

void console_register(const char *name, const char *help, console_fn_t fn)
{
    for (int i = 0; i < s_ncmds; i++) {
        if (!strcmp(s_cmds[i].name, name)) {
            s_cmds[i].help = help;      /* a later registration replaces an earlier one */
            s_cmds[i].fn = fn;
            return;
        }
    }
    if (s_ncmds < MAX_CMDS) {
        s_cmds[s_ncmds].name = name;
        s_cmds[s_ncmds].help = help;
        s_cmds[s_ncmds].fn = fn;
        s_ncmds++;
    }
}

console_tp_t *console_current(void)
{
    return s_cur;
}

console_tp_t *console_usj(void)
{
    return &s_usj;
}

static void out(const char *s, size_t n)
{
    console_tp_t *tp = s_cur ? s_cur : &s_usj;
    if (tp->write) {
        tp->write(tp, s, n);
    }
}

/* `tail` (may be "") ends the line whatever the length of the text before it. */
static void vline(const char *prefix, const char *tail, const char *fmt, va_list ap)
{
    /* Start on a fresh line: a log message from another task may be half printed,
     * and a reply glued to its tail would not be recognised by the host. */
    char buf[400];
    int n = snprintf(buf, sizeof(buf), "\n%s", prefix);
    /* The text ends at buf[end - 1] at the latest, with its NUL after it: a longer reply is cut
     * there. The tail and the newline take the rest. */
    const int end = (int)(sizeof(buf) - 3 - strlen(tail));
    int m = vsnprintf(buf + n, (size_t)(end - n) + 1, fmt, ap);
    n += m > 0 ? m : 0;
    if (n > end) {
        n = end;
    }
    /* An app that ends its reply in the length itself ("bytes=N") does not get it twice. */
    const char *crc = strstr(tail, " crc=");
    if (crc && n >= crc - tail && !strncmp(buf + n - (crc - tail), tail, (size_t)(crc - tail))) {
        tail = crc;
    }
    memcpy(buf + n, tail, strlen(tail));
    n += (int)strlen(tail);
    buf[n++] = '\n';
    out(buf, (size_t)n);
}

void console_ok(const char *fmt, ...)
{
    char tail[40] = "";
    if (s_blob.sent) {
        snprintf(tail, sizeof(tail), " bytes=%lu crc=%08lx", (unsigned long)s_blob.len,
                 (unsigned long)(uint32_t)~s_blob.crc);
    }
    va_list ap;
    va_start(ap, fmt);
    vline("@ok ", tail, fmt, ap);
    va_end(ap);
}

void console_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vline("@err ", "", fmt, ap);
    va_end(ap);
}

void console_line(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vline("@ ", "", fmt, ap);
    va_end(ap);
}

void console_send_blob(const uint8_t *data, size_t len)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char line[7 + 4 * 300 + 2];
    size_t pos = 0;
    if (!s_blob.sent) {
        s_blob.sent = true;
        s_blob.crc = 0xffffffffu;
    }
    s_blob.len += len;
    s_blob.crc = crc32_add(s_blob.crc, data, len);
    while (pos < len) {
        size_t chunk = len - pos > 900 ? 900 : len - pos;       /* 900 bytes -> 1200 chars */
        size_t o = 7;
        memcpy(line, "\n@data ", 7);
        for (size_t i = 0; i < chunk; i += 3) {
            uint32_t v = (uint32_t)data[pos + i] << 16;
            if (i + 1 < chunk) {
                v |= (uint32_t)data[pos + i + 1] << 8;
            }
            if (i + 2 < chunk) {
                v |= data[pos + i + 2];
            }
            line[o++] = T[(v >> 18) & 63];
            line[o++] = T[(v >> 12) & 63];
            line[o++] = i + 1 < chunk ? T[(v >> 6) & 63] : '=';
            line[o++] = i + 2 < chunk ? T[v & 63] : '=';
        }
        line[o++] = '\n';
        out(line, o);
        pos += chunk;
    }
}

/* ------------------------------------------------------------ transports */

void console_tp_add(console_tp_t *tp)
{
    tp->len = 0;
    xSemaphoreTake(s_tp_lock, portMAX_DELAY);
    tp->next = s_tps;
    s_tps = tp;
    xSemaphoreGive(s_tp_lock);
}

static bool tp_registered(const console_tp_t *tp)
{
    for (console_tp_t *t = s_tps; t; t = t->next) {
        if (t == tp) {
            return true;
        }
    }
    return false;
}

void console_tp_remove(console_tp_t *tp)
{
    xSemaphoreTake(s_tp_lock, portMAX_DELAY);
    for (console_tp_t **pp = &s_tps; *pp; pp = &(*pp)->next) {
        if (*pp == tp) {
            *pp = tp->next;
            break;
        }
    }
    xSemaphoreGive(s_tp_lock);
    /* A command from it may be running: its replies would go to freed memory. Lines it
     * still has queued are dropped by the console task (it is no longer registered). */
    while (s_cur == tp) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void console_tp_input(console_tp_t *tp, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (c == '\r' || c == '\n') {
            if (tp->len == 0) {
                continue;
            }
            if (tp->len >= sizeof(tp->line)) {
                tp->len = 0;            /* overlong: drop it */
                continue;
            }
            pending_t *p = heap_caps_malloc(sizeof(*p), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!p) {
                p = malloc(sizeof(*p));
            }
            tp->lines++;
            if (p) {
                p->tp = tp;
                memcpy(p->line, tp->line, tp->len);
                p->line[tp->len] = 0;
                if (xQueueSend(s_queue, &p, pdMS_TO_TICKS(1000)) != pdTRUE) {
                    free(p);
                }
            }
            tp->len = 0;
        } else if (tp->len < sizeof(tp->line)) {
            tp->line[tp->len++] = c;
        } else {
            tp->len = sizeof(tp->line);     /* remember it is overlong */
        }
    }
}

void console_broadcast_log(const char *text, size_t len, const console_tp_t *skip)
{
    if (!s_tp_lock || xSemaphoreTake(s_tp_lock, 0) != pdTRUE) {
        return;                 /* never wait in the log path */
    }
    for (console_tp_t *t = s_tps; t; t = t->next) {
        if (t != skip && t->logs && t->authed && t->write) {
            t->write(t, text, len);
        }
    }
    xSemaphoreGive(s_tp_lock);
}

/* ------------------------------------------------------------ dispatch */

static void cmd_help(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (int i = 0; i < s_ncmds; i++) {
        console_line("%s", s_cmds[i].help);
    }
    console_ok("%d commands", s_ncmds);
}

/* An app that may refuse to be left from afar (sapp_remote_set_refuse()). Not in a header: sapp_remote declares it. */
static bool (*volatile s_remote_gate)(char *text, size_t cap, bool leaving);

void console_set_remote_gate(bool (*fn)(char *text, size_t cap, bool leaving))
{
    s_remote_gate = fn;
}

/* The commands of sapp_core that end the running app ("crash": three in a row, and Sentinel starts its launcher). */
static bool ends_app(int argc, char **argv)
{
    return !strcmp(argv[0], "launcher") || !strcmp(argv[0], "restart") || !strcmp(argv[0], "crash") ||
           (!strcmp(argv[0], "handoff") && argc > 1);
}

static void dispatch(console_tp_t *tp, char *line)
{
    char *argv[16];
    int argc = 0;
    char *p = line;
    while (*p && argc < 16) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        if (*p == '"') {
            /* "quoted argument" keeps its spaces; \" and \\ inside it are literal */
            char *dst = ++p;
            argv[argc++] = dst;
            while (*p && *p != '"') {
                if (*p == '\\' && (p[1] == '"' || p[1] == '\\')) {
                    p++;
                }
                *dst++ = *p++;
            }
            if (*p) {
                p++;
            }
            *dst = 0;
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') {
                p++;
            }
            if (*p) {
                *p++ = 0;
            }
        }
    }
    if (argc == 0) {
        return;
    }
    if (!tp->authed && strcmp(argv[0], "auth") != 0) {
        console_err("auth required");
        return;
    }
    for (int i = 0; i < s_ncmds; i++) {
        if (!strcmp(s_cmds[i].name, argv[0])) {
            tp->commands++;
            char why[161] = "";
            bool (*gate)(char *, size_t, bool) = tp->peer_known && ends_app(argc, argv) ? s_remote_gate : NULL;
            if (gate && gate(why, sizeof(why), true)) {
                console_err("%s", why);
                return;
            }
            s_cmds[i].fn(argc, argv);
            if (gate) {
                gate(why, sizeof(why), false);  /* still here: it did not end the app */
            }
            return;
        }
    }
    console_err("unknown command '%s' (try help)", argv[0]);
}

static void console_task(void *arg)
{
    (void)arg;
    while (1) {
        pending_t *p;
        if (xQueueReceive(s_queue, &p, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        xSemaphoreTake(s_tp_lock, portMAX_DELAY);
        bool live = tp_registered(p->tp);
        if (live) {
            s_cur = p->tp;      /* set under the lock: remove() then waits for the command */
        }
        xSemaphoreGive(s_tp_lock);
        if (live) {
            reply_begin();
            dispatch(p->tp, p->line);
            reply_begin();      /* a line written outside a command is no blob's end */
            s_cur = NULL;
        }
        free(p);
    }
}

/* ------------------------------------------------------------ USB-Serial-JTAG */

/* Set while the app has the port as a raw byte link (console_usj_divert). */
static console_raw_fn_t volatile s_raw_fn;
static void *volatile s_raw_arg;

/*
 * How long a reply waits for a host that is there. usb_serial_jtag_is_connected() is not that: it
 * is a flag ESP-IDF drops when a few frame starts (one a millisecond) are late, and raises at the
 * next one. A reply that went by the flag alone lost lines in the middle of a transfer (issue
 * 133). So a line waits up to USJ_LINE_MS for the flag.
 *
 * No command arrives without a host, but the cable can go while a long reply is under way, or the
 * program at the other end can stop reading. The waits of one command therefore add up, until the
 * host takes something, to USJ_IDLE_MS at most; after that its lines are written only if that
 * needs no wait, and dropped otherwise. While the flag is up, one line may use all of that to get
 * room in the transmit buffer: a limit for each line would lose lines in a pause the command as a
 * whole waits out. Nothing is
 * written while the flag stays down: it would sit in the buffer and answer the next host's first
 * command.
 */
#define USJ_LINE_MS 200
#define USJ_IDLE_MS 1000

/* Ticks the running command may still wait. */
static TickType_t usj_wait_left(void)
{
    const TickType_t all = pdMS_TO_TICKS(USJ_IDLE_MS);
    return s_usj_idle < all ? all - s_usj_idle : 0;
}

/* The connected flag, waiting for it to come back. */
static bool usj_wait_connected(void)
{
    if (usb_serial_jtag_is_connected()) {
        return true;
    }
    const TickType_t t0 = xTaskGetTickCount(), left = usj_wait_left(), line = pdMS_TO_TICKS(USJ_LINE_MS);
    const TickType_t most = left < line ? left : line;
    TickType_t waited = 0;
    bool up = false;
    while (!up && waited < most && !s_raw_fn) {
        vTaskDelay(1);
        waited = xTaskGetTickCount() - t0;
        up = usb_serial_jtag_is_connected();
    }
    s_usj_idle += waited;
    if (up) {
        s_usj_stats.held++;
        uint32_t ms = (uint32_t)waited * portTICK_PERIOD_MS;
        if (ms > s_usj_stats.held_max_ms) {
            s_usj_stats.held_max_ms = ms;
        }
    }
    return up;
}

static void usj_write(console_tp_t *tp, const char *s, size_t n)
{
    if (s_raw_fn || sapp_usb_c_is_otg()) {
        return;                 /* handed to the app, or USB-C belongs to the OTG controller */
    }
    /* Only a reply waits: a line written outside a command may have no host to go to. */
    const bool reply = s_cur == tp;
    if (reply ? !usj_wait_connected() : !usb_serial_jtag_is_connected()) {
        if (reply) {
            s_usj_stats.dropped_gone++;
        }
        return;
    }
    while (n && !s_raw_fn) {
        const TickType_t wait = reply ? usj_wait_left() : pdMS_TO_TICKS(USJ_LINE_MS);
        const TickType_t t0 = xTaskGetTickCount();
        int w = usb_serial_jtag_write_bytes(s, n, wait);
        if (w <= 0) {
            if (reply) {
                s_usj_idle += xTaskGetTickCount() - t0;
                s_usj_stats.dropped_full++;
            }
            return;             /* nobody is reading; drop instead of blocking */
        }
        if (reply) {
            s_usj_idle = 0;
        }
        s += w;
        n -= (size_t)w;
    }
}

/*
 * Log lines for USB-Serial-JTAG, from the log hook. Each line goes to the driver in one piece
 * (one ring-buffer send), like the console's replies, so a log line from another task can
 * never land inside a reply or a screenshot's @data line. Lines are dropped rather than waited
 * for when nobody reads the port: after one write times out, the next ones do not wait until
 * one goes through. False before the driver is installed (the caller then uses stdout).
 */
static volatile bool s_usj_ready, s_usj_stalled;

bool console_usj_log(const char *s, size_t n)
{
    if (!s_usj_ready) {
        return false;
    }
    if (s_raw_fn) {
        return true;            /* the app's raw link: a log line would corrupt it */
    }
    if (n) {
        int w = 0;
        if (usb_serial_jtag_is_connected()) {
            w = usb_serial_jtag_write_bytes(s, n, s_usj_stalled ? 0 : pdMS_TO_TICKS(20));
            s_usj_stalled = w <= 0;
        }
        if (w <= 0) {
            s_usj_stats.dropped_log++;
        }
    }
    return true;
}

void console_usj_stats(console_usj_stats_t *out)
{
    *out = s_usj_stats;
}

static void usj_task(void *arg)
{
    (void)arg;
    char buf[128];
    while (1) {
        int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(100));
        if (n > 0) {
            console_raw_fn_t fn = s_raw_fn;
            if (fn) {
                fn((const uint8_t *)buf, (size_t)n, s_raw_arg);
            } else {
                console_tp_input(&s_usj, buf, (size_t)n);
            }
        }
    }
}

void console_usj_divert(console_raw_fn_t fn, void *arg)
{
    if (fn) {
        s_raw_arg = arg;        /* before fn: the reader takes fn, then arg */
        s_raw_fn = fn;
    } else {
        s_usj.len = 0;          /* a half line from before the hand-over belongs to nobody; */
        s_raw_fn = NULL;        /* nothing touches it while the bytes go to the app */
    }
}

bool console_usj_diverted(void)
{
    return s_raw_fn != NULL;
}

size_t console_usj_raw_write(const void *data, size_t len, uint32_t wait_ms)
{
    if (!s_usj_ready || !usb_serial_jtag_is_connected()) {
        return 0;
    }
    const uint8_t *p = data;
    size_t done = 0;
    while (done < len) {
        int w = usb_serial_jtag_write_bytes(p + done, len - done, pdMS_TO_TICKS(wait_ms));
        if (w <= 0) {
            break;              /* nobody reads the port */
        }
        done += (size_t)w;
    }
    return done;
}

void console_start(void)
{
    if (s_started) {
        return;
    }
    s_started = true;
    s_tp_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(QUEUE_LEN, sizeof(pending_t *));
    console_register("help", "help: list commands", cmd_help);

    usb_serial_jtag_driver_config_t cfg = {.rx_buffer_size = 1024, .tx_buffer_size = 4096};
    if (usb_serial_jtag_driver_install(&cfg) == ESP_OK) {
        /* Everything goes through the driver from here on: stdout too (printf), so nothing
         * writes the port's FIFO behind the driver's back, and log lines through
         * console_usj_log() in one piece. */
        usb_serial_jtag_vfs_use_driver();
        s_usj_ready = true;
    }
    s_usj.name = "usb-jtag";
    s_usj.write = usj_write;
    s_usj.authed = true;        /* physical access */
    s_usj.logs = false;         /* the log already reaches it through stdout */
    console_tp_add(&s_usj);

    xTaskCreate(console_task, "console", 8192, NULL, 3, NULL);
    xTaskCreate(usj_task, "con-usj", 4096, NULL, 3, NULL);
}
