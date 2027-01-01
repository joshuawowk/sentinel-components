# nvs_set_blob() and power cuts, on ESP-IDF's own NVS code with the fix of idf_fixes/nvs_page, on a computer: run.sh
cmake_minimum_required(VERSION 3.22)
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(test_nvs_page)
option(NVS_FIX "Build with idf_fixes/nvs_page; OFF shows that the test finds the loss" ON)
if(NVS_FIX)
    include("${CMAKE_CURRENT_LIST_DIR}/../../idf_fixes/nvs_page/fix.cmake")
endif()
