# linker.lf: the DW-GDMA call the cache-safe CSI ISR makes, in IRAM (only with TAB5_CAMERA_CSI_CACHE_SAFE).
set(ldfragments "")
if(CONFIG_TAB5_CAMERA_CSI_CACHE_SAFE)
    set(ldfragments "linker.lf")
endif()
# The CSI bridge's register helpers (mipi_csi_brg_ll.h) moved out of hal in ESP-IDF 6.
set(cam_hal hal)
if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
    set(cam_hal esp_hal_cam)
endif()
idf_component_register(SRCS "tab5_camera.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES tab5_board esp_driver_i2c esp_hw_support esp_timer espressif__esp_video ${cam_hal}
                       LDFRAGMENTS ${ldfragments})
