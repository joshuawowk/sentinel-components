# C5 radio service: Sentinel's own firmware for the ESP32-C5. Apps on the Tab5 reach it through
# sapp_radio over the Sentinel radio protocol (../../sapp_radio/shared/srp.h).
#   idf.py set-target esp32c5 && idf.py build
# Bench build, link over the C5's own USB port instead of the UART to the Tab5:
#   idf.py -B build-bench -D SDKCONFIG=build-bench/sdkconfig \
#       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.bench" build
cmake_minimum_required(VERSION 3.16)
set(PROJECT_VER "0.1.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-c5-radio)
