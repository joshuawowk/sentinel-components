set(SRP ${CMAKE_CURRENT_LIST_DIR}/../../../sapp_radio/shared)
# Radio modes and SPI modules: one file each, picked up by name (modes.h). After adding one,
# run idf.py reconfigure: ESP-IDF also reads this file in script mode, where CONFIGURE_DEPENDS
# is not allowed.
file(GLOB C5R_MODES ${CMAKE_CURRENT_LIST_DIR}/mode_*.c ${CMAKE_CURRENT_LIST_DIR}/mod_*.c)
idf_component_register(SRCS "main.c" "svc.c" "modes.c" "modes_table.c" "spibus.c" ${C5R_MODES}
                            "${SRP}/srp.c" "${SRP}/srp_msg.c" "${SRP}/srp_154.c" "${SRP}/srp_wifi.c"
                            "${SRP}/srp_wifi_promisc.c"
                            "${SRP}/srp_cc1101.c" "${SRP}/srp_nrf24.c" "${SRP}/srp_espnow.c" "${SRP}/srp_ble.c"
                            "${SRP}/srp_fpv.c" "${SRP}/fpv_air.c"
                       INCLUDE_DIRS "." "${SRP}"
                       PRIV_REQUIRES esp_driver_uart esp_driver_usb_serial_jtag esp_timer esp_hw_support
                                     esp_system app_update esp_app_format nvs_flash
                                     ieee802154 freertos
                                     esp_wifi esp_netif esp_event lwip wpa_supplicant heap esp_ringbuf
                                     esp_driver_spi esp_driver_gpio esp_driver_rmt esp_rom bt)
