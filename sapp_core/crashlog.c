/*
 * Log capture and crash evidence (after Sentinel Bootloader's crashlog.c).
 *
 *   - Every log line goes into a 24 KiB ring in PSRAM (console "log [n]") and to console
 *     transports that asked for the log ("logs on").
 *   - The last ~2 KiB are mirrored into an RTC_NOINIT block that survives a panic or a
 *     watchdog reset. IDF 5.4.1 has no panic callback, so the block is kept valid after
 *     every line; in addition esp_panic_handler is wrapped (linker --wrap) to append the
 *     panic reason, PC, RA and fault address before the reset.
 *   - At start a block left by a crash is kept (console "crashlog").
 *
 * Sentinel's launch marker lives in LP_STORE registers, not in RTC RAM, so this block
 * cannot disturb it; the launcher's own crash block validates itself by checksum.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "riscv/rvruntime-frames.h"
#include "sapp_console.h"
#include "sapp_log.h"
#include "sentinel_log.h"

static const char *TAG = "crashlog";

#define RING_BYTES (24 * 1024)
#define LOG_LINE_MAX 384

static RTC_NOINIT_ATTR sn_cl_block_t s_live;
static RTC_NOINIT_ATTR sn_cl_block_t s_kept;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static sn_ring_t s_ring;
static vprintf_like_t s_prev;
static __thread int s_depth;    /* a transport that logs while writing must not recurse */

/* Drop colour codes and control characters so a stored line is plain text. */
static uint32_t clean(char *s, uint32_t n)
{
    uint32_t o = 0;
    for (uint32_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x1B) {
            if (i + 1 < n && s[i + 1] == '[') {
                i += 2;
                while (i < n && !((unsigned char)s[i] >= 0x40 && (unsigned char)s[i] <= 0x7E)) {
                    i++;
                }
            }
            continue;
        }
        if (c == '\r') {
            continue;
        }
        s[o++] = (c < 0x20 && c != '\n' && c != '\t') ? '?' : (char)c;
    }
    return o;
}

static int log_hook(const char *fmt, va_list ap)
{
    char buf[LOG_LINE_MAX];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(buf, sizeof(buf), fmt, copy);
    va_end(copy);
    if (n > 0) {
        uint32_t len = (uint32_t)n < sizeof(buf) ? (uint32_t)n : (uint32_t)sizeof(buf) - 1;
        len = clean(buf, len);
        if ((uint32_t)n >= sizeof(buf) && len && buf[len - 1] != '\n') {
            buf[len - 1] = '\n';
        }
        portENTER_CRITICAL_SAFE(&s_mux);
        sn_ring_put(&s_ring, buf, len);
        sn_cl_append(&s_live, buf, len);
        portEXIT_CRITICAL_SAFE(&s_mux);
        if (s_depth == 0) {
            s_depth++;
            console_broadcast_log(buf, len, console_usj());
            s_depth--;
        }
    }
    return s_prev ? s_prev(fmt, ap) : vprintf(fmt, ap);
}

/* ------------------------------------------------------------- panic */

void __real_esp_panic_handler(panic_info_t *info);

static void append_hex(char *b, size_t *o, size_t cap, const char *label, uint32_t v)
{
    static const char H[] = "0123456789abcdef";
    for (const char *p = label; *p && *o < cap; p++) {
        b[(*o)++] = *p;
    }
    for (int s = 28; s >= 0 && *o < cap; s -= 4) {
        b[(*o)++] = H[(v >> s) & 15];
    }
}

/* Runs in the panic context: no allocation, no locks, no printf. */
void __wrap_esp_panic_handler(panic_info_t *info)
{
    char b[200];
    size_t o = 0, cap = sizeof(b) - 2;
    const char *parts[] = {"PANIC ", info->reason ? info->reason : "?", " / ",
                           info->description ? info->description : "", NULL};
    for (int i = 0; parts[i]; i++) {
        for (const char *p = parts[i]; *p && o < cap; p++) {
            b[o++] = *p;
        }
    }
    const RvExcFrame *f = info->frame;
    if (f) {
        append_hex(b, &o, cap, " pc ", (uint32_t)f->mepc);
        append_hex(b, &o, cap, " ra ", (uint32_t)f->ra);
        append_hex(b, &o, cap, " sp ", (uint32_t)f->sp);
        append_hex(b, &o, cap, " mtval ", (uint32_t)f->mtval);
    }
    b[o++] = '\n';
    sn_cl_append(&s_live, b, (uint32_t)o);
    if (g_panic_abort && g_panic_abort_details) {
        o = 0;
        for (const char *p = g_panic_abort_details; *p && o < cap; p++) {
            b[o++] = *p;
        }
        b[o++] = '\n';
        sn_cl_append(&s_live, b, (uint32_t)o);
    }
    __real_esp_panic_handler(info);
}

