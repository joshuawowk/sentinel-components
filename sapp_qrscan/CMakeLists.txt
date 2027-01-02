# QR codes from the camera as an LVGL object: preview, decoder, and everything overwritten afterwards (sapp_qrscan.h).
set(srcs "qrscan.c" "qr_pix.c")
if(CONFIG_SAPP_QRSCAN_TEST)
    list(APPEND srcs "qrscan_test.c")
endif()
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       REQUIRES sapp_scan lvgl__lvgl
                       PRIV_REQUIRES sapp_core sapp_gfx tab5_camera esp_timer esp_mm heap)
