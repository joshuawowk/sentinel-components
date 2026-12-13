idf_component_register(SRCS "net.c" "netcon.c" "cmds_net.c" "eth_usb.c" "eth_proto.c" "wtrace.c" "net_tcp.c" "net_extra.c" "net_pick.c"
                            "net_c5.c" "net_c5_rule.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_wifi esp_netif usb
                       PRIV_REQUIRES sapp_core tab5_board esp_event esp_timer lwip nvs_flash)

# The C5 as the second Wi-Fi radio (net_c5.c, CONFIG_SAPP_NET_C5). Requirements cannot depend on
# Kconfig values, so sapp_radio is an optional requirement: it is used when the app lists
# sapp_radio (and sapp_usbserial) in EXTRA_COMPONENT_DIRS, as an app with CONFIG_SAPP_NET_C5 must.
idf_component_optional_requires(PRIVATE sapp_radio)

if(CONFIG_SAPP_NET_TRACE)
    # wtrace.c: timestamps the Wi-Fi data path; the managed components stay unmodified.
    foreach(f esp_netif_transmit_wrap esp_netif_receive hosted_sdio_write_block hosted_sdio_read_block
              hosted_sdio_read_reg)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")
    endforeach()
endif()
