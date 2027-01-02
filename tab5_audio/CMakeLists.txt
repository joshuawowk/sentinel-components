idf_component_register(SRCS "tab5_audio.c" "tone.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES tab5_board esp_driver_i2s espressif__esp_codec_dev)
