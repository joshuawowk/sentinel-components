# ESP-IDF's NVS loses a blob, old and new value, when the power fails at one point of nvs_set_blob() (README.md).
# sapp_core and tab5_board include this file from their project_include.cmake, so every project that builds one of them gets
# the fix without a line of its own. ESP-IDF itself is not changed: a copy of nvs_page.cpp in the build folder is built.
include_guard(GLOBAL)

set_property(GLOBAL PROPERTY SN_NVS_PAGE_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(sn_nvs_page_fix)
    idf_build_get_property(components BUILD_COMPONENTS)
    if(NOT "nvs_flash" IN_LIST components)
        return()                # this project builds no NVS
    endif()
    get_property(dir GLOBAL PROPERTY SN_NVS_PAGE_DIR)
    idf_component_get_property(lib nvs_flash COMPONENT_LIB)
    get_target_property(srcs ${lib} SOURCES)
    get_target_property(src_dir ${lib} SOURCE_DIR)
    set(page ${srcs})
    list(FILTER page INCLUDE REGEX "(^|/)nvs_page\\.cpp$")
    list(LENGTH page n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "sentinel-components, idf_fixes/nvs_page: ${lib} builds nvs_page.cpp ${n} times instead of once, so the "
                            "fix that keeps saved data through a power cut can't go in. See ${dir}/README.md.")
    endif()
    get_filename_component(from "${page}" ABSOLUTE BASE_DIR "${src_dir}")
    set(copy "${CMAKE_BINARY_DIR}/idf_fixes/sn_nvs_page.cpp")      # a name of its own, which shows in the map file

    idf_build_get_property(python PYTHON)
    execute_process(COMMAND ${python} -I "${dir}/patch_nvs.py" "${from}" "${copy}"
                    RESULT_VARIABLE rc ERROR_VARIABLE err ERROR_STRIP_TRAILING_WHITESPACE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${dir}/patch_nvs.py" "${from}")
    if(rc EQUAL 3)
        message(STATUS "NVS: this ESP-IDF keeps a blob through a power cut itself; idf_fixes/nvs_page does nothing")
        return()
    elseif(NOT rc EQUAL 0)
        message(FATAL_ERROR "sentinel-components, idf_fixes/nvs_page: this ESP-IDF's nvs_page.cpp is not one the fix knows, and without "
                            "the fix a power cut can lose saved data. See ${dir}/README.md, \"A new ESP-IDF\".\n${err}")
    endif()
    list(REMOVE_ITEM srcs "${page}")
    set_property(TARGET ${lib} PROPERTY SOURCES ${srcs} "${copy}")
    get_filename_component(headers "${from}" DIRECTORY)            # nvs_page.hpp and others lie beside the original
    set_source_files_properties("${copy}" TARGET_DIRECTORY ${lib} PROPERTIES INCLUDE_DIRECTORIES "${headers}")
    message(STATUS "NVS: built from a copy of ESP-IDF's nvs_page.cpp that keeps a blob through a power cut")

    # Every build looks at its own ELF file: the copy is what was linked.
    idf_build_get_property(elf EXECUTABLE)
    if(TARGET "${elf}")
        add_custom_command(TARGET ${elf} POST_BUILD VERBATIM
                           COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DELF=$<TARGET_FILE:${elf}> -P "${dir}/check_nvs.cmake")
    endif()
endfunction()

# The components' targets exist only after project(), so the change waits for the end of the project's CMakeLists.txt.
if(CMAKE_VERSION VERSION_LESS 3.19)
    message(FATAL_ERROR "sentinel-components, idf_fixes/nvs_page needs CMake 3.19 or later (ESP-IDF 5.4's own is 3.30), this is ${CMAKE_VERSION}")
endif()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL sn_nvs_page_fix)
