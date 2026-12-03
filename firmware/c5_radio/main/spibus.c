/* The modules' shared SPI bus (spibus.h). */
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "spibus.h"

#ifdef CONFIG_C5R_SPI_SCK_GPIO     /* only with a module that uses the bus */

static const char *TAG = "c5r_spi";
static bool s_up;

esp_err_t c5r_spibus_init(void)
{
    if (s_up) {
        return ESP_OK;
    }
    const spi_bus_config_t bus = {
        .sclk_io_num = CONFIG_C5R_SPI_SCK_GPIO,
        .mosi_io_num = CONFIG_C5R_SPI_MOSI_GPIO,
        .miso_io_num = CONFIG_C5R_SPI_MISO_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 128,
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED);
    if (err == ESP_ERR_INVALID_STATE) {
        err = ESP_OK;           /* someone else started it, and looks after its own devices */
    } else if (err == ESP_OK && CONFIG_C5R_SPI_SD_CS_GPIO >= 0) {
        /* the SD card shares the bus: keep it deselected before any module transfer */
        gpio_reset_pin(CONFIG_C5R_SPI_SD_CS_GPIO);
        gpio_set_direction(CONFIG_C5R_SPI_SD_CS_GPIO, GPIO_MODE_OUTPUT);
        gpio_set_level(CONFIG_C5R_SPI_SD_CS_GPIO, 1);
    }
    if (err == ESP_OK) {
        s_up = true;
        ESP_LOGI(TAG, "SPI2: SCK %d, MOSI %d, MISO %d, SD card CS %d", CONFIG_C5R_SPI_SCK_GPIO,
                 CONFIG_C5R_SPI_MOSI_GPIO, CONFIG_C5R_SPI_MISO_GPIO, CONFIG_C5R_SPI_SD_CS_GPIO);
    } else {
        ESP_LOGE(TAG, "SPI2: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t c5r_spibus_add(int clock_hz, spi_device_handle_t *out)
{
    esp_err_t err = c5r_spibus_init();
    if (err != ESP_OK) {
        return err;
    }
    const spi_device_interface_config_t dev = {
        .clock_speed_hz = clock_hz,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 1,
    };
    return spi_bus_add_device(SPI2_HOST, &dev, out);
}

#endif
