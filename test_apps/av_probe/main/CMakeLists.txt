idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "../../../tests/host/scan"
                       PRIV_REQUIRES sapp_core tab5_board tab5_audio tab5_camera tab5_imu sapp_scan esp_timer)
