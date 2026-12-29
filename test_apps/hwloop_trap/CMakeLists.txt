# ESP32-P4: do hardware loops keep their turns when interrupts and task switches come in between (sapp_core/hwloop_trap.S)?
# Not an app for people. -D FIX=0 builds it with ESP-IDF alone, to see the fault.
#   cd test_apps/hwloop_trap && idf.py build
cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED FIX)
    set(FIX 1)
endif()
set(COMPONENTS main)
if(FIX)
    list(APPEND COMPONENTS sapp_core)
    set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core)
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-hwloop-trap)