/* ------------------------------------------------------------- start */

static const char *reason_name(uint32_t r)
{
    switch (r) {
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    default: return "reset";
    }
}

void logring_init(void)
{
    if (s_ring.cap) {
        return;
    }
    esp_reset_reason_t why = esp_reset_reason();
    bool crashed = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT;
    sn_cl_boot_t what = sn_cl_boot(&s_live, &s_kept, crashed, (uint32_t)why);
    uint8_t *mem = heap_caps_calloc(1, RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (mem) {
        sn_ring_init(&s_ring, mem, RING_BYTES);
    }
    s_prev = esp_log_set_vprintf(log_hook);
    ESP_LOGI(TAG, "crash record: %s", what == SN_CL_NEW ? "new" : what == SN_CL_OLD ? "kept from an earlier crash" : "none");
}

size_t logring_tail(char *out, size_t cap, int max_lines)
{
    if (!s_ring.cap || cap == 0) {
        if (cap) {
            out[0] = 0;
        }
        return 0;
    }
    uint8_t *snap = heap_caps_malloc(RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!snap) {
        out[0] = 0;
        return 0;
    }
    sn_ring_t view = {snap, s_ring.cap, 0, 0, 0};
    portENTER_CRITICAL_SAFE(&s_mux);
    memcpy(snap, s_ring.buf, RING_BYTES);
    view.head = s_ring.head;
    view.total = s_ring.total;
    portEXIT_CRITICAL_SAFE(&s_mux);
    uint32_t n = sn_ring_tail_lines(&view, max_lines > 0 ? (uint32_t)max_lines : UINT32_MAX, out, (uint32_t)cap);
    heap_caps_free(snap);
    return n;
}

bool crashlog_summary(char *out, size_t len)
{
    if (!sn_cl_valid(&s_kept)) {
        snprintf(out, len, "none");
        return false;
    }
    snprintf(out, len, "%s, %u bytes kept", reason_name(s_kept.h.reason), (unsigned)s_kept.h.length);
    return true;
}

/* ------------------------------------------------------------- commands */

static void print_lines(char *text)
{
    for (char *p = text; *p;) {
        char *e = strchr(p, '\n');
        if (e) {
            *e = 0;
        }
        console_line("| %s", p);
        if (!e) {
            break;
        }
        p = e + 1;
    }
}

/* crashlog [clear]: the last crash and the log lines before it */
static void cmd_crashlog(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "clear")) {
        sn_cl_invalidate(&s_kept);
        console_ok("cleared");
        return;
    }
    if (!sn_cl_valid(&s_kept)) {
        console_ok("no crash kept");
        return;
    }
    static char text[SN_CL_DATA + 1];
    sn_cl_text(&s_kept, text, sizeof(text));
    console_line("crash reason %s bytes %u", reason_name(s_kept.h.reason), (unsigned)s_kept.h.length);
    print_lines(text);
    console_ok("crashlog");
}

/* log [N]: the newest N lines of the log (default 40) */
static void cmd_log(int argc, char **argv)
{
    int want = argc > 1 ? atoi(argv[1]) : 40;
    if (want < 1 || want > 1000) {
        console_err("usage: log [1-1000]");
        return;
    }
    char *text = heap_caps_malloc(RING_BYTES + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!text) {
        console_err("no memory");
        return;
    }
    size_t n = logring_tail(text, RING_BYTES + 1, want);
    print_lines(text);
    console_ok("log %u bytes", (unsigned)n);
    heap_caps_free(text);
}

/* crash <panic|abort|twdt>: fail on purpose, to test the evidence path (hidden) */
static void cmd_crash(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    if (strcmp(mode, "panic") && strcmp(mode, "abort") && strcmp(mode, "twdt")) {
        console_err("usage: crash <panic|abort|twdt>");
        return;
    }
    ESP_LOGW(TAG, "crash test requested: %s", mode);
    console_ok("crashing: %s", mode);
    vTaskDelay(pdMS_TO_TICKS(200));
    if (!strcmp(mode, "abort")) {
        abort();
    } else if (!strcmp(mode, "twdt")) {
        esp_task_wdt_add(NULL);
        for (;;) {
        }
    }
    __builtin_trap();
}

void crashlog_register_cmds(void)
{
    console_register("log", "log [N]: newest N log lines (default 40)", cmd_log);
    console_register("crashlog", "crashlog [clear]: the last crash and the log before it", cmd_crashlog);
    console_register("crash", "crash <panic|abort|twdt>: crash on purpose (tests)", cmd_crash);
}
