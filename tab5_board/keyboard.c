/*
 * M5Stack Tab5 Keyboard (SKU A164): an STM32F030 behind its own I2C bus on the
 * Tab5's internal expansion port J9 (SDA GPIO0, SCL GPIO1; INT on GPIO50 is not
 * used), powered from the EXT 5 V rail. Register map from the keyboard's firmware
 * (M5Tab5-Keyboard-Internal-FW, user_i2c_reg.h) and M5Stack's driver:
 *
 *   0x00 INT_CFG  0x01 INT_STATUS  0x02 EVENT_NUM (write 0: clear FIFO)  0x03 RGB brightness
 *   0x10 MODE (0 normal, 1 HID, 2 char)  0x11 RGB mode
 *   0x30 HID event: modifier, keycode (keycode 0 = released, FF FF = FIFO empty)
 *   0xFE firmware version  0xFF I2C address (writing it moves the keyboard - never write)
 *
 * The mode lives in the keyboard's RAM and starts as 0 when it is powered; writing
 * the mode it already has does not clear its FIFO. Like the M5MonsterC5 Tab5 app,
 * the launcher puts it in HID mode, polls it (no interrupt pin), and probes again
 * every half second while it is absent, so attaching it later just works.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "board.h"

static const char *TAG = "keyboard";

#define KB_ADDR      0x6D
#define KB_SDA       0
#define KB_SCL       1
#define KB_HZ        100000

#define REG_INT_CFG  0x00
#define REG_SYS      0x00       /* INT_CFG, INT_STATUS, EVENT_NUM, brightness */
#define REG_EVENTS   0x02
#define REG_MODE     0x10
#define REG_HID      0x30
#define REG_VERSION  0xFE
#define REG_ADDRESS  0xFF

#define MODE_NORMAL  0
#define MODE_HID     1

#define HISTORY 16

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static SemaphoreHandle_t s_lock;        /* the bus: poll task and console */
static QueueHandle_t s_queue;
static TaskHandle_t s_task;
static volatile bool s_present, s_stop, s_parked;
static uint8_t s_version;
static uint8_t s_mode_found;            /* the keyboard's mode when it was found: 0 = as powered up */
static uint32_t s_connects, s_events;
static struct {
    board_kbd_event_t ev;
    int64_t us;
} s_hist[HISTORY];
static unsigned s_nhist;

static esp_err_t rd(uint8_t reg, uint8_t *out, size_t n)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, out, n, 30);
}

static esp_err_t wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_dev, b, 2, 30);
}

/* Is a keyboard there, and does it take HID mode? */
static bool connect(void)
{
    uint8_t version = 0, addr = 0, mode = 0xFF;
    if (i2c_master_probe(s_bus, KB_ADDR, 30) != ESP_OK || rd(REG_VERSION, &version, 1) != ESP_OK ||
        rd(REG_ADDRESS, &addr, 1) != ESP_OK || addr != KB_ADDR) {
        return false;
    }
    s_mode_found = 0xFF;
    rd(REG_MODE, &s_mode_found, 1);
    if (wr(REG_INT_CFG, 0) != ESP_OK ||             /* polled: no interrupt pin needed */
        wr(REG_MODE, MODE_HID) != ESP_OK || rd(REG_MODE, &mode, 1) != ESP_OK || mode != MODE_HID ||
        wr(REG_EVENTS, 0) != ESP_OK) {               /* drop anything queued before now */
        return false;
    }
    s_version = version;
    return true;
}

