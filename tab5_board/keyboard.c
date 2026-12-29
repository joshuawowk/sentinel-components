/*
 * M5Stack Tab5 Keyboard (SKU A164): an STM32F030 behind its own I2C bus on the
 * Tab5's internal expansion port J9 (SDA GPIO0, SCL GPIO1; INT on GPIO50 is not
 * used), powered from the EXT 5 V rail. Register map from the keyboard's firmware
 * (M5Tab5-Keyboard-Internal-FW, user_i2c_reg.h) and M5Stack's driver:
 *
 *   0x00 INT_CFG  0x01 INT_STATUS  0x02 EVENT_NUM (write 0: clear FIFO)  0x03 RGB brightness
 *   0x10 MODE (0 normal, 1 HID, 2 char)  0x11 RGB mode
 *   0x20 key event (mode 0): bit 7 pressed, bits 6-4 row, bits 3-0 column (FF = FIFO empty)
 *   0x30 HID event: modifier, keycode (keycode 0 = released, FF FF = FIFO empty)
 *   0xFE firmware version  0xFF I2C address (writing it moves the keyboard - never write)
 *
 * The mode lives in the keyboard's RAM and starts as 0 when it is powered; writing
 * the mode it already has does not clear its FIFO. Like the M5MonsterC5 Tab5 app,
 * the launcher puts it in HID mode, polls it (no interrupt pin), and probes again
 * while it is absent (every half second for the first 5 s, then every 2 s), so
 * attaching it later just works.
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
#define REG_KEY      0x20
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
static QueueHandle_t s_rawq;            /* board_kbd_key_t, while s_mode is MODE_NORMAL */
static volatile uint8_t s_mode = MODE_HID;  /* the mode the keyboard is kept in */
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

/*
 * The key under each matrix position, as the keyboard's own firmware maps it in HID mode with no
 * modifier held (M5Tab5-Keyboard-Internal-FW, user_keyboard_handle.c, commit bbfd579): HID usage
 * and the modifier that key sends with it ("!" is Shift + 1). sym has no HID usage. The table is
 * taken from that work, under its license:
 *
 *   MIT License. Copyright (c) 2026 M5Stack Technology CO LTD
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a copy of this software
 *   and associated documentation files (the "Software"), to deal in the Software without
 *   restriction, including without limitation the rights to use, copy, modify, merge, publish,
 *   distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
 *   Software is furnished to do so, subject to the following conditions:
 *
 *   The above copyright notice and this permission notice shall be included in all copies or
 *   substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
 *   BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 *   NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 *   DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#define KB_ROWS 5
#define KB_COLS 14
static const uint8_t s_key_usage[KB_ROWS][KB_COLS][2] = {
    {{0x29, 0}, {0x1E, 0}, {0x1F, 0}, {0x20, 0}, {0x21, 0}, {0x22, 0}, {0x23, 0}, {0x24, 0},
     {0x25, 0}, {0x26, 0}, {0x27, 0}, {0x2D, 0}, {0x2E, 0x02}, {0x4C, 0}},
    {{0x35, 0}, {0x1E, 0x02}, {0x1F, 0x02}, {0x20, 0x02}, {0x21, 0x02}, {0x22, 0x02}, {0x23, 0x02},
     {0x24, 0x02}, {0x25, 0x02}, {0x26, 0x02}, {0x27, 0x02}, {0x2F, 0}, {0x30, 0}, {0x31, 0}},
    {{0x2B, 0}, {0x14, 0}, {0x1A, 0}, {0x08, 0}, {0x15, 0}, {0x17, 0}, {0x1C, 0}, {0x18, 0},
     {0x0C, 0}, {0x12, 0}, {0x13, 0}, {0x33, 0}, {0x34, 0}, {0x2A, 0}},
    {{0x00, 0}, {0xE1, 0}, {0x04, 0}, {0x16, 0}, {0x07, 0}, {0x09, 0}, {0x0A, 0}, {0x0B, 0},
     {0x0D, 0}, {0x0E, 0}, {0x0F, 0}, {0x52, 0}, {0x2D, 0x02}, {0x28, 0}},
    {{0xE0, 0}, {0xE2, 0}, {0x1D, 0}, {0x1B, 0}, {0x06, 0}, {0x19, 0}, {0x05, 0}, {0x11, 0},
     {0x10, 0}, {0x37, 0}, {0x50, 0}, {0x51, 0}, {0x4F, 0}, {0x2C, 0}},
};

static board_kbd_key_t key_from_raw(uint8_t raw)
{
    board_kbd_key_t k = {.row = (raw >> 4) & 7, .col = raw & 15, .pressed = (raw & 0x80) != 0};
    if (k.row < KB_ROWS && k.col < KB_COLS) {
        k.usage = s_key_usage[k.row][k.col][0];
        k.modifier = s_key_usage[k.row][k.col][1];
    }
    return k;
}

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
    /*
     * No i2c_master_probe() here. In ESP-IDF 6.1 a read that fails (no keyboard
     * answering) leaves the driver's contains_read flag set, and the next
     * address-only probe then makes the I2C interrupt copy the RX FIFO through a
     * NULL pointer: a Store access fault in i2c_isr_receive_handler. A register
     * read is just as good a test and goes through the normal transaction path,
     * which resets the read state first.
     */
    if (rd(REG_VERSION, &version, 1) != ESP_OK || rd(REG_ADDRESS, &addr, 1) != ESP_OK ||
        addr != KB_ADDR) {
        return false;
    }
    s_mode_found = 0xFF;
    rd(REG_MODE, &s_mode_found, 1);
    if (wr(REG_INT_CFG, 0) != ESP_OK ||             /* polled: no interrupt pin needed */
        wr(REG_MODE, s_mode) != ESP_OK || rd(REG_MODE, &mode, 1) != ESP_OK || mode != s_mode ||
        wr(REG_EVENTS, 0) != ESP_OK) {               /* drop anything queued before now */
        return false;
    }
    s_version = version;
    return true;
}

