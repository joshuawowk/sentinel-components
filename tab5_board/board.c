#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/lp_clkrst_struct.h"
#include "board.h"
#include "driver/gpio.h"
#include "board_priv.h"

static const char *TAG = "board";

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_e1, s_e2, s_ina, s_rtc;
static SemaphoreHandle_t s_lock;
static uint8_t s_e1_out, s_e2_out;
static uint16_t s_ina_id;

i2c_master_bus_handle_t board_i2c(void)
{
    return s_bus;
}

esp_err_t board_i2c_add(uint8_t addr, uint32_t hz, i2c_master_dev_handle_t *out)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = hz,
    };
    return i2c_master_bus_add_device(s_bus, &cfg, out);
}

static esp_err_t wr8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(dev, b, 2, 100);
}

static esp_err_t rd(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t n)
{
    return i2c_master_transmit_receive(dev, &reg, 1, out, n, 100);
}

/* ------------------------------------------------------------ expanders */

/*
 * Two PI4IOE5V6408. Register sequence follows M5Stack's BSP; the output values
 * differ where the BSP wastes power: speaker amp and USB-A 5 V start off.
 *
 *   E1 (0x43)  P0 RF_PTH (0 = internal antenna)  P1 SPK_EN   P2 EXT5V_EN  P3 n/c
 *              P4 LCD_RST (active low)           P5 TP_RST   P6 CAM_RST   P7 HP_DET (in)
 *   E2 (0x44)  P0 WLAN_PWR_EN   P3 USB5V_EN   P4 PWROFF pulse   P5 nCHG_QC_EN
 *              P6 CHG_STAT, charging (in)     P7 CHG_EN
 */
#define E1_RF_PTH   0x01
#define E1_SPK_EN   0x02
#define E1_EXT5V    0x04
#define E1_LCD_RST  0x10
#define E1_TP_RST   0x20
#define E1_CAM_RST  0x40
#define E2_WLAN_PWR 0x01
#define E2_USB5V    0x08
#define E2_PWROFF   0x10
#define E2_NCHG_QC  0x20
#define E2_CHG_STAT 0x40
#define E2_CHG_EN   0x80

#define PI4_RESET   0x01
#define PI4_DIR     0x03
#define PI4_OUT     0x05
#define PI4_HIZ     0x07
#define PI4_IN_DEF  0x09
#define PI4_PULL_EN 0x0B
#define PI4_PULL_UP 0x0D
#define PI4_IN      0x0F
#define PI4_INT_MSK 0x11

static esp_err_t expanders_init(void)
{
    uint8_t dummy;
    s_e1_out = E1_EXT5V | E1_LCD_RST | E1_TP_RST | E1_CAM_RST;
    ESP_RETURN_ON_ERROR(wr8(s_e1, PI4_RESET, 0xFF), TAG, "E1 reset");
    rd(s_e1, PI4_RESET, &dummy, 1);
    ESP_RETURN_ON_ERROR(wr8(s_e1, PI4_DIR, 0x7F), TAG, "E1");
    ESP_RETURN_ON_ERROR(wr8(s_e1, PI4_HIZ, 0x00), TAG, "E1");
    ESP_RETURN_ON_ERROR(wr8(s_e1, PI4_PULL_UP, 0x7F), TAG, "E1");
    ESP_RETURN_ON_ERROR(wr8(s_e1, PI4_PULL_EN, 0x7F), TAG, "E1");
    ESP_RETURN_ON_ERROR(wr8(s_e1, PI4_OUT, s_e1_out), TAG, "E1");

    s_e2_out = E2_WLAN_PWR | E2_CHG_EN;     /* nCHG_QC_EN low = quick charge allowed */
    ESP_RETURN_ON_ERROR(wr8(s_e2, PI4_RESET, 0xFF), TAG, "E2 reset");
    rd(s_e2, PI4_RESET, &dummy, 1);
    ESP_RETURN_ON_ERROR(wr8(s_e2, PI4_DIR, 0xB9), TAG, "E2");
    ESP_RETURN_ON_ERROR(wr8(s_e2, PI4_HIZ, 0x06), TAG, "E2");
    ESP_RETURN_ON_ERROR(wr8(s_e2, PI4_PULL_UP, 0xB9), TAG, "E2");
    ESP_RETURN_ON_ERROR(wr8(s_e2, PI4_PULL_EN, 0xF9), TAG, "E2");
    ESP_RETURN_ON_ERROR(wr8(s_e2, PI4_IN_DEF, 0x40), TAG, "E2");
    ESP_RETURN_ON_ERROR(wr8(s_e2, PI4_INT_MSK, 0xBF), TAG, "E2");
    ESP_RETURN_ON_ERROR(wr8(s_e2, PI4_OUT, s_e2_out), TAG, "E2");
    return ESP_OK;
}

