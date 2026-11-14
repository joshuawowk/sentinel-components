idf_component_register(SRCS "sapp.c" "console.c" "settings.c" "logring.c" "cmds_core.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_system
                       PRIV_REQUIRES nvs_flash esp_partition spi_flash esp_driver_usb_serial_jtag esp_timer
                                     esp_app_format app_update heap esp_hw_support esp_rom)
