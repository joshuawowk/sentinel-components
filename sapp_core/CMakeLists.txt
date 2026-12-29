idf_component_register(SRCS "sapp.c" "console.c" "settings.c" "crashlog.c" "sn_logring.c" "cmds_core.c" "auth.c" "authlock.c" "sdcfg.c" "app_info.c" "handoff.c" "hwloop_trap.S" "shared/sn_shared.c" "shared/sn_handoff.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "shared"
                       REQUIRES esp_system
                       PRIV_REQUIRES nvs_flash esp_partition spi_flash esp_driver_usb_serial_jtag esp_timer
                                     esp_app_format app_update heap esp_hw_support esp_rom riscv)

# Record the panic reason and PC in the RTC crash block before ESP-IDF's handler resets.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
# The way back to the launcher ends in a core reset of the app's own (sapp.c).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_restart_noos")

# Hardware loops keep their turns over interrupts, on chips before v3.0 (hwloop_trap.S).
if(CONFIG_IDF_TARGET_ESP32P4 AND CONFIG_SOC_CPU_HAS_HWLOOP AND CONFIG_ESP32P4_REV_MIN_FULL LESS 300)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=_panic_handler" "-Wl,--wrap=rtos_int_exit" "-u __wrap_rtos_int_exit")
endif()

# Sentinel app information (app_info.c): the asset defaults to "<project name>.bin" (a string
# literal is needed, so it is chosen here), and the linker must keep the struct although
# nothing refers to it.
idf_build_get_property(project_name PROJECT_NAME)
if("${CONFIG_SAPP_ASSET}" STREQUAL "")
    set(sapp_asset "${project_name}.bin")
else()
    set(sapp_asset "${CONFIG_SAPP_ASSET}")
endif()
# The radio image: what CONFIG_SAPP_RADIO_IMAGE says ("none" for none); empty means
# "sentinel-radio" when the app builds sapp_radio (the C5 radio service's client), else none.
# An app that builds sapp_radio only for sapp_net's second Wi-Fi radio (CONFIG_SAPP_NET_C5) gets none:
# it uses the C5 only when the C5 already runs the radio service, so the launcher must not re-flash
# a C5 that holds another image (Zigbee, Thread, mesh). Such an app that also claims the C5 for its
# own radio work names its image explicitly.
idf_build_get_property(sapp_build_components BUILD_COMPONENTS)
if("${CONFIG_SAPP_RADIO_IMAGE}" STREQUAL "none")
    set(sapp_radio_image "")
elseif(NOT "${CONFIG_SAPP_RADIO_IMAGE}" STREQUAL "")
    set(sapp_radio_image "${CONFIG_SAPP_RADIO_IMAGE}")
elseif("sapp_radio" IN_LIST sapp_build_components AND NOT CONFIG_SAPP_NET_C5)
    set(sapp_radio_image "sentinel-radio")
else()
    set(sapp_radio_image "")
endif()
# The oldest release of that image that will do (the radio_min field, 15 characters and its end).
string(LENGTH "${CONFIG_SAPP_RADIO_IMAGE_MIN}" sapp_radio_min_len)
if(sapp_radio_min_len GREATER 15)
    message(FATAL_ERROR "CONFIG_SAPP_RADIO_IMAGE_MIN \"${CONFIG_SAPP_RADIO_IMAGE_MIN}\" is longer than 15 characters")
endif()
target_compile_definitions(${COMPONENT_LIB} PRIVATE SAPP_ASSET_NAME="${sapp_asset}" SAPP_RADIO_IMAGE="${sapp_radio_image}"
                           SAPP_RADIO_IMAGE_MIN="${CONFIG_SAPP_RADIO_IMAGE_MIN}")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sentinel_app_info")
