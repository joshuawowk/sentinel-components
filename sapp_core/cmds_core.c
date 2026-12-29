#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "sapp.h"
#include "sapp_handoff.h"
#include "sapp_console.h"
#include "sapp_log.h"
#include "sapp_settings.h"

/* info: what is running and how it is doing */
static void cmd_info(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const esp_app_desc_t *d = esp_app_get_description();
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_BASE);
    const sapp_info_t *i = sapp_info();
    console_line("app %s project %s version %s idf %s", i && i->name[0] ? i->name : d->project_name, d->project_name, d->version, d->idf_ver);
    console_line("built %s %s", d->date, d->time);
    console_line("chip esp32p4 v%d.%d cores %d mac %02x:%02x:%02x:%02x:%02x:%02x", chip.revision / 100,
                 chip.revision % 100, chip.cores, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    console_line("mode %s reset %s", sapp_under_sentinel() ? "sentinel" : "standalone", sapp_reset_reason_str());
    console_line("usb_c %s", sapp_usb_c_is_otg() ? "otg" : "console");
    console_usj_stats_t u;
    console_usj_stats(&u);
    console_line("usb_console held %lu held_max_ms %lu dropped_gone %lu dropped_full %lu dropped_log %lu",
                 (unsigned long)u.held, (unsigned long)u.held_max_ms, (unsigned long)u.dropped_gone,
                 (unsigned long)u.dropped_full, (unsigned long)u.dropped_log);
    console_line("heap_internal %u min %u largest_dma %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    console_line("heap_psram %u min %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    char crash[48];
    crashlog_summary(crash, sizeof(crash));
    console_line("last_crash %s", crash);
    console_line("uptime_ms %lld", (long long)(esp_timer_get_time() / 1000));
    console_ok("info");
}

/* launcher: back to Sentinel's launcher */
static void cmd_launcher(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    console_ok("launcher");
    vTaskDelay(pdMS_TO_TICKS(100));     /* let the reply out */
    sapp_return_to_launcher();
}

static void cmd_restart(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    console_ok("restart");
    vTaskDelay(pdMS_TO_TICKS(100));
    sapp_restart();
}

/* logs on|off: stream the log to this connection as it is written */
static void cmd_logs(int argc, char **argv)
{
    console_tp_t *tp = console_current();
    if (argc > 1 && tp) {
        tp->logs = !strcmp(argv[1], "on");
    }
    console_ok("logs %s", tp && tp->logs ? "on" : "off");
}

/* needed: the stored length including the NUL (0 when unknown); a value over the read buffer
 * arrives as "" with needed > its size and prints as <N bytes>. */
static void cfg_print_one(const char *key, const char *val, size_t needed, void *arg)
{
    bool long_val = !val[0] && needed > 1;
    char nb[24];
    if (long_val) {
        snprintf(nb, sizeof(nb), "<%u bytes>", (unsigned)(needed - 1));
    }
    console_line("%s %s%s", key,
                 cfg_is_secret(key) ? ((val[0] || long_val) ? "<set>" : "<empty>") : (long_val ? nb : val),
                 arg ? " (launcher)" : "");
}

static void cfg_print_shared(const char *key, const char *val, void *arg)
{
    cfg_print_one(key, val, 0, arg);
}

/*
 * cfg              list settings (secrets as <set>; the launcher's shared ones marked)
 * cfg KEY          one setting
 * cfg KEY VALUE    set it ("" for empty), overriding a shared one
 * cfg -d KEY       remove it (a shared setting then applies again)
 */
static void cmd_cfg(int argc, char **argv)
{
    if (argc == 1) {
        cfg_foreach_ex(cfg_print_one, NULL);
        cfg_foreach_shared(cfg_print_shared, (void *)1);
        console_ok("cfg");
        return;
    }
    if (argc == 3 && !strcmp(argv[1], "-d")) {
        esp_err_t e = cfg_erase(argv[2]);
        if (e == ESP_OK) {
            console_ok("cfg %s removed", argv[2]);
        } else {
            console_err("cfg %s: %s", argv[2], esp_err_to_name(e));
        }
        return;
    }
    if (argc == 2) {
        char val[128];
        if (!cfg_get_str(argv[1], val, sizeof(val))) {
            console_err("cfg %s not set", argv[1]);
        } else {
            console_ok("cfg %s %s%s", argv[1], cfg_is_secret(argv[1]) ? "<set>" : val,
                       cfg_is_shared(argv[1]) ? " (launcher)" : "");
        }
        return;
    }
    esp_err_t e = cfg_set_str(argv[1], argv[2]);
    if (e == ESP_OK) {
        console_ok("cfg %s set", argv[1]);
    } else {
        console_err("cfg %s: %s", argv[1], esp_err_to_name(e));
    }
}

#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
#define CPU_SAMPLE_MS 1000

typedef struct {
    UBaseType_t number;
    configRUN_TIME_COUNTER_TYPE run;
} task_run_t;
#endif

/* tasks: stack headroom and core of every task, and with FreeRTOS run-time stats its share of one core over the
 * last CPU_SAMPLE_MS. A window, not the time since the start: the 32-bit counters wrap after 71 minutes. */
static void cmd_tasks(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    UBaseType_t cap = uxTaskGetNumberOfTasks() + 8;     /* room for tasks that start meanwhile */
    TaskStatus_t *st = malloc(sizeof(TaskStatus_t) * cap);
    if (!st) {
        console_err("no memory");
        return;
    }
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    task_run_t *was = malloc(sizeof(task_run_t) * cap);
    if (!was) {
        free(st);
        console_err("no memory");
        return;
    }
    configRUN_TIME_COUNTER_TYPE t0 = 0, t1 = 0;
    UBaseType_t n_was = uxTaskGetSystemState(st, cap, &t0);
    for (UBaseType_t i = 0; i < n_was; i++) {           /* numbers only: a task may end and its name go with it */
        was[i] = (task_run_t){st[i].xTaskNumber, st[i].ulRunTimeCounter};
    }
    vTaskDelay(pdMS_TO_TICKS(CPU_SAMPLE_MS));
    UBaseType_t n = uxTaskGetSystemState(st, cap, &t1);
    configRUN_TIME_COUNTER_TYPE window = t1 - t0;
#else
    UBaseType_t n = uxTaskGetSystemState(st, cap, NULL);
#endif
    for (UBaseType_t i = 0; i < n; i++) {
        BaseType_t core = xTaskGetCoreID(st[i].xHandle);    /* "any": not tied to one (yet) */
        char cpu[24] = "";
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
        configRUN_TIME_COUNTER_TYPE before = 0;             /* a task that started meanwhile: all it has run */
        for (UBaseType_t k = 0; k < n_was; k++) {
            if (was[k].number == st[i].xTaskNumber) {
                before = was[k].run;
                break;
            }
        }
        unsigned tenths = window ? (unsigned)((uint64_t)(configRUN_TIME_COUNTER_TYPE)(st[i].ulRunTimeCounter - before)
                                              * 1000 / window) : 0;
        snprintf(cpu, sizeof(cpu), " cpu %3u.%u%%", tenths / 10, tenths % 10);
#endif
        console_line("%-16s prio %2u stack_free %5u core %s%s", st[i].pcTaskName, (unsigned)st[i].uxCurrentPriority,
                     (unsigned)st[i].usStackHighWaterMark, core == 0 ? "0" : core == 1 ? "1" : "any", cpu);
    }
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    free(was);
#endif
    free(st);
    console_ok("tasks %u", (unsigned)n);
}

esp_err_t handoff_write_leaving(const char *app, const char *arg);

/*
 * handoff                   how this app was started: "handoff from <project> arg <text>", or none
 * handoff APP [ARG]         ask the launcher to start APP (project name or shown name) with ARG,
 *                           then return to it; quote either to keep spaces
 */
static void cmd_handoff(int argc, char **argv)
{
    if (argc == 1) {
        char arg[SAPP_HANDOFF_MAX + 1], from[SAPP_HANDOFF_MAX + 1];
        if (sapp_handoff_arg(arg, sizeof(arg), from, sizeof(from))) {
            console_ok("handoff from %s arg %s", from[0] ? from : "-", arg[0] ? arg : "-");
        } else {
            console_ok("handoff none available %d", sapp_handoff_available());
        }
        return;
    }
    if (argc > 3) {
        console_err("usage: handoff [APP [ARG]] (quote an argument with spaces)");
        return;
    }
    esp_err_t e = handoff_write_leaving(argv[1], argc > 2 ? argv[2] : NULL);
    if (e != ESP_OK) {
        console_err("handoff: %s", e == ESP_ERR_NOT_SUPPORTED ? "the launcher takes no handoffs (v0.1.14 or later does)"
                                                              : esp_err_to_name(e));
        if (e != ESP_FAIL) {
            return;
        }                               /* ESP_FAIL: too late to go on, as in sapp_handoff() */
    } else {
        console_ok("handoff %s", argv[1]);
    }
    vTaskDelay(pdMS_TO_TICKS(100));     /* let the reply out */
    sapp_return_to_launcher();
}

void sapp_auth_register_cmds(void);
void crashlog_register_cmds(void);

void cmds_core_register(void)
{
    sapp_auth_register_cmds();
    crashlog_register_cmds();
    console_register("info", "info: app, chip, memory, uptime", cmd_info);
    console_register("launcher", "launcher: return to Sentinel", cmd_launcher);
    console_register("restart", "restart: restart this app", cmd_restart);
    console_register("logs", "logs on|off: stream the log to this connection", cmd_logs);
    console_register("cfg", "cfg [KEY [VALUE]] | cfg -d KEY: settings", cmd_cfg);
    console_register("tasks", "tasks: stack headroom and core per task; CPU share over 1 s with run-time stats", cmd_tasks);
    console_register("handoff", "handoff [APP [ARG]]: how this app was started; start another app with ARG", cmd_handoff);
}
