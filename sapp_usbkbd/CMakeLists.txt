# USB keyboards and barcode scanners on the Tab5's USB-A port (see include/sapp_usbkbd.h).
# The USB host library is part of ESP-IDF 5 (usb); on ESP-IDF 6 it is the registry component
# espressif/usb (idf_component.yml), which the component manager also makes known as "usb".
idf_component_register(SRCS "usbkbd.c" "kbdrep.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       PRIV_REQUIRES tab5_board esp_timer usb espressif__usb_host_hid)
