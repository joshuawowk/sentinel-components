# OpenThread host for the C5's thread-rcp image (see include/sapp_thread.h and README.md).
# The plain-C codecs always build (the host tests use them too). The OpenThread part needs
# ESP-IDF 6.1 or later with OPENTHREAD_ENABLED, FTD and RADIO_SPINEL_UART; without those this
# component is the codecs only, so test_apps/build_all (ESP-IDF 5.4.1 and 6.1, no OpenThread) builds it.
set(srcs "spinel_link.c" "thread_codec.c")
set(ot_host OFF)
if(CONFIG_OPENTHREAD_ENABLED AND CONFIG_OPENTHREAD_FTD AND CONFIG_OPENTHREAD_RADIO_SPINEL_UART
   AND IDF_VERSION_MAJOR GREATER_EQUAL 6)
    set(ot_host ON)
    list(APPEND srcs "thread.c")
    if(CONFIG_SAPP_THREAD_LINK_USB)
        list(APPEND srcs "usb_spinel.cpp")
    endif()
endif()

# WHOLE_ARCHIVE: usb_spinel.cpp replaces ESP-IDF's UartSpinelInterface methods, and must be in the
# link before libopenthread.a is searched (see the comment at the top of usb_spinel.cpp).
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES sapp_usbserial
                       PRIV_REQUIRES openthread ieee802154 esp_driver_uart vfs esp_netif esp_event
                       WHOLE_ARCHIVE)

if(ot_host AND CONFIG_SAPP_THREAD_LINK_USB)
    # The private headers ESP-IDF's own Spinel glue is built with, so the class layout is the same.
    idf_component_get_property(ot_dir openthread COMPONENT_DIR)
    target_include_directories(${COMPONENT_LIB} PRIVATE
        "${ot_dir}/private_include" "${ot_dir}/openthread/src" "${ot_dir}/openthread/src/core" "${ot_dir}/openthread/src/include"
        "${ot_dir}/openthread/src/lib" "${ot_dir}/openthread/src/lib/spinel" "${ot_dir}/openthread/src/lib/hdlc"
        "${ot_dir}/openthread/examples/platforms")
    if(CONFIG_OPENTHREAD_HEADER_CUSTOM)
        # The app's own OpenThread header, as the openthread component adds it.
        idf_build_get_property(project_dir PROJECT_DIR)
        target_include_directories(${COMPONENT_LIB} PRIVATE "${project_dir}/${CONFIG_OPENTHREAD_CUSTOM_HEADER_PATH}")
    endif()
endif()
