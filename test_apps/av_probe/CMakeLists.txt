# Audio, camera and motion probe for device tests of tab5_audio, tab5_camera, tab5_imu and sapp_scan (main/main.c).
# Not an app for people. Install it with sentinelctl.py install, or run it with KVM's devrun.py.
#   cd test_apps/av_probe && idf.py build
cmake_minimum_required(VERSION 3.16)
set(SC ${CMAKE_CURRENT_LIST_DIR}/../..)
set(EXTRA_COMPONENT_DIRS ${SC}/sapp_core ${SC}/tab5_board ${SC}/tab5_audio ${SC}/tab5_camera ${SC}/tab5_imu ${SC}/sapp_scan)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-av-probe)
