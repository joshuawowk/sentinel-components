# Unit tests for the pure-C parts of the components, built for the PC with ASan and UBSan.
#   cmake -S tests/host -B build/host && cmake --build build/host && ctest --test-dir build/host
cmake_minimum_required(VERSION 3.16)
project(sentinel_components_host_tests C)
set(CMAKE_C_STANDARD 11)
add_compile_options(-Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -g)
add_link_options(-fsanitize=address,undefined)
enable_testing()

set(USBHID ${CMAKE_CURRENT_LIST_DIR}/../../sapp_usbhid)
add_executable(test_hid_keys test_hid_keys.c ${USBHID}/hid_keys.c)
target_include_directories(test_hid_keys PRIVATE ${USBHID}/include)
add_test(NAME test_hid_keys COMMAND test_hid_keys)

set(GFX ${CMAKE_CURRENT_LIST_DIR}/../../sapp_gfx)
add_executable(test_kbd_nav test_kbd_nav.c ${GFX}/kbd_nav.c)
target_include_directories(test_kbd_nav PRIVATE ${GFX})
add_test(NAME test_kbd_nav COMMAND test_kbd_nav)

set(SHARED ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/shared)
add_executable(test_shared test_shared.c ${SHARED}/sn_shared.c)
target_include_directories(test_shared PRIVATE ${SHARED})
add_test(NAME test_shared COMMAND test_shared)

add_executable(test_handoff test_handoff.c ${SHARED}/sn_handoff.c ${SHARED}/sn_shared.c)
target_include_directories(test_handoff PRIVATE ${SHARED})
add_test(NAME test_handoff COMMAND test_handoff)
set(MIRROR ${CMAKE_CURRENT_LIST_DIR}/../../sapp_mirror)
add_executable(test_mirror_core test_mirror_core.c ${MIRROR}/mirror_core.c)
target_include_directories(test_mirror_core PRIVATE ${MIRROR})
add_test(NAME test_mirror_core COMMAND test_mirror_core)
