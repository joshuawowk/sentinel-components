# Camera and flash stress test for device tests of tab5_camera (issue #83, see README.md). Not an app for people.
#   cd test_apps/camera_flash_stress && idf.py build
cmake_minimum_required(VERSION 3.16)
set(SC ${CMAKE_CURRENT_LIST_DIR}/../..)
set(EXTRA_COMPONENT_DIRS ${SC}/sapp_core ${SC}/tab5_board ${SC}/tab5_camera ${SC}/tab5_imu)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-camera-stress)
