/* The Tab5's BMI270 through Bosch's Sensor API: see tab5_imu.h. */
#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "driver/i2c_master.h"
#include "board.h"
#include "bmi270.h"
#include "tab5_imu.h"

static const char *TAG = "imu";

#define IMU_BURST 64            /* bytes per I2C write of the configuration file */

static i2c_master_dev_handle_t s_dev;
static struct bmi2_dev s_bmi;
static SemaphoreHandle_t s_lock;
static bool s_ready;
static uint8_t s_wbuf[IMU_BURST + 1];

static BMI2_INTF_RETURN_TYPE bus_read(uint8_t reg, uint8_t *data, uint32_t len, void *ctx)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, data, len, 100) == ESP_OK ? BMI2_INTF_RET_SUCCESS : -1;
}

static BMI2_INTF_RETURN_TYPE bus_write(uint8_t reg, const uint8_t *data, uint32_t len, void *ctx)
{
    if (len > IMU_BURST) {
        return -1;
    }
    s_wbuf[0] = reg;
    memcpy(s_wbuf + 1, data, len);
    return i2c_master_transmit(s_dev, s_wbuf, len + 1, 100) == ESP_OK ? BMI2_INTF_RET_SUCCESS : -1;
}

static void delay_us(uint32_t us, void *ctx)
{
    if (us >= 2000) {
        vTaskDelay(pdMS_TO_TICKS((us + 999) / 1000));
    } else {
        esp_rom_delay_us(us);
    }
}

static esp_err_t start_sensors(void)
{
    struct bmi2_sens_config cfg[2] = {{.type = BMI2_ACCEL}, {.type = BMI2_GYRO}};
    if (bmi2_get_sensor_config(cfg, 2, &s_bmi) != BMI2_OK) {
        return ESP_FAIL;
    }
    cfg[0].cfg.acc.odr = BMI2_ACC_ODR_100HZ;
    cfg[0].cfg.acc.range = BMI2_ACC_RANGE_4G;
    cfg[0].cfg.acc.bwp = BMI2_ACC_NORMAL_AVG4;
    cfg[0].cfg.acc.filter_perf = BMI2_PERF_OPT_MODE;
    cfg[1].cfg.gyr.odr = BMI2_GYR_ODR_100HZ;
    cfg[1].cfg.gyr.range = BMI2_GYR_RANGE_1000;
    cfg[1].cfg.gyr.bwp = BMI2_GYR_NORMAL_MODE;
    cfg[1].cfg.gyr.noise_perf = BMI2_POWER_OPT_MODE;
    cfg[1].cfg.gyr.filter_perf = BMI2_PERF_OPT_MODE;
    if (bmi2_set_sensor_config(cfg, 2, &s_bmi) != BMI2_OK) {
        return ESP_FAIL;
    }
    uint8_t list[2] = {BMI2_ACCEL, BMI2_GYRO};
    return bmi2_sensor_enable(list, 2, &s_bmi) == BMI2_OK ? ESP_OK : ESP_FAIL;
}

esp_err_t imu_init(void)
{
    ESP_RETURN_ON_FALSE(board_i2c(), ESP_ERR_INVALID_STATE, TAG, "board_init() first");
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "lock");
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (!s_dev) {
        i2c_device_config_t dc = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = BMI2_I2C_PRIM_ADDR,
            .scl_speed_hz = 400000,
        };
        err = i2c_master_bus_add_device(board_i2c(), &dc, &s_dev);
    }
    if (err == ESP_OK) {
        memset(&s_bmi, 0, sizeof(s_bmi));
        s_bmi.intf = BMI2_I2C_INTF;
        s_bmi.read = bus_read;
        s_bmi.write = bus_write;
        s_bmi.delay_us = delay_us;
        s_bmi.read_write_len = IMU_BURST;
        s_bmi.config_file_ptr = NULL;   /* the API's built-in configuration */
        int8_t r = bmi270_init(&s_bmi);
        if (r != BMI2_OK) {
            ESP_LOGE(TAG, "BMI270 init failed (%d)", r);
            err = r == BMI2_E_DEV_NOT_FOUND ? ESP_ERR_NOT_FOUND : ESP_FAIL;
        } else {
            err = start_sensors();
        }
    }
    s_ready = err == ESP_OK;
    xSemaphoreGive(s_lock);
    if (s_ready) {
        ESP_LOGI(TAG, "BMI270 at 0x%02x, 100 Hz", BMI2_I2C_PRIM_ADDR);
    }
    return err;
}

bool imu_ready(void)
{
    return s_ready;
}

bool imu_read(imu_sample_t *s)
{
    if (!s_ready || !s) {
        return false;
    }
    struct bmi2_sens_data d = {0};
    int16_t t = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = bmi2_get_sensor_data(&d, &s_bmi) == BMI2_OK;
    bool tok = ok && bmi2_get_temperature_data(&t, &s_bmi) == BMI2_OK;
    xSemaphoreGive(s_lock);
    if (!ok) {
        return false;
    }
    /* 16-bit readings: full scale is +/-4 g and +/-1000 deg/s. */
    s->ax = d.acc.x * 4.0f / 32768.0f;
    s->ay = d.acc.y * 4.0f / 32768.0f;
    s->az = d.acc.z * 4.0f / 32768.0f;
    s->gx = d.gyr.x * 1000.0f / 32768.0f;
    s->gy = d.gyr.y * 1000.0f / 32768.0f;
    s->gz = d.gyr.z * 1000.0f / 32768.0f;
    /* 0x8000 means no valid temperature yet */
    s->temp_c = tok && (uint16_t)t != 0x8000 ? t / 512.0f + 23.0f : NAN;
    s->time_us = esp_timer_get_time();
    return true;
}

void imu_sleep(void)
{
    if (!s_ready) {
        return;
    }
    uint8_t list[2] = {BMI2_ACCEL, BMI2_GYRO};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bmi2_sensor_disable(list, 2, &s_bmi);
    s_ready = false;
    xSemaphoreGive(s_lock);
}
