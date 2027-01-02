set(clock_src)
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    set(clock_src "crypto_clock.c")
endif()
idf_component_register(SRCS "board.c" "display.c" "keyboard.c" "sd.c" "sd_bus.c" "sd_fat32.c" "sd_format.c" "sd_retry.c" "sd_wake.c" "sd_wraps.c" "bus_quiet.c" "shutdown.c" "touch_io.c" "panel_tables.c" ${clock_src}
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES esp_driver_i2c
                       PRIV_REQUIRES esp_timer esp_lcd esp_driver_ppa esp_driver_gpio esp_driver_ledc esp_hw_support esp_mm
                                     fatfs sdmmc esp_driver_sdmmc esp_driver_sdspi esp_driver_spi esp_system esp_rom riscv)
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    idf_component_optional_requires(PRIVATE esp_hal_wdt)
endif()
# The SDMMC controller's transactions go through sd_bus.c, those of ESP-Hosted (the ESP32-C6) too.
set(sd_wraps sdmmc_host_do_transaction)
if(IDF_VERSION_MAJOR LESS 6)
    list(APPEND sd_wraps sdmmc_host_set_card_clk sdmmc_host_init_slot)
endif()
foreach(f ${sd_wraps})
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")
endforeach()
# The DMA bus is quiet before every restart, and tested at every start (bus_quiet.c). Nothing else may refer to it.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u board_bus_quiet" "-Wl,--wrap=esp_restart_noos" "-Wl,--wrap=esp_reset_reason")
# The card's writes and the SPI transfers go through sd_wraps.c, those of the whole app: linked always, see there.
foreach(f sdmmc_write_sectors spi_device_transmit spi_device_polling_transmit)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")
endforeach()
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __wrap_sdmmc_write_sectors")
# A reset early in the start must not leave the ROM without the crypto block's clock (crypto_clock.c). Nothing else refers to it.
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __wrap_esp_clk_tree_initialize" "-Wl,--wrap=esp_clk_tree_initialize")
endif()
