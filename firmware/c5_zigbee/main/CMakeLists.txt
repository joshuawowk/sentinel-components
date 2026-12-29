# The service core, the mode table code and the link are c5_radio's own files, built here from
# source; only the mode table (modes_table.c) and the mode are this image's.
set(C5R ${CMAKE_CURRENT_LIST_DIR}/../../c5_radio/main)
set(SRP ${CMAKE_CURRENT_LIST_DIR}/../../../sapp_radio/shared)
idf_component_register(SRCS "mode_zigbee.c" "modes_table.c" "${C5R}/main.c" "${C5R}/svc.c" "${C5R}/modes.c"
                            "${SRP}/srp.c" "${SRP}/srp_msg.c" "${SRP}/srp_zigbee.c"
                       INCLUDE_DIRS "." "${C5R}" "${SRP}"
                       PRIV_REQUIRES esp_driver_uart esp_driver_usb_serial_jtag esp_timer esp_hw_support
                                     esp_system app_update esp_app_format nvs_flash ieee802154 freertos heap
                                     espressif__esp-zigbee-lib)
