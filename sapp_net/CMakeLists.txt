idf_component_register(SRCS "net.c" "netcon.c" "cmds_net.c" "eth_usb.c" "eth_proto.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_wifi esp_netif usb
                       PRIV_REQUIRES sapp_core tab5_board esp_event esp_timer lwip)
