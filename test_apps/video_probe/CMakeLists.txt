# Video window probe for device tests of sapp_gfx's video window (main/main.c, test_video.sh).
# Not an app for people. Install it with sentinelctl.py install, or run it with KVM's devrun.py.
#   cd test_apps/video_probe && idf.py build
cmake_minimum_required(VERSION 3.16)
set(SC ${CMAKE_CURRENT_LIST_DIR}/../..)
set(EXTRA_COMPONENT_DIRS ${SC}/sapp_core ${SC}/tab5_board ${SC}/sapp_gfx)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-video-probe)
