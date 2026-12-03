# Flashing ESP chips plugged into USB-A (see include/espflash/flasher.h): the jobs (detect, write,
# erase, read), the images on the SD card, and the esp-serial-flasher port over sapp_usbserial.
# fargs, imgrules, resetseq, baud, progress, monfilter, md5 and dfl are plain C with host tests
# (tests/host/espflash). The library's own UART, SPI, SDIO and USB ports must be off in the app's
# sdkconfig (CONFIG_SERIAL_FLASHER_PORT_*=n): flash_port.c is the port.
idf_component_register(SRCS "flasher.c" "flash_port.c" "images.c" "imgrules.c" "fargs.c" "resetseq.c" "baud.c"
                            "progress.c" "monfilter.c" "md5.c" "dfl.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "." "include/espflash"
                       PRIV_REQUIRES sapp_usbserial tab5_board esp_timer espressif__esp-serial-flasher)

# Status and log strings are cut to fit on purpose; snprintf truncation is not a bug here.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
