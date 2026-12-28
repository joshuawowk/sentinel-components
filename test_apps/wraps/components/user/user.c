#include "user.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "sdmmc_cmd.h"

void user_spi(void)
{
    const spi_bus_config_t bus = {.mosi_io_num = 18, .miso_io_num = 19, .sclk_io_num = 5, .quadwp_io_num = -1, .quadhd_io_num = -1};
    const spi_device_interface_config_t cfg = {.clock_speed_hz = 1000000, .spics_io_num = -1, .queue_size = 1};
    spi_device_handle_t dev;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &cfg, &dev));
    spi_transaction_t t = {.length = 8, .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA};
    ESP_ERROR_CHECK(spi_device_transmit(dev, &t));
    ESP_ERROR_CHECK(spi_device_polling_transmit(dev, &t));
}

/* A card with the app's own code, without a file system. */
void user_card(void)
{
    static uint8_t block[512];
    const sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    sdmmc_card_t card;
    if (sdmmc_card_init(&host, &card) == ESP_OK) {
        ESP_ERROR_CHECK(sdmmc_write_sectors(&card, block, 0, 1));
    }
}
