# Thread radio co-processor (RCP) for the ESP32-C5: Espressif's stock ot_rcp example, built on
# ESP-IDF 6.1.1 (see README.md for what is copied from where).
#   idf.py build                                    the uart image (c5-thread-rcp-uart.bin)
#   idf.py -B build-usb -D SDKCONFIG=build-usb/sdkconfig \
#       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.usb" build
#                                                   the usb image (c5-thread-rcp-usb.bin)
# Either one, as one whole-flash image to write at offset 0:
#   idf.py -B <build dir> merge-bin -o <name>.bin
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# "Trim" the build. Include the minimal set of components, main, and anything it depends on.
idf_build_set_property(MINIMAL_BUILD ON)
project(esp_ot_rcp)