static esp_err_t e1_set(uint8_t mask, bool on)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_e1_out = on ? (s_e1_out | mask) : (s_e1_out & ~mask);
    esp_err_t err = wr8(s_e1, PI4_OUT, s_e1_out);
    xSemaphoreGive(s_lock);
    return err;
}

static esp_err_t e2_set(uint8_t mask, bool on)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_e2_out = on ? (s_e2_out | mask) : (s_e2_out & ~mask);
    esp_err_t err = wr8(s_e2, PI4_OUT, s_e2_out);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t board_set_speaker_amp(bool on) { return e1_set(E1_SPK_EN, on); }
esp_err_t board_set_ext_5v(bool on) { return e1_set(E1_EXT5V, on); }
esp_err_t board_set_ext_antenna(bool on) { return e1_set(E1_RF_PTH, on); }
esp_err_t board_set_usb_a_5v(bool on) { return e2_set(E2_USB5V, on); }
esp_err_t board_set_wifi_power(bool on) { return e2_set(E2_WLAN_PWR, on); }
esp_err_t board_set_charging(bool on) { return e2_set(E2_CHG_EN, on); }

esp_err_t board_camera_reset(void)
{
    esp_err_t err = e1_set(E1_CAM_RST, false);
    vTaskDelay(pdMS_TO_TICKS(10));
    err |= e1_set(E1_CAM_RST, true);
    vTaskDelay(pdMS_TO_TICKS(20));
    return err;
}

int board_hp_detect_raw(void)
{
    uint8_t in = 0;
    if (!s_e1 || rd(s_e1, PI4_IN, &in, 1) != ESP_OK) {
        return -1;
    }
    return (in & 0x80) ? 1 : 0;
}

bool board_charging(void)
{
    uint8_t in = 0;
    return s_e2 && rd(s_e2, PI4_IN, &in, 1) == ESP_OK && (in & E2_CHG_STAT);
}

