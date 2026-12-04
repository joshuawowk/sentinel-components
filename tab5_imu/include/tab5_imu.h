/*
 * The Tab5's motion sensor: a Bosch BMI270 (accelerometer and gyroscope) on the system I2C bus
 * at 0x68, through Bosch's BMI270 Sensor API (BSD-3-Clause, vendored in bosch/, see
 * bosch/PROVENANCE.md). imu_init() loads the sensor's configuration (8 KB over I2C, about
 * 0.2 s) and starts both sensors at 100 Hz: accelerometer +/-4 g, gyroscope +/-1000 deg/s.
 *
 * Axes are the sensor's own; on the Tab5 lying flat, screen up, gravity reads about +1 g on one
 * axis (which one depends on the board's mounting). Apps comparing readings over time (tilt,
 * tamper, "has it moved") need not care.
 *
 * Needs board_init() first.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float ax, ay, az;       /* acceleration, g */
    float gx, gy, gz;       /* rotation rate, degrees per second */
    float temp_c;           /* the sensor's temperature (NAN if it could not be read) */
    int64_t time_us;        /* esp_timer time of the read */
} imu_sample_t;

esp_err_t imu_init(void);
bool imu_ready(void);
/* The latest sample; false if the sensor is not started or did not answer. */
bool imu_read(imu_sample_t *s);
/* Stop both sensors (lowest power) until imu_init() again. */
void imu_sleep(void);

#ifdef __cplusplus
}
#endif
