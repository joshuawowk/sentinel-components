# linker.lf: the DW-GDMA call the cache-safe CSI ISR makes, in IRAM (only with TAB5_CAMERA_CSI_CACHE_SAFE).
set(ldfragments "")
if(CONFIG_TAB5_CAMERA_CSI_CACHE_SAFE)
    set(ldfragments "linker.lf")
endif()
# The CSI bridge's register helpers (mipi_csi_brg_ll.h) moved out of hal in ESP-IDF 6.
# esp_private/dw_gdma.h (cam_fix.c) moved out of esp_hw_support there too.
set(cam_hal hal)
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    set(cam_hal esp_hal_cam esp_driver_dma)
endif()
idf_component_register(SRCS "tab5_camera.c" "cam_fix.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES tab5_board esp_driver_i2c esp_hw_support esp_timer esp_driver_cam esp_driver_isp
                                     espressif__esp_video ${cam_hal}
                       LDFRAGMENTS ${ldfragments})
# cam_fix.c: repairs of the CSI driver and of esp_video, which stay unmodified.
foreach(f esp_cam_new_csi_ctlr dw_gdma_channel_register_event_callbacks dw_gdma_del_channel esp_isp_ccm_configure)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")
endforeach()
# Nothing calls cam_fix.c by name, so ask for it: ESP-IDF 5.4's link order leaves it out otherwise.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __wrap_esp_cam_new_csi_ctlr")
