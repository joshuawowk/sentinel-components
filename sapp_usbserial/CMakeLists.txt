# USB serial adapters on the Tab5's USB-A port (see include/sapp_usbserial.h).
# The USB host library is part of ESP-IDF 5 (usb); on ESP-IDF 6 it is the registry component
# espressif/usb (idf_component.yml), which the component manager also makes known as "usb".
idf_component_register(SRCS "usbserial.c" "usbser_desc.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES tab5_board esp_timer usb espressif__usb_host_cdc_acm espressif__usb_host_ftdi_vcp
                                     espressif__usb_host_cp210x_vcp espressif__usb_host_ch34x_vcp)

# Names and messages are cut to fit on purpose; snprintf truncation is not a bug here.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
