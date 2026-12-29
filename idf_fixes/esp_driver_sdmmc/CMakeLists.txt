# Sentinel's copy of ESP-IDF's esp_driver_sdmmc (the SD card and SDIO host driver). It is ESP-IDF's
# own source, copied from IDF_PATH into the build directory at configure time, with one fix that
# patch_sdmmc.py applies: a data transfer ends only once the DMA has written its data, and on 6.x the
# SDIO interrupt is not dropped after the other slot was removed (README.md).
# Named like ESP-IDF's component, so a project that lists this directory in EXTRA_COMPONENT_DIRS
# builds it in place of ESP-IDF's.
idf_build_get_property(idf_path IDF_PATH)
idf_build_get_property(python PYTHON)
set(orig "${idf_path}/components/esp_driver_sdmmc")

# The layout of ESP-IDF's component, per major version (its own CMakeLists.txt).
if(IDF_VERSION_MAJOR EQUAL 5)
    set(srcs "src/sdmmc_transaction.c" "src/sdmmc_host.c")
    set(incs "include")
    set(requires sdmmc esp_driver_gpio)
    set(priv_requires esp_timer esp_pm esp_mm)
    set(trans "src/sdmmc_transaction.c")
    set(host "")        # no interrupt fix needed: 5.x wakes the SDIO waiter whatever slot is current
elseif(IDF_VERSION_MAJOR EQUAL 6)
    set(srcs "legacy/src/sdmmc_transaction.c" "legacy/src/sdmmc_host.c" "src/sd_host_sdmmc.c" "src/sd_trans_sdmmc.c")
    set(incs "include" "legacy/include")
    set(requires esp_driver_sd_intf sdmmc)
    set(priv_requires esp_timer esp_pm esp_mm esp_driver_gpio esp_hal_sd)
    set(trans "src/sd_trans_sdmmc.c")
    set(host "src/sd_host_sdmmc.c")
else()
    message(FATAL_ERROR "idf_fixes/esp_driver_sdmmc knows ESP-IDF 5.x and 6.x only; "
                        "take it out of EXTRA_COMPONENT_DIRS for ESP-IDF ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}")
endif()

set(patched 0)
if(NOT CONFIG_SOC_SDMMC_HOST_SUPPORTED)
    set(srcs "")
elseif(NOT CMAKE_BUILD_EARLY_EXPANSION)
    set(gen "${CMAKE_CURRENT_BINARY_DIR}/idf")
    execute_process(COMMAND ${python} -I "${CMAKE_CURRENT_LIST_DIR}/patch_sdmmc.py" "${orig}" "${gen}" "${trans}" ${host}
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_STRIP_TRAILING_WHITESPACE)
    if(rc EQUAL 0)
        set(patched 1)
        message(STATUS "${out}")
    elseif(rc EQUAL 4)
        set(patched 1)
        message(STATUS "${out}")
        message(WARNING "${err}. A card unmounted while Wi-Fi runs can lose an SDIO interrupt.")
    elseif(rc EQUAL 3)
        message(WARNING "${err}. ESP-IDF's SD/SDIO driver is built unchanged.")
    else()
        message(FATAL_ERROR "patch_sdmmc.py failed (${rc}): ${err}")
    endif()
    list(TRANSFORM srcs PREPEND "${gen}/")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 "${CMAKE_CURRENT_LIST_DIR}/patch_sdmmc.py" "${orig}/${trans}")
    if(host)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${orig}/${host}")
    endif()
endif()
list(TRANSFORM incs PREPEND "${orig}/")

idf_component_register(SRCS ${srcs} "sdmmc_fix.c"
                       INCLUDE_DIRS ${incs} "include"
                       PRIV_INCLUDE_DIRS "priv"
                       REQUIRES ${requires}
                       PRIV_REQUIRES ${priv_requires})
target_compile_definitions(${COMPONENT_LIB} PRIVATE SDMMC_FIX_PATCHED=${patched})
