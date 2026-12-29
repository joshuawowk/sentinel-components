# sapp_thread with sapp_usbserial on the esp32p4, ESP-IDF 6.1: the Thread host example and size check.
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../sapp_thread ${CMAKE_CURRENT_LIST_DIR}/../../sapp_usbserial
                         ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board
                         ${CMAKE_CURRENT_LIST_DIR}/../../idf_fixes/esp_driver_sdmmc)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-thread-host)