void board_power_off(void)
{
    /* The power latch wants a pulse train. With a battery fitted this turns the Tab5 off even with
     * USB-C plugged in (seen 2026-12-05); it returns only if the board stays up. */
    for (int i = 0; i < 3; i++) {
        e2_set(E2_PWROFF, true);
        vTaskDelay(pdMS_TO_TICKS(100));
        e2_set(E2_PWROFF, false);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void board_restart(void)
{
    /* A USB host on the high-speed controller (the USB-A port: main/usbstick.c) runs DMA
     * that a software reset does not stop; it could write into the next image as it boots.
     * Stop the controller first (register writes only, like the KVM's panic path). */
    if (HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en) {
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 1;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20_phy = 1;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20_phy = 0;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 0;
        HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en = 0;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.usb_otg20_phyref_clk_en = 0;
    }
    board_kbd_release();
    board_backlight(0);
    vTaskDelay(pdMS_TO_TICKS(30));
    esp_rom_software_reset_system();
    while (1) {
    }
}

/* Pulse the LCD and touch resets together; both ICs need it after a warm restart. */
void board_reset_panel(void)
{
    e1_set(E1_LCD_RST | E1_TP_RST, false);
    vTaskDelay(pdMS_TO_TICKS(100));
    e1_set(E1_LCD_RST | E1_TP_RST, true);
    vTaskDelay(pdMS_TO_TICKS(100));
}

/* -------------------------------------------------------------- battery */

/* INA226 at 0x41 (0x40 is taken by the mic ADC), 5 mOhm shunt. */
static void ina_init(void)
{
    if (board_i2c_add(0x41, 400000, &s_ina) != ESP_OK) {
        s_ina = NULL;
        return;
    }
    /* Die ID register 0xFF reads 0x2260 on a genuine INA226. A different value is logged
     * but not fatal: the gauge may be a compatible part that still reads correctly. */
    uint8_t id[2];
    if (rd(s_ina, 0xFF, id, 2) == ESP_OK) {
        s_ina_id = (uint16_t)((id[0] << 8) | id[1]);
        ESP_LOGI(TAG, "INA226 die ID 0x%04x%s", s_ina_id, s_ina_id == 0x2260 ? "" : " (expected 0x2260)");
    } else {
        ESP_LOGW(TAG, "INA226 die ID unreadable");
    }
    uint8_t cfg[3] = {0x00, 0x45, 0x27};    /* avg 16, 1.1 ms conversions, continuous */
    uint8_t cal[3] = {0x05, 0x10, 0x00};    /* current LSB 250 uA with the 5 mOhm shunt */
    if (i2c_master_transmit(s_ina, cfg, 3, 100) != ESP_OK || i2c_master_transmit(s_ina, cal, 3, 100) != ESP_OK) {
        i2c_master_bus_rm_device(s_ina);
        s_ina = NULL;
    }
}

uint16_t board_battery_die_id(void)
{
    return s_ina_id;
}

bool board_battery_read(int *millivolts, int *milliamps)
{
    uint8_t v[2], c[2];
    if (!s_ina || rd(s_ina, 0x02, v, 2) != ESP_OK || rd(s_ina, 0x04, c, 2) != ESP_OK) {
        return false;
    }
    if (millivolts) {
        *millivolts = (int)(((v[0] << 8) | v[1]) * 5 / 4);            /* 1.25 mV per LSB */
    }
    if (milliamps) {
        *milliamps = (int)((int16_t)((c[0] << 8) | c[1])) / 4;        /* 250 uA per LSB */
    }
    return true;
}

/* ------------------------------------------------------------------ RTC */

/* RX8130CE at 0x32: BCD sec/min/hour/weekday/day/month/year from register 0x10. */
static uint8_t bcd2bin(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }
static uint8_t bin2bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400);
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

bool board_rtc_get(int64_t *unix_time)
{
    uint8_t r[7], flag = 0;
    if (!s_rtc || rd(s_rtc, 0x10, r, 7) != ESP_OK || rd(s_rtc, 0x1D, &flag, 1) != ESP_OK) {
        return false;
    }
    if (flag & 0x02) {
        return false;           /* VLF: the oscillator stopped, time is not valid */
    }
    int year = 2000 + bcd2bin(r[6]), mon = bcd2bin(r[5] & 0x1F), day = bcd2bin(r[4] & 0x3F);
    if (mon < 1 || mon > 12 || day < 1 || day > 31) {
        return false;
    }
    *unix_time = days_from_civil(year, mon, day) * 86400 + bcd2bin(r[2] & 0x3F) * 3600 + bcd2bin(r[1] & 0x7F) * 60 +
                 bcd2bin(r[0] & 0x7F);
    return true;
}

bool board_rtc_set(int64_t unix_time)
{
    if (!s_rtc) {
        return false;
    }
    time_t t = (time_t)unix_time;
    struct tm tm;
    gmtime_r(&t, &tm);
    uint8_t b[8] = {0x10,
                    bin2bcd((uint8_t)tm.tm_sec),
                    bin2bcd((uint8_t)tm.tm_min),
                    bin2bcd((uint8_t)tm.tm_hour),
                    (uint8_t)(1 << tm.tm_wday),
                    bin2bcd((uint8_t)tm.tm_mday),
                    bin2bcd((uint8_t)(tm.tm_mon + 1)),
                    bin2bcd((uint8_t)(tm.tm_year % 100))};
    if (i2c_master_transmit(s_rtc, b, 8, 100) != ESP_OK) {
        return false;
    }
    uint8_t flag = 0;
    if (rd(s_rtc, 0x1D, &flag, 1) == ESP_OK && (flag & 0x02)) {
        wr8(s_rtc, 0x1D, (uint8_t)(flag & ~0x02));      /* clear VLF now that time is set */
    }
    return true;
}

/* ----------------------------------------------------------------- init */

/*
 * An app that was reset in the middle of an I2C transfer can leave a device holding
 * SDA low, and the IO expanders - and with them the display rails - then never answer.
 * Clock SCL until the device lets go (at most 9 bits), then send a STOP.
 */
static void i2c_bus_recover(int sda, int scl)
{
    gpio_config_t io = {.pin_bit_mask = (1ULL << sda) | (1ULL << scl), .mode = GPIO_MODE_INPUT_OUTPUT_OD,
                        .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&io);
    gpio_set_level(sda, 1);
    gpio_set_level(scl, 1);
    esp_rom_delay_us(10);
    if (gpio_get_level(sda)) {
        return;                 /* the bus is free */
    }
    ESP_LOGW(TAG, "I2C SDA held low; clocking the bus free");
    for (int i = 0; i < 9 && !gpio_get_level(sda); i++) {
        gpio_set_level(scl, 0);
        esp_rom_delay_us(5);
        gpio_set_level(scl, 1);
        esp_rom_delay_us(5);
    }
    gpio_set_level(sda, 0);     /* STOP: SDA rises while SCL is high */
    esp_rom_delay_us(5);
    gpio_set_level(sda, 1);
    esp_rom_delay_us(5);
}

esp_err_t board_init(void)
{
    /* Done only when every step worked: a call after a partial failure carries on from the
     * step that failed instead of reporting success with the rails never set up. */
    static bool s_inited;
    if (s_inited) {
        return ESP_OK;
    }
    if (!s_bus) {
        i2c_bus_recover(31, 32);
        if (!s_lock) {
            s_lock = xSemaphoreCreateMutex();
        }
        i2c_master_bus_config_t bus_cfg = {
            .i2c_port = 0,
            .sda_io_num = 31,
            .scl_io_num = 32,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_bus), TAG, "i2c bus");
        board_kbd_claim_bus();  /* controller 1 is the keyboard's, before any app bus (keyboard.c) */
    }
    if (!s_e1) {
        ESP_RETURN_ON_ERROR(board_i2c_add(0x43, 400000, &s_e1), TAG, "E1");
    }
    if (!s_e2) {
        ESP_RETURN_ON_ERROR(board_i2c_add(0x44, 400000, &s_e2), TAG, "E2");
    }
    ESP_RETURN_ON_ERROR(expanders_init(), TAG, "expanders");
    ina_init();
    if (board_i2c_add(0x32, 400000, &s_rtc) != ESP_OK) {
        s_rtc = NULL;
    } else {
        /* Control 0 bit 6 (STOP) freezes the clock; nothing here sets it, but firmware run
         * before this app may have. */
        uint8_t c0 = 0;
        if (rd(s_rtc, 0x1E, &c0, 1) == ESP_OK && (c0 & 0x40)) {
            wr8(s_rtc, 0x1E, (uint8_t)(c0 & ~0x40));
        }
    }
    s_inited = true;
    return ESP_OK;
}