/*
 * connect() while no keyboard is attached: every try ends in a NACK, which ESP-IDF's I2C
 * driver logs as two or three error lines ("unexpected nack detected", "transaction
 * failed"). Those tries are expected, so their log is held back; other I2C errors still
 * show outside these few milliseconds.
 */
static bool connect_quietly(void)
{
    esp_log_level_t was = esp_log_level_get("i2c.master");
    esp_log_level_set("i2c.master", ESP_LOG_NONE);
    bool ok = connect();
    esp_log_level_set("i2c.master", was);
    return ok;
}

static void kb_task(void *arg)
{
    (void)arg;
    int failures = 0, misses = 0;
    unsigned polls = 0;
    while (1) {
        if (s_stop) {
            s_parked = true;
            vTaskDelay(portMAX_DELAY);
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (!s_present) {
            if (connect_quietly()) {
                s_present = true;
                s_connects++;
                failures = 0;
                misses = 0;
                xQueueReset(s_queue);
                xQueueReset(s_rawq);
                ESP_LOGI(TAG, "connected (firmware 0x%02X, found in mode %u)", s_version, s_mode_found);
            }
            xSemaphoreGive(s_lock);
            misses += !s_present && misses < 10;
            vTaskDelay(pdMS_TO_TICKS(s_present ? 15 : misses < 10 ? 500 : 2000));
            continue;
        }
        uint8_t sys[4];
        bool ok = rd(REG_SYS, sys, sizeof(sys)) == ESP_OK;
        bool mode_lost = false;
        if (ok && ++polls % 32 == 0) {
            /* A keyboard that was unplugged and replugged, or reset, still answers
             * but is back in normal mode: connect again at once (the next good poll would
             * reset the failure count, so counting failures never gets there). */
            uint8_t mode = 0;
            ok = rd(REG_MODE, &mode, 1) == ESP_OK;
            mode_lost = ok && mode != s_mode;
            ok = ok && !mode_lost;
        }
        for (unsigned i = 0; ok && s_mode == MODE_NORMAL && i < sys[2] && i < 16; i++) {
            uint8_t raw;
            if (rd(REG_KEY, &raw, 1) != ESP_OK) {
                ok = false;
                break;
            }
            if (raw == 0xFF) {
                break;                              /* FIFO empty */
            }
            board_kbd_key_t k = key_from_raw(raw);
            xQueueSend(s_rawq, &k, 0);
            s_events++;
        }
        for (unsigned i = 0; ok && s_mode == MODE_HID && i < sys[2] && i < 16; i++) {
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
        if (failures >= 3 || mode_lost) {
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
        if (!s_rawq) {
            s_rawq = xQueueCreate(32, sizeof(board_kbd_key_t));
        }
        if (!s_lock || !s_queue || !s_rawq || xTaskCreate(kb_task, "keyboard", 3072, NULL, 3, &s_task) != pdPASS) {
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

esp_err_t board_kbd_set_raw(bool on)
{
    uint8_t want = on ? MODE_NORMAL : MODE_HID;
    if (!s_lock || !s_queue || !s_rawq) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_OK;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (want != s_mode) {
        s_mode = want;
        if (s_present) {
            /* A mode change clears the keyboard's FIFO; nothing half-read crosses over. */
            uint8_t mode = 0xFF;
            if (wr(REG_MODE, want) != ESP_OK || rd(REG_MODE, &mode, 1) != ESP_OK || mode != want) {
                err = ESP_FAIL;             /* the poll task reconnects in the wanted mode */
            }
            wr(REG_EVENTS, 0);
        }
        xQueueReset(s_queue);
        xQueueReset(s_rawq);
    }
    xSemaphoreGive(s_lock);
    return err;
}

bool board_kbd_raw(void) { return s_mode == MODE_NORMAL; }

bool board_kbd_get_key(board_kbd_key_t *k)
{
    return s_rawq && xQueueReceive(s_rawq, k, 0) == pdTRUE;
}

void board_kbd_inject_key(const board_kbd_key_t *k)
{
    if (!s_rawq) {
        return;
    }
    board_kbd_key_t e = *k;
    if (!e.usage && !e.modifier) {
        /* No usage given: the key at that place, as if pressed. */
        e = key_from_raw((uint8_t)((k->pressed ? 0x80 : 0) | ((k->row & 7) << 4) | (k->col & 15)));
    }
    xQueueSend(s_rawq, &e, pdMS_TO_TICKS(200));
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
    if (s_dev) {
        /* A plain write first, so a read that failed just before cannot leave the
         * driver's read state set for the probes (see connect()). It only sets
         * the keyboard's register pointer. */
        uint8_t reg = REG_VERSION;
        i2c_master_transmit(s_dev, &reg, 1, 20);
    }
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
