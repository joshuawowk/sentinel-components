# linker.lf: the DW-GDMA call the cache-safe CSI ISR makes, in IRAM (only with TAB5_CAMERA_CSI_CACHE_SAFE).
set(ldfragments "")
if(CONFIG_TAB5_CAMERA_CSI_CACHE_SAFE)
    set(ldfragments "linker.lf")
endif()
idf_component_register(SRCS "tab5_camera.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES tab5_board esp_driver_i2c esp_hw_support esp_timer espressif__esp_video
                       LDFRAGMENTS ${ldfragments})
