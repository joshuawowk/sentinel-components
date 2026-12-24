idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES sapp_core tab5_board tab5_camera tab5_imu esp_timer esp_partition nvs_flash spi_flash
                                     esp_mm esp_driver_cam esp_driver_i2c espressif__esp_video)
# The places the frame interrupt waits at when the cache is off: main.c notes them in memory that survives the reset.
foreach(f esp_cache_msync esp_video_get_queued_element esp_video_done_buffer
          esp_cam_ctlr_register_event_callbacks)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${f}")
endforeach()
