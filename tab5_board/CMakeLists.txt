idf_component_register(SRCS "board.c" "display.c" "keyboard.c" "sd.c" "sd_bus.c" "sd_wake.c" "shutdown.c" "touch_io.c" "panel_tables.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES esp_driver_i2c
                       PRIV_REQUIRES esp_timer esp_lcd esp_driver_ppa esp_driver_gpio esp_driver_ledc esp_hw_support esp_mm
                                     fatfs sdmmc esp_driver_sdmmc esp_driver_sdspi esp_driver_spi)
# The SDMMC controller's transactions go through sd_bus.c, those of ESP-Hosted (the ESP32-C6) too.
set(sd_wraps sdmmc_host_do_transaction)
if(IDF_VERSION_MAJOR LESS 6)
    list(APPEND sd_wraps sdmmc_host_set_card_clk sdmmc_host_init_slot)
endif()
foreach(f ${sd_wraps})
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")
endforeach()
