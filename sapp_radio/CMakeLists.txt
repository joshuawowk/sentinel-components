idf_component_register(SRCS "radio.c" "txlog.c" "radio_154.c" "radio_wifi.c" "radio_wifi_netif.c" "radio_wifi_promisc.c" "radio_cc1101.c" "radio_nrf24.c" "radio_espnow.c" "radio_fpv.c" "radio_ble.c" "radio_zigbee.c" "radio_share.c" "radio_route.c"
                            "shared/srp.c" "shared/srp_msg.c" "shared/srp_client.c"
                            "shared/srp_154.c" "shared/srp_wifi.c" "shared/srp_wifi_promisc.c" "shared/srp_cc1101.c" "shared/srp_nrf24.c" "shared/srp_espnow.c" "shared/srp_fpv.c" "shared/fpv_air.c" "shared/srp_ble.c" "shared/srp_zigbee.c"
                       INCLUDE_DIRS "include" "shared"
                       REQUIRES esp_netif
                       PRIV_REQUIRES sapp_core sapp_gfx sapp_usbserial esp_driver_gpio esp_driver_uart esp_timer esp_event)
