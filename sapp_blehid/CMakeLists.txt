idf_component_register(SRCS "blehid.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES sapp_core sapp_usbhid bt esp_hid esp_timer)
