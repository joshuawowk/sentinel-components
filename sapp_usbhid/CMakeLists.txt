idf_component_register(SRCS "usbhid.c" "hid_keys.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES sapp_core esp_timer esp_hw_support esp_tinyusb)
