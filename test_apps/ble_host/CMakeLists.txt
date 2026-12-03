# BLE HID host for device tests of sapp_blehid: a second Tab5 plays the computer (main/main.c).
# Not an app for people. Install it on the second Tab5 with sentinelctl.py install.
#   cd test_apps/ble_host && idf.py build
cmake_minimum_required(VERSION 3.16)
set(SC ${CMAKE_CURRENT_LIST_DIR}/../..)
set(EXTRA_COMPONENT_DIRS ${SC}/sapp_core)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-ble-host-test)
