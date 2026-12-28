# SD card and Wi-Fi on the one SDMMC controller, for bench tests of tab5_board's sd_bus.c and sd_wake.c (main/main.c has
# the commands). Not an app for people. -D SC=<another checkout> builds it against older components, to compare.
# -D FIX=1 builds ESP-IDF's SD/SDIO driver with Sentinel's fixes and their counters (idf_fixes, the probe of issue 158).
#   cd test_apps/sd_stress && idf.py build
cmake_minimum_required(VERSION 3.16)
if(NOT SC)
    set(SC ${CMAKE_CURRENT_LIST_DIR}/../..)
endif()
set(COMPONENTS main)
set(EXTRA_COMPONENT_DIRS ${SC}/sapp_core ${SC}/tab5_board ${SC}/sapp_net)
if(FIX)
    list(APPEND EXTRA_COMPONENT_DIRS ${SC}/idf_fixes/esp_driver_sdmmc)
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-sd-stress)
