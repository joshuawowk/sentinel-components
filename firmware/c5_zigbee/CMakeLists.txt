# C5 Zigbee image: Sentinel's C5 radio service (the service core and the SRP link of ../c5_radio, by
# source) with one radio mode, the Zigbee stack (esp-zigbee-lib), and nothing else. Apps on the Tab5
# reach it through sapp_radio over the Sentinel radio protocol, mode SRP_MODE_ZIGBEE.
#   idf.py set-target esp32c5 && idf.py build        # ESP-IDF 6.1
# Bench build, link over the C5's own USB port instead of the UART to the Tab5:
#   idf.py -B build-bench -D SDKCONFIG=build-bench/sdkconfig \
#       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.bench" build
cmake_minimum_required(VERSION 3.16)
set(PROJECT_VER "0.1.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-c5-zigbee)