static void kb_task(void *arg)
{
    (void)arg;
    int failures = 0;
    unsigned polls = 0;
    while (1) {
        if (s_stop) {
            s_parked = true;
            vTaskDelay(portMAX_DELAY);
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (!s_present) {
            if (connect()) {
                s_present = true;
                s_connects++;
                failures = 0;
                xQueueReset(s_queue);
                ESP_LOGI(TAG, "connected (firmware 0x%02X, found in mode %u)", s_version, s_mode_found);
            }
            xSemaphoreGive(s_lock);
            vTaskDelay(pdMS_TO_TICKS(s_present ? 15 : 500));
            continue;
        }
        uint8_t sys[4];
        bool ok = rd(REG_SYS, sys, sizeof(sys)) == ESP_OK;
        if (ok && ++polls % 32 == 0) {
            /* A keyboard that was unplugged and replugged, or reset, still answers
             * but is back in normal mode. */
            uint8_t mode = 0;
            ok = rd(REG_MODE, &mode, 1) == ESP_OK && mode == MODE_HID;
        }
        for (unsigned i = 0; ok && i < sys[2] && i < 16; i++) {
            uint8_t hid[2];
            if (rd(REG_HID, hid, 2) != ESP_OK) {
                ok = false;
                break;
            }
            if (hid[0] == 0xFF && hid[1] == 0xFF) {
                break;                              /* FIFO empty */
            }
            board_kbd_event_t ev = {.modifier = hid[0], .keycode = hid[1]};
            xQueueSend(s_queue, &ev, 0);
            s_hist[s_nhist % HISTORY].ev = ev;
            s_hist[s_nhist % HISTORY].us = esp_timer_get_time();
            s_nhist++;
            s_events++;
        }
        failures = ok ? 0 : failures + 1;
        if (failures >= 3) {
            s_present = false;
            ESP_LOGI(TAG, "disconnected");
        }
        xSemaphoreGive(s_lock);
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

/*
 * I2C controller 1 belongs to the keyboard connector (GPIO0/1). board_init() claims it first
 * thing, so an app that opens another bus with i2c_port = -1 (auto) cannot take controller 1 and
 * leave the keyboard dead with nothing in the log (a draft app did, 2026-12-03). The P4 has two
 * HP I2C controllers and tab5_board holds both: an app needing Port.A I2C bit-bangs it.
 */
esp_err_t board_kbd_claim_bus(void)
{
    if (s_dev) {
        return ESP_OK;
    }
    i2c_master_bus_config_t cfg = {
        .i2c_port = 1,
        .sda_io_num = KB_SDA,
        .scl_io_num = KB_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = s_bus ? ESP_OK : i2c_new_master_bus(&cfg, &s_bus);
    if (err != ESP_OK) {
        s_bus = NULL;
        ESP_LOGE(TAG, "keyboard bus (I2C1, GPIO%d/%d): %s. Another bus already holds controller 1, "
                 "so the Tab5 Keyboard will not work", KB_SDA, KB_SCL, esp_err_to_name(err));
        return err;
    }
    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = KB_ADDR,
        .scl_speed_hz = KB_HZ,
    };
    err = i2c_master_bus_add_device(s_bus, &dev, &s_dev);
    if (err != ESP_OK) {
        s_dev = NULL;
        ESP_LOGE(TAG, "keyboard device: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t board_kbd_start(void)
{
    if (s_task) {
        return ESP_OK;
    }
    esp_err_t err = board_kbd_claim_bus();
    if (err == ESP_OK) {
        if (!s_lock) {
            s_lock = xSemaphoreCreateMutex();
        }
        if (!s_queue) {
            s_queue = xQueueCreate(32, sizeof(board_kbd_event_t));
        }
        if (!s_lock || !s_queue || xTaskCreate(kb_task, "keyboard", 3072, NULL, 3, &s_task) != pdPASS) {
            s_task = NULL;
            err = ESP_ERR_NO_MEM;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "start: %s", esp_err_to_name(err));
    }
    return err;
}

bool board_kbd_present(void) { return s_present; }
uint8_t board_kbd_mode_found(void) { return s_mode_found; }

int board_kbd_regs(uint8_t sys[4], uint8_t mode[2], uint8_t hid[2])
{
    if (!s_bus || !s_present) {
        return -1;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int err = rd(REG_SYS, sys, 4) != ESP_OK || rd(REG_MODE, mode, 2) != ESP_OK;
    /* Reading 0x30 takes an event off the keyboard's queue: only when it is empty. */
    hid[0] = hid[1] = 0;
    if (!err && sys[2] == 0) {
        err = rd(REG_HID, hid, 2) != ESP_OK;
    }
    xSemaphoreGive(s_lock);
    return err ? -1 : 0;
}
uint8_t board_kbd_version(void) { return s_version; }
uint32_t board_kbd_connects(void) { return s_connects; }
uint32_t board_kbd_events(void) { return s_events; }

bool board_kbd_get(board_kbd_event_t *ev)
{
    return s_queue && xQueueReceive(s_queue, ev, 0) == pdTRUE;
}

void board_kbd_inject(const board_kbd_event_t *ev)
{
    /* A press and its release, queued as if read from the keyboard. */
    board_kbd_event_t up = {.modifier = ev->modifier, .keycode = 0};
    if (s_queue && xQueueSend(s_queue, ev, pdMS_TO_TICKS(200)) == pdTRUE) {
        xQueueSend(s_queue, &up, pdMS_TO_TICKS(200));
    }
}

int board_kbd_history(board_kbd_event_t *out, uint32_t *age_ms, int max)
{
    int n = 0;
    int64_t now = esp_timer_get_time();
    for (unsigned i = s_nhist; i > 0 && n < max && s_nhist - i < HISTORY; i--, n++) {
        out[n] = s_hist[(i - 1) % HISTORY].ev;
        age_ms[n] = (uint32_t)((now - s_hist[(i - 1) % HISTORY].us) / 1000);
    }
    return n;
}

int board_kbd_scan(uint8_t *found, int max)
{
    if (!s_bus || !s_lock) {
        return -1;
    }
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int a = 0x08; a < 0x78 && n < max; a++) {
        if (i2c_master_probe(s_bus, (uint16_t)a, 20) == ESP_OK) {
            found[n++] = (uint8_t)a;
        }
    }
    xSemaphoreGive(s_lock);
    return n;
}

/*
 * Hand the keyboard back before restarting into an app: no transaction cut in
 * half, back in normal mode with its FIFO empty - as it is when powered up - so an
 * app that drives it (the M5MonsterC5 app sets HID or char mode) starts clean
 * instead of inheriting keys pressed in the launcher. The EXT 5 V rail stays on,
 * as every Tab5 BSP leaves it.
 */
void board_kbd_release(void)
{
    if (!s_bus) {
        return;
    }
    bool held = true;
    if (s_task) {
        s_stop = true;
        for (int i = 0; i < 20 && !s_parked; i++) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        held = xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE;
        if (held && s_present) {
            wr(REG_MODE, MODE_NORMAL);              /* a mode change clears the FIFO */
            wr(REG_EVENTS, 0);
            wr(REG_INT_CFG, 0);
        }
    }
    if (held) {
        if (s_dev) {
            i2c_master_bus_rm_device(s_dev);
            s_dev = NULL;
        }
        i2c_del_master_bus(s_bus);
        s_bus = NULL;
        gpio_reset_pin(KB_SDA);
        gpio_reset_pin(KB_SCL);
    }
}
