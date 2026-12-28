idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES sapp_core tab5_board sapp_net esp_wifi_remote esp_timer fatfs sdmmc esp_driver_sdmmc
                                     esp_driver_sdspi esp_driver_spi esp_driver_gpio)
