# Theme gallery: the shared look on a Tab5, for device checks of sapp_gfx's theme (main/main.c). Not an app
# for people. It shows the list rows of v0.30.0 (gfx_list_row, the compact gfx_row_button, the theme's
# lv_list) next to each other, to compare with the launcher's Library in list mode and its Storage page.
# Install it with sentinelctl.py install, or run it with KVM's devrun.py.
#   cd test_apps/theme_gallery && idf.py build
cmake_minimum_required(VERSION 3.16)
set(SC ${CMAKE_CURRENT_LIST_DIR}/../..)
set(EXTRA_COMPONENT_DIRS ${SC}/sapp_core ${SC}/tab5_board ${SC}/sapp_gfx)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sentinel-theme-gallery)
