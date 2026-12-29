# C5 Wi-Fi probe for device tests of sapp_net's two Wi-Fi radios: the Tab5's ESP32-C6 and the C5
# radio service's Wi-Fi bridge (main/main.c, test_c5_wifi.sh). Not an app for people. Install it
# with sentinelctl.py install, or run it with KVM's devrun.py.
#   cd test_apps/c5_wifi && idf.py build
cmake_minimum_required(VERSION 3.16)
set(SC ${CMAKE_CURRENT_LIST_DIR}/../..)
set(EXTRA_COMPONENT_DIRS ${SC}/sapp_core ${SC}/tab5_board ${SC}/sapp_gfx ${SC}/sapp_net ${SC}/sapp_radio
                         ${SC}/sapp_usbserial ${SC}/sapp_netui)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-c5-wifi-probe)
