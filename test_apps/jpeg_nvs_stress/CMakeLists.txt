# JPEG encode + NVS write stress test for issue #83 (main/main.c, README.md). Not an app for people.
# Loops hardware JPEG encodes from PSRAM while another task writes NVS, to reproduce a silent
# whole-chip watchdog reset (reason 7) on the ESP32-P4.
#   cd test_apps/jpeg_nvs_stress && idf.py build
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-jpeg-nvs-stress)
