cmake_minimum_required(VERSION 3.16)
# An app that calls each function tab5_board wraps for the whole app (sd_wraps.c), but not tab5_board's SD card: the
# wrappers have to be linked here too. Only the build matters.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../tab5_board")
set(COMPONENTS main user tab5_board)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(wraps)
