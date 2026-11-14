idf_component_register(SRCS "sapp.c" "console.c" "settings.c" "crashlog.c" "sn_logring.c" "cmds_core.c" "auth.c" "sdcfg.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_system
                       PRIV_REQUIRES nvs_flash esp_partition spi_flash esp_driver_usb_serial_jtag esp_timer
                                     esp_app_format app_update heap esp_hw_support esp_rom riscv)

# Record the panic reason and PC in the RTC crash block before ESP-IDF's handler resets.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
