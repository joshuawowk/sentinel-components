idf_component_register(SRCS "net.c" "netcon.c" "cmds_net.c" "eth_usb.c" "eth_proto.c" "wtrace.c" "net_tcp.c" "net_extra.c" "net_pick.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_wifi esp_netif usb
                       PRIV_REQUIRES sapp_core tab5_board esp_event esp_timer lwip nvs_flash)

if(CONFIG_SAPP_NET_TRACE)
    # wtrace.c: timestamps the Wi-Fi data path; the managed components stay unmodified.
    foreach(f esp_netif_transmit_wrap esp_netif_receive hosted_sdio_write_block hosted_sdio_read_block
              hosted_sdio_read_reg)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")
    endforeach()
endif()
