/*
 * The SPI bus the C5's modules share (SPI2, also the C5's SD card): pins from the "Module SPI
 * bus" menu (Kconfig.mod_spibus). Each module adds its own device with a manually driven chip
 * select, because the CC1101 needs its MISO low before the first clock.
 */
#pragma once
#include "driver/spi_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start the bus once, holding the SD card's CS high when this firmware is the one to start it;
 * later calls return ESP_OK. */
esp_err_t c5r_spibus_init(void);
/* Add a device without a hardware chip select (mode 0). */
esp_err_t c5r_spibus_add(int clock_hz, spi_device_handle_t *out);

#ifdef __cplusplus
}
#endif
