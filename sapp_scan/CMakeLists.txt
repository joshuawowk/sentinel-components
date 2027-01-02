# Barcode and QR reading on the P4: zxing-cpp's readers (Apache-2.0, vendored in zxing-cpp/, see
# zxing-cpp/PROVENANCE.md) behind a small C API. zxing-cpp's decoders use C++ exceptions, so an
# app with this component needs CONFIG_COMPILER_CXX_EXCEPTIONS=y (checked in scan.cpp).
# CONFIG_SAPP_SCAN_QR_ONLY leaves the other readers out; CONFIG_SAPP_SCAN_WIPE adds wipe.cpp (Kconfig).
set(srcs "scan.cpp")
if(CONFIG_SAPP_SCAN_WIPE)
    list(APPEND srcs "wipe.cpp")
endif()
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES heap)
set(other_readers ON)
if(CONFIG_SAPP_SCAN_QR_ONLY)
    set(other_readers OFF)
endif()

set(ZXING_READERS ON CACHE BOOL "" FORCE)
set(ZXING_WRITERS OFF CACHE STRING "" FORCE)
set(ZXING_C_API OFF CACHE BOOL "" FORCE)
set(ZXING_ENABLE_UNICODE OFF CACHE BOOL "" FORCE)     # no ECI character-set tables (1.2 MB of source)
set(ZXING_ENABLE_MAXICODE OFF CACHE BOOL "" FORCE)
set(ZXING_ENABLE_1D ${other_readers} CACHE BOOL "" FORCE)
set(ZXING_ENABLE_AZTEC ${other_readers} CACHE BOOL "" FORCE)
set(ZXING_ENABLE_DATAMATRIX ${other_readers} CACHE BOOL "" FORCE)
set(ZXING_ENABLE_PDF417 ${other_readers} CACHE BOOL "" FORCE)
set(ZXING_ENABLE_QRCODE ON CACHE BOOL "" FORCE)
set(ZXING_DISABLE_PCH ON CACHE BOOL "" FORCE)
add_subdirectory(zxing-cpp/core ${CMAKE_CURRENT_BINARY_DIR}/zxing EXCLUDE_FROM_ALL)
# Size over speed for the library as a whole (Sentinel's flash pool is shared). C++20, the
# standard upstream builds and tests with: ESP-IDF 6.1 compiles C++ as C++26, where std::span's
# brace-list constructor makes librscpp's Poly calls ambiguous and GCC 15 warns falsely inside
# std::generator. Upstream's warnings are not errors here: a newer compiler must not break apps.
target_compile_options(ZXing PRIVATE -std=gnu++20 -Os -Wno-error -Wno-unused-variable -Wno-maybe-uninitialized
                       -Wno-deprecated-declarations)
# Upstream builds position-independent code for its shared library; with -fPIC its thread_local
# variables need __tls_get_addr, which ESP-IDF does not have (the ESP-IDF 5.4 link fails).
set_target_properties(ZXing PROPERTIES POSITION_INDEPENDENT_CODE OFF)
target_link_libraries(${COMPONENT_LIB} PRIVATE ZXing)
if(CONFIG_SAPP_SCAN_WIPE)
    # Nothing calls wipe.cpp by name: without this the linker takes libstdc++'s operator delete.
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sapp_scan_wipe_linked")
endif()
