set(SRP ${CMAKE_CURRENT_LIST_DIR}/../../../sapp_radio/shared)
idf_component_register(SRCS "main.c" "svc.c" "${SRP}/srp.c" "${SRP}/srp_msg.c"
                       INCLUDE_DIRS "." "${SRP}"
                       PRIV_REQUIRES esp_driver_uart esp_driver_usb_serial_jtag esp_timer esp_hw_support
                                     esp_system app_update esp_app_format)
