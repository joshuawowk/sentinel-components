idf_component_register(SRCS "radio.c" "shared/srp.c" "shared/srp_msg.c" "shared/srp_client.c"
                       INCLUDE_DIRS "include" "shared"
                       PRIV_REQUIRES sapp_core esp_driver_uart esp_timer)
