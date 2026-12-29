/*
 * ESP32-P4 before revision v3.0: a hardware loop loses a turn when its last instruction traps because the vector unit or the
 * FPU is switched off (sapp_core/hwloop_trap.S). This runs loops of 1000 turns on core 1 while a timer interrupts that core
 * every 20 to 40 us, and counts the runs that did not make 1000 turns:
 *
 *   interrupts      nothing but the interrupts
 *   other task      every second interrupt also wakes a task of higher priority on the same core
 *   ... with units  and that task uses the vector unit and the FPU
 *
 * Before that, with interrupts masked: loops whose last instruction finds its unit switched off in one turn, for each turn, also
 * with two nested loops that end at the same instruction.
 *
 * Meanwhile core 0 reads the flash without a pause, so many interrupts come while core 1 waits with the cache off: whatever runs
 * then must be in internal RAM.
 *
 * Prints a table, then "hwloop: PASS" or "hwloop: FAIL", every 10 s. Built with -D FIX=0 it shows the fault.
 */
#include <stdio.h>
#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_flash.h"
#include "esp_private/cache_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if __has_include("sapp.h")
#include "sapp.h"
#endif

#define TURNS 1000
#define RUNS 20000

int loop_float(int turns);
int loop_float1(int turns);
int loop_float_branch(int turns);
int loop_vector(int turns, const int32_t *ones, int32_t *out);
int loop_vector_nop(int turns, const int32_t *ones, int32_t *out);
int loop_flw(int turns, const float *one);
void touch_units(void);

#define COLD(name) int cold_##name##_0(int, int, int, const void *), cold_##name##_1(int, int, int, const void *), cold_##name##_nested(int, int, int, const void *)
COLD(plain);
COLD(vector);
COLD(float);
COLD(flw);
static const struct {
    const char *name;
    int (*f)(int outer, int inner, int off_at, const void *data);
    bool nested;
} s_cold[] = {
#define ROWS(name) {#name " last, loop 0", cold_##name##_0, false}, {#name " last, loop 1", cold_##name##_1, false}, {#name " last, both loops", cold_##name##_nested, true}
    ROWS(plain), ROWS(vector), ROWS(float), ROWS(flw),
};

static TaskHandle_t s_other;
static volatile bool s_wake, s_units;
static volatile uint32_t s_ints, s_uncached, s_reads;

static bool IRAM_ATTR on_alarm(gptimer_handle_t t, const gptimer_alarm_event_data_t *e, void *arg)
{
    static uint32_t rnd = 1;
    rnd = rnd * 1664525u + 1013904223u;
    s_ints = s_ints + 1;
    gptimer_alarm_config_t next = {.alarm_count = e->count_value + 200 + (rnd >> 8) % 200};      /* 0.1 us each */
    gptimer_set_alarm_action(t, &next);
    BaseType_t yield = pdFALSE;
    if (!spi_flash_cache_enabled()) {
        s_uncached = s_uncached + 1;
    } else if (s_wake && s_ints % 2) {
        vTaskNotifyGiveFromISR(s_other, &yield);
    }
    return yield == pdTRUE;
}

static void other_task(void *arg)
{
    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_units) {
            touch_units();
        }
    }
}

static void flash_task(void *arg)
{
    static DRAM_ATTR uint8_t buf[256];
    while (1) {
        for (int i = 0; i < 100; i++) {
            ESP_ERROR_CHECK(esp_flash_read(NULL, buf, 0x8000, sizeof(buf)));
            s_reads = s_reads + 1;
        }
        vTaskDelay(1);
    }
}

static int run(int kind)
{
    static const int32_t ones[4] __attribute__((aligned(16))) = {1, 1, 1, 1};
    static const float one = 1;
    static int32_t out[4] __attribute__((aligned(16)));
    switch (kind) {
    case 0: return loop_float_branch(TURNS);
    case 1: return loop_float(TURNS);
    case 2: return loop_float1(TURNS);
    case 5: return loop_flw(TURNS, &one);
    case 3: return loop_vector_nop(TURNS, ones, out);
    default: return loop_vector(TURNS, ones, out);
    }
}

