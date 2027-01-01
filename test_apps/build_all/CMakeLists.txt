# Build check for CI: every component in this repository compiled and linked into one Tab5
# (ESP32-P4) image with the settings the apps use. Not an app; nothing here is meant to run.
#   cd test_apps/build_all && idf.py build
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../..)
# ESP-IDF's SD/SDIO driver with Sentinel's fix (opt-in: idf_fixes/ is not a component directory).
list(APPEND EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../idf_fixes/esp_driver_sdmmc)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-components-build-all)

# The camera repairs (tab5_camera/cam_fix.c) are in use: see the script.
idf_build_get_property(elf EXECUTABLE)
add_custom_command(TARGET ${elf} POST_BUILD VERBATIM
                   COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DELF=$<TARGET_FILE:${elf}>
                           -DMAP=${CMAKE_BINARY_DIR}/${CMAKE_PROJECT_NAME}.map -P ${CMAKE_CURRENT_LIST_DIR}/check_camera_wraps.cmake)
