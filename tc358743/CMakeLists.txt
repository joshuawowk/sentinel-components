idf_component_register(SRCS "tc358743.c" "tc358743_edid.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_i2c
                       PRIV_REQUIRES esp_timer esp_rom)