/* The unit is off at the loop's last instruction, in each turn in turn, with every small number of turns. */
static int cold(void)
{
    static const float data[4] __attribute__((aligned(16))) = {1, 1, 1, 1};
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    int wrong_all = 0;
    for (size_t i = 0; i < sizeof(s_cold) / sizeof(s_cold[0]); i++) {
        int runs = 0, wrong = 0;
        char first[80] = "";
        for (int outer = 1; outer <= (s_cold[i].nested ? 5 : 1); outer++) {
            for (int inner = 1; inner <= 6; inner++) {
                for (int off_at = 0; off_at <= outer * inner; off_at++) {
                    int want = s_cold[i].nested ? outer << 16 | outer * inner : inner;
                    portENTER_CRITICAL(&mux);
                    int got = s_cold[i].f(outer, inner, off_at, data);
                    portEXIT_CRITICAL(&mux);
                    runs++;
                    if (got != want && !wrong++) {
                        snprintf(first, sizeof(first), " (%d x %d, off in turn %d: %d and %d turns)", outer, inner, off_at, got >> 16, got & 0xffff);
                    }
                }
            }
        }
        printf("hwloop: %-22s %-20s runs %d, wrong %d%s\n", "unit off in one turn", s_cold[i].name, runs, wrong, first);
        wrong_all += wrong;
    }
    return wrong_all;
}

static void test_task(void *arg)
{
    static const char *const kinds[] = {"float, branch", "float last, loop 0", "float last, loop 1", "vector, plain last", "vector last, loop 0", "flw last, loop 0"};
    static const char *const loads[] = {"interrupts", "other task", "other task with units"};
    gptimer_handle_t t;
    gptimer_config_t c = {.clk_src = GPTIMER_CLK_SRC_DEFAULT, .direction = GPTIMER_COUNT_UP, .resolution_hz = 10000000};
    ESP_ERROR_CHECK(gptimer_new_timer(&c, &t));                 /* here: its interrupt belongs on this core */
    gptimer_event_callbacks_t cb = {.on_alarm = on_alarm};
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(t, &cb, NULL));
    ESP_ERROR_CHECK(gptimer_enable(t));
    while (1) {
        int wrong_all = cold();
        for (int load = 0; load < 3; load++) {
            s_wake = load > 0;
            s_units = load > 1;
            for (int k = 0; k < 6; k++) {
                gptimer_alarm_config_t first = {.alarm_count = 1000};
                gptimer_set_raw_count(t, 0);
                gptimer_set_alarm_action(t, &first);
                uint32_t n0 = s_ints;
                int wrong = 0;
                ESP_ERROR_CHECK(gptimer_start(t));
                for (int i = 0; i < RUNS; i++) {
                    wrong += run(k) != TURNS;
                    if (i % 500 == 499) {
                        vTaskDelay(1);
                    }
                }
                ESP_ERROR_CHECK(gptimer_stop(t));
                printf("hwloop: %-22s %-20s runs %d, interrupts %lu, wrong %d\n", loads[load], kinds[k], RUNS, (unsigned long)(s_ints - n0), wrong);
                wrong_all += wrong;
            }
        }
        printf("hwloop: %lu flash reads, %lu interrupts with the cache off\n", (unsigned long)s_reads, (unsigned long)s_uncached);
        printf("hwloop: %s\n", wrong_all ? "FAIL" : "PASS");
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}

void app_main(void)
{
#if __has_include("sapp.h")
    static const sapp_info_t info = {.name = "Hardware loop test", .id = "hwloop"};
    sapp_init(&info);
#endif
    xTaskCreatePinnedToCore(other_task, "other", 4096, NULL, 20, &s_other, 1);
    xTaskCreatePinnedToCore(flash_task, "flash", 4096, NULL, 2, NULL, 0);
    xTaskCreatePinnedToCore(test_task, "test", 8192, NULL, 5, NULL, 1);
}
