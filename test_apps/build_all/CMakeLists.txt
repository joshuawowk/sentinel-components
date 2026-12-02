# Build check for CI: every component in this repository compiled and linked into one Tab5
# (ESP32-P4) image with the settings the apps use. Not an app; nothing here is meant to run.
#   cd test_apps/build_all && idf.py build
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../..)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-components-build-all)
