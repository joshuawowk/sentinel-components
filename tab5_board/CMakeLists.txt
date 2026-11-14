idf_component_register(SRCS "board.c" "display.c" "keyboard.c" "sd.c" "panel_tables.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES esp_driver_i2c
                       PRIV_REQUIRES esp_timer esp_lcd esp_driver_ppa esp_driver_gpio esp_driver_ledc esp_hw_support esp_mm
                                     fatfs sdmmc esp_driver_sdmmc esp_driver_sdspi esp_driver_spi)
