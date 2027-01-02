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

set(USBKBD ${CMAKE_CURRENT_LIST_DIR}/../../sapp_usbkbd)
add_executable(test_kbdrep test_kbdrep.c ${USBKBD}/kbdrep.c)
target_include_directories(test_kbdrep PRIVATE ${USBKBD})
add_test(NAME test_kbdrep COMMAND test_kbdrep)

set(GFX ${CMAKE_CURRENT_LIST_DIR}/../../sapp_gfx)
add_executable(test_kbd_nav test_kbd_nav.c ${GFX}/kbd_nav.c)
target_include_directories(test_kbd_nav PRIVATE ${GFX})
add_test(NAME test_kbd_nav COMMAND test_kbd_nav)
add_executable(test_touch_origin test_touch_origin.c)
target_include_directories(test_touch_origin PRIVATE ${GFX})
add_test(NAME test_touch_origin COMMAND test_touch_origin)
add_executable(test_vid_geom test_vid_geom.c ${GFX}/vid_geom.c)
target_include_directories(test_vid_geom PRIVATE ${GFX})
add_test(NAME test_vid_geom COMMAND test_vid_geom)

# sapp_gfx's screen lock (gfx_lock.c) on the real FreeRTOS kernel, its port for POSIX systems: who gets the lock when
# three tasks of different priorities want it. The kernel's tasks are threads that stop each other with signals, so
# without the sanitizers.
include(FetchContent)
FetchContent_Declare(freertos_kernel GIT_REPOSITORY https://github.com/FreeRTOS/FreeRTOS-Kernel.git GIT_TAG V11.1.0
                     GIT_SHALLOW TRUE SOURCE_SUBDIR none)
FetchContent_MakeAvailable(freertos_kernel)
set(RTOS ${freertos_kernel_SOURCE_DIR})
find_package(Threads REQUIRED)
add_executable(test_gfx_lock test_gfx_lock.c ${GFX}/gfx_lock.c ${RTOS}/tasks.c ${RTOS}/queue.c ${RTOS}/list.c
               ${RTOS}/portable/MemMang/heap_3.c ${RTOS}/portable/ThirdParty/GCC/Posix/port.c
               ${RTOS}/portable/ThirdParty/GCC/Posix/utils/wait_for_event.c)
target_include_directories(test_gfx_lock PRIVATE ${CMAKE_CURRENT_LIST_DIR}/gfxlock ${GFX} ${RTOS}/include
                           ${RTOS}/portable/ThirdParty/GCC/Posix ${RTOS}/portable/ThirdParty/GCC/Posix/utils)
target_compile_options(test_gfx_lock PRIVATE -fno-sanitize=all -Wno-error)
target_link_options(test_gfx_lock PRIVATE -fno-sanitize=all)
target_link_libraries(test_gfx_lock PRIVATE Threads::Threads)
add_test(NAME test_gfx_lock COMMAND test_gfx_lock)
set_tests_properties(test_gfx_lock PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)

# sapp_net's net_rpc.c, on the same kernel, around a stand-in for esp_hosted: each task gets its own answer. "without" is
# the control: unwrapped, wrong answers must show up.
add_executable(test_net_rpc test_net_rpc.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_net/net_rpc.c ${RTOS}/tasks.c ${RTOS}/queue.c
               ${RTOS}/list.c ${RTOS}/portable/MemMang/heap_3.c ${RTOS}/portable/ThirdParty/GCC/Posix/port.c
               ${RTOS}/portable/ThirdParty/GCC/Posix/utils/wait_for_event.c)
target_include_directories(test_net_rpc PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../sapp_net ${CMAKE_CURRENT_LIST_DIR}/net_rpc ${CMAKE_CURRENT_LIST_DIR}/gfxlock
                           ${RTOS}/include ${RTOS}/portable/ThirdParty/GCC/Posix ${RTOS}/portable/ThirdParty/GCC/Posix/utils)
target_compile_options(test_net_rpc PRIVATE -fno-sanitize=all -Wno-error)
target_link_options(test_net_rpc PRIVATE -fno-sanitize=all)
target_link_libraries(test_net_rpc PRIVATE Threads::Threads)
add_test(NAME test_net_rpc COMMAND test_net_rpc)
add_test(NAME test_net_rpc_control COMMAND test_net_rpc without)
set_tests_properties(test_net_rpc test_net_rpc_control PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)

set(SHARED ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/shared)
add_executable(test_shared test_shared.c ${SHARED}/sn_shared.c)
target_include_directories(test_shared PRIVATE ${SHARED})
add_test(NAME test_shared COMMAND test_shared)

# The saved networks (sn_wifilist.c), and what fits where: the sizes in docs/shared-settings.md come from its output.
add_executable(test_wifilist test_wifilist.c ${SHARED}/sn_wifilist.c ${SHARED}/sn_ipv4.c ${SHARED}/sn_shared.c)
target_include_directories(test_wifilist PRIVATE ${SHARED})
add_test(NAME test_wifilist COMMAND test_wifilist)
add_executable(test_ipv4 test_ipv4.c ${SHARED}/sn_ipv4.c)
target_include_directories(test_ipv4 PRIVATE ${SHARED})
add_test(NAME test_ipv4 COMMAND test_ipv4)
add_executable(test_time test_time.c ${SHARED}/sn_time.c)
target_include_directories(test_time PRIVATE ${SHARED})
add_test(NAME test_time COMMAND test_time)
add_executable(test_wifistore test_wifistore.c ${SHARED}/sn_wifistore.c ${SHARED}/sn_wifilist.c ${SHARED}/sn_ipv4.c ${SHARED}/sn_shared.c)
target_include_directories(test_wifistore PRIVATE ${SHARED})
add_test(NAME test_wifistore COMMAND test_wifistore)

add_executable(test_handoff test_handoff.c ${SHARED}/sn_handoff.c ${SHARED}/sn_shared.c)
target_include_directories(test_handoff PRIVATE ${SHARED})
add_test(NAME test_handoff COMMAND test_handoff)

# The ways out of an app (sapp.c, included, and handoff.c) over stubs: what stops, and what is written to flash,
# in which order. Once with fakes of the camera's and the UI's part, once without (an app without them).
set(CORE ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core)
foreach(t test_exit test_exit_plain)
    add_executable(${t} test_exit.c ${CORE}/handoff.c ${SHARED}/sn_handoff.c ${SHARED}/sn_shared.c ${SHARED}/sn_time.c)
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/exit/stub ${CORE}/include ${SHARED}
                               ${CMAKE_CURRENT_LIST_DIR}/stubs)
    add_test(NAME ${t} COMMAND ${t})
endforeach()
target_compile_definitions(test_exit PRIVATE WITH_PARTS=1)
# The camera's part of it (tab5_camera.c, included) over fakes of the video driver.
add_executable(test_camera_exit test_camera_exit.c)
target_include_directories(test_camera_exit PRIVATE ${CMAKE_CURRENT_LIST_DIR}/camera/stub ${CMAKE_CURRENT_LIST_DIR}/exit/stub
                           ${CMAKE_CURRENT_LIST_DIR}/../../tab5_camera/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_compile_options(test_camera_exit PRIVATE -Wno-unused-parameter)     # capture_task(arg)
add_test(NAME test_camera_exit COMMAND test_camera_exit)
# tab5_audio's way out (tab5_audio.c, included) while other tasks read and write.
add_executable(test_audio_stop test_audio_stop.c ${CMAKE_CURRENT_LIST_DIR}/../../tab5_audio/tone.c)
target_link_libraries(test_audio_stop PRIVATE m)
target_include_directories(test_audio_stop PRIVATE ${CMAKE_CURRENT_LIST_DIR}/audio/stub ${CMAKE_CURRENT_LIST_DIR}/../../tab5_audio/include)
target_compile_options(test_audio_stop PRIVATE -Wno-unused-parameter)
add_test(NAME test_audio_stop COMMAND test_audio_stop)
# The samples of audio_tone().
add_executable(test_audio_tone test_audio_tone.c ${CMAKE_CURRENT_LIST_DIR}/../../tab5_audio/tone.c)
target_include_directories(test_audio_tone PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../tab5_audio)
target_link_libraries(test_audio_tone PRIVATE m)
add_test(NAME test_audio_tone COMMAND test_audio_tone)
add_executable(test_cam_ccm test_cam_ccm.c)
target_link_libraries(test_cam_ccm PRIVATE m)
add_test(NAME test_cam_ccm COMMAND test_cam_ccm)

add_executable(test_webauth test_webauth.c ${SHARED}/sn_webauth.c)
target_include_directories(test_webauth PRIVATE ${SHARED})
add_test(NAME test_webauth COMMAND test_webauth)

add_executable(test_remote test_remote.c ${SHARED}/sn_remote.c ${SHARED}/sn_shared.c)
target_include_directories(test_remote PRIVATE ${SHARED})
add_test(NAME test_remote COMMAND test_remote)

set(REMOTE ${CMAKE_CURRENT_LIST_DIR}/../../sapp_remote)
add_executable(test_json_flat test_json_flat.c ${REMOTE}/json_flat.c)
target_include_directories(test_json_flat PRIVATE ${REMOTE})
add_test(NAME test_json_flat COMMAND test_json_flat)

add_executable(test_remote_feed test_remote_feed.c ${REMOTE}/remote_feed.c ${REMOTE}/json_flat.c)
target_include_directories(test_remote_feed PRIVATE ${REMOTE})
target_link_libraries(test_remote_feed PRIVATE m)
add_test(NAME test_remote_feed COMMAND test_remote_feed)

add_executable(test_remote_ask test_remote_ask.c ${REMOTE}/remote_ask.c ${REMOTE}/json_flat.c)
target_include_directories(test_remote_ask PRIVATE ${REMOTE})
add_test(NAME test_remote_ask COMMAND test_remote_ask)
# The page's side of it, where there is Node.js (the CI's machines have it).
find_program(NODE node)
if(NODE)
    add_test(NAME test_page_leave COMMAND ${NODE} ${CMAKE_CURRENT_LIST_DIR}/test_page_leave.js ${REMOTE}/page/app.js)
    add_test(NAME test_page_nets COMMAND ${NODE} ${CMAKE_CURRENT_LIST_DIR}/test_page_nets.js ${REMOTE}/page/app.js)
endif()
# And that of tools/remote_client.py.
find_program(PYTHON3 python3)
if(PYTHON3)
    add_test(NAME test_remote_client COMMAND ${PYTHON3} -B ${CMAKE_CURRENT_LIST_DIR}/test_remote_client.py)
endif()

add_executable(test_body_read test_body_read.c ${REMOTE}/body_read.c)
target_include_directories(test_body_read PRIVATE ${REMOTE})
add_test(NAME test_body_read COMMAND test_body_read)

set(NET ${CMAKE_CURRENT_LIST_DIR}/../../sapp_net)
add_executable(test_net_pick test_net_pick.c ${NET}/net_pick.c)
target_include_directories(test_net_pick PRIVATE ${NET})
add_test(NAME test_net_pick COMMAND test_net_pick)
add_executable(test_net_c5 test_net_c5.c ${NET}/net_c5_rule.c)
target_include_directories(test_net_c5 PRIVATE ${NET} ${NET}/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_net_c5 COMMAND test_net_c5)
# When the `wifi` command may say that there is no C5 (net_c5.c, included) over stubs of sapp_radio (issue 128).
add_executable(test_net_c5_look test_net_c5_look.c ${NET}/net_c5_rule.c)
target_include_directories(test_net_c5_look PRIVATE ${CMAKE_CURRENT_LIST_DIR}/net_c5/stub ${NET} ${NET}/include
                           ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_net_c5_look COMMAND test_net_c5_look)
# A fixed address on an interface (net_addr.c, included) over a model of ESP-IDF's: whose DNS servers stay, and a silent gateway.
add_executable(test_net_addr test_net_addr.c ${SHARED}/sn_ipv4.c)
target_include_directories(test_net_addr PRIVATE ${CMAKE_CURRENT_LIST_DIR}/net_addr/stub ${NET} ${SHARED} ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_net_addr COMMAND test_net_addr)
# The way out of an app (net.c, included) over stubs of ESP-IDF, esp_hosted and tab5_board: what is asked of
# the C6, in order, and that the second radio stays off the network (issue 137).
add_executable(test_net_save test_net_save.c ${NET}/net_save.c)
target_include_directories(test_net_save PRIVATE ${NET} ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_net_save COMMAND test_net_save)
add_executable(test_net_leave test_net_leave.c net/unused.c ${SHARED}/sn_time.c ${NET}/net_pick.c ${NET}/net_save.c ${SHARED}/sn_wifilist.c ${SHARED}/sn_ipv4.c ${SHARED}/sn_shared.c)
target_include_directories(test_net_leave PRIVATE ${CMAKE_CURRENT_LIST_DIR}/net/stub ${NET} ${NET}/include ${SHARED}
                           ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_compile_options(test_net_leave PRIVATE -Wno-format-truncation)   # uint32_t is unsigned long on the P4
add_test(NAME test_net_leave COMMAND test_net_leave)
# USB Ethernet (eth_usb.c, included) with made-up ECM and NCM adapters over a model of the USB host library: the
# receive hook, raw sending, the counters and the link's times.
add_executable(test_eth_usb test_eth_usb.c ${NET}/eth_proto.c)
target_include_directories(test_eth_usb PRIVATE ${CMAKE_CURRENT_LIST_DIR}/eth/stub ${NET} ${NET}/include
                           ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_eth_usb COMMAND test_eth_usb)
add_executable(test_radio_share test_radio_share.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/radio_share.c)
target_include_directories(test_radio_share PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio)
add_test(NAME test_radio_share COMMAND test_radio_share)
# Serial port or network adapter: sapp_usbserial's rule on real descriptors, and sapp_radio's search for the C5.
add_executable(test_usbser_desc test_usbser_desc.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_usbserial/usbser_desc.c
               ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/radio_share.c)
target_include_directories(test_usbser_desc PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../sapp_usbserial
                           ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio)
add_test(NAME test_usbser_desc COMMAND test_usbser_desc)
set(MIRROR ${CMAKE_CURRENT_LIST_DIR}/../../sapp_mirror)
add_executable(test_mirror_core test_mirror_core.c ${MIRROR}/mirror_core.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/authlock.c)
target_include_directories(test_mirror_core PRIVATE ${MIRROR} ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/include)
add_test(NAME test_mirror_core COMMAND test_mirror_core)

# sapp_wg: wg_core.c and the ciphers it uses; then wireguard.c's handshake against the vectors
# in wg_vectors.h (made by wg_vectors.py). stubs/ stands in for the bits of lwIP and ESP-IDF
# that wireguard.c's headers name.
set(WG ${CMAKE_CURRENT_LIST_DIR}/../../sapp_wg)
set(WG_CRYPTO ${WG}/wireguard/crypto.c ${WG}/wireguard/crypto/refc/blake2s.c ${WG}/wireguard/crypto/refc/chacha20.c
              ${WG}/wireguard/crypto/refc/chacha20poly1305.c ${WG}/wireguard/crypto/refc/poly1305-donna.c
              ${WG}/wireguard/crypto/refc/x25519.c)
# The upstream sources are not clean under -Wextra (sign comparisons, unused parameters); the
# ESP-IDF build does not make those errors either.
set_source_files_properties(${WG_CRYPTO} ${WG}/wireguard/wireguard.c PROPERTIES COMPILE_OPTIONS
                            "-Wno-sign-compare;-Wno-unused-parameter;-Wno-unused-result;-Wno-stringop-overread")
add_executable(test_wg_core test_wg_core.c ${WG}/wg_core.c ${WG_CRYPTO})
target_include_directories(test_wg_core PRIVATE ${WG} ${WG}/wireguard)
add_test(NAME test_wg_core COMMAND test_wg_core)

add_executable(test_wg_handshake test_wg_handshake.c ${WG}/wireguard/wireguard.c ${WG_CRYPTO})
target_include_directories(test_wg_handshake PRIVATE ${WG}/wireguard ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_compile_definitions(test_wg_handshake PRIVATE CONFIG_WIREGUARD_MAX_SRC_IPS=8)
add_test(NAME test_wg_handshake COMMAND test_wg_handshake)

# sapp_espflash: the plain-C parts of the flasher (image rules, flasher_args.json, reset sequences,
# baud steps, progress, monitor filter, MD5, deflate). Its tests keep their own t.h (espflash/).
set(EF ${CMAKE_CURRENT_LIST_DIR}/../../sapp_espflash)
set(EF_INC ${CMAKE_CURRENT_LIST_DIR}/espflash ${EF} ${EF}/include/espflash)
foreach(t md5 resetseq imgrules dfl)
  add_executable(test_ef_${t} espflash/test_${t}.c ${EF}/${t}.c)
  target_include_directories(test_ef_${t} PRIVATE ${EF_INC})
  add_test(NAME test_ef_${t} COMMAND test_ef_${t})
endforeach()
add_executable(test_ef_progress espflash/test_progress.c ${EF}/progress.c ${EF}/baud.c ${EF}/resetseq.c ${EF}/monfilter.c)
target_include_directories(test_ef_progress PRIVATE ${EF_INC})
add_test(NAME test_ef_progress COMMAND test_ef_progress)
add_executable(test_ef_fargs espflash/test_fargs.c ${EF}/fargs.c ${EF}/imgrules.c)
target_include_directories(test_ef_fargs PRIVATE ${EF_INC})
add_test(NAME test_ef_fargs COMMAND test_ef_fargs)

set(SRP ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/shared)
set(C5SVC ${CMAKE_CURRENT_LIST_DIR}/../../firmware/c5_radio/main)
add_executable(test_srp test_srp.c ${SRP}/srp.c ${SRP}/srp_msg.c)
target_include_directories(test_srp PRIVATE ${SRP})
add_test(NAME test_srp COMMAND test_srp)

add_executable(test_radio_link test_radio_link.c ${SRP}/srp.c ${SRP}/srp_msg.c ${SRP}/srp_client.c ${C5SVC}/svc.c)
target_include_directories(test_radio_link PRIVATE ${SRP} ${C5SVC})
add_test(NAME test_radio_link COMMAND test_radio_link)
add_executable(test_c5_modes test_c5_modes.c ${SRP}/srp.c ${SRP}/srp_msg.c ${C5SVC}/svc.c ${C5SVC}/modes.c)
target_include_directories(test_c5_modes PRIVATE ${SRP} ${C5SVC})
add_test(NAME test_c5_modes COMMAND test_c5_modes)
add_executable(test_srp_154 test_srp_154.c ${SRP}/srp_154.c)
target_include_directories(test_srp_154 PRIVATE ${SRP})
add_test(NAME test_srp_154 COMMAND test_srp_154)
add_executable(test_srp_wifi test_srp_wifi.c ${SRP}/srp.c ${SRP}/srp_wifi.c)
target_include_directories(test_srp_wifi PRIVATE ${SRP})
add_test(NAME test_srp_wifi COMMAND test_srp_wifi)
# Wi-Fi promiscuous mode: the shared codecs and the Tab5's typed calls (radio_wifi_promisc.c, over a fake radio_call()).
add_executable(test_srp_wifi_promisc test_srp_wifi_promisc.c ${SRP}/srp.c ${SRP}/srp_wifi_promisc.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/radio_wifi_promisc.c)
target_include_directories(test_srp_wifi_promisc PRIVATE ${SRP} ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/include ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_srp_wifi_promisc COMMAND test_srp_wifi_promisc)

# sapp_radio's transmit log, writing its CSV under the build directory.
add_executable(test_txlog test_txlog.c ${SRP}/../txlog.c ${SRP}/srp_msg.c)
target_include_directories(test_txlog PRIVATE ${SRP} ${SRP}/.. ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core/include
                           ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_compile_definitions(test_txlog PRIVATE CONFIG_SAPP_RADIO_TXLOG_DIR="${CMAKE_CURRENT_BINARY_DIR}/txlog")
add_test(NAME test_txlog COMMAND test_txlog)

add_executable(test_cc1101 test_cc1101.c ${SRP}/srp.c ${SRP}/srp_msg.c ${SRP}/srp_cc1101.c)
target_include_directories(test_cc1101 PRIVATE ${SRP})
add_test(NAME test_cc1101 COMMAND test_cc1101)
# sapp_rfdec: the decoders for 433/315 MHz remotes and sensors (plain C).
set(RFDEC ${CMAKE_CURRENT_LIST_DIR}/../../sapp_rfdec)
add_executable(test_rfdec test_rfdec.c ${RFDEC}/rfdec.c)
target_include_directories(test_rfdec PRIVATE ${RFDEC}/include)
add_test(NAME test_rfdec COMMAND test_rfdec)

# sapp_bitdec: FSK/NRZ bitstream decoders (POCSAG) and shared bit helpers (plain C).
set(BITDEC ${CMAKE_CURRENT_LIST_DIR}/../../sapp_bitdec)
add_executable(test_bitdec test_bitdec.c ${BITDEC}/bitdec.c)
target_include_directories(test_bitdec PRIVATE ${BITDEC}/include)
add_test(NAME test_bitdec COMMAND test_bitdec)

# sapp_ethdec: Ethernet frame decoders, link statistics and PCAP files (plain C).
set(ETHDEC ${CMAKE_CURRENT_LIST_DIR}/../../sapp_ethdec)
add_executable(test_ethdec test_ethdec.c ${ETHDEC}/ethd_frame.c ${ETHDEC}/ethd_l2.c ${ETHDEC}/ethd_l3.c
               ${ETHDEC}/ethd_text.c ${ETHDEC}/ethd_stats.c ${ETHDEC}/ethd_pcap.c)
target_include_directories(test_ethdec PRIVATE ${ETHDEC}/include ${ETHDEC})
add_test(NAME test_ethdec COMMAND test_ethdec)

add_executable(test_nrf24 test_nrf24.c ${SRP}/srp.c ${SRP}/srp_msg.c ${SRP}/srp_nrf24.c)
target_include_directories(test_nrf24 PRIVATE ${SRP})
add_test(NAME test_nrf24 COMMAND test_nrf24)

# ESP-NOW mode: the shared codecs and the Tab5's typed calls (radio_espnow.c, over a fake radio_call()).
add_executable(test_srp_espnow test_srp_espnow.c ${SRP}/srp_espnow.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/radio_espnow.c)
target_include_directories(test_srp_espnow PRIVATE ${SRP} ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/include ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_srp_espnow COMMAND test_srp_espnow)

# FPV receive mode: the air format, FEC (checked against zfec vectors), receiver and sequencer;
# then the SRP codecs and the Tab5's typed calls (radio_fpv.c, over a fake radio_call()).
add_executable(test_fpv_air test_fpv_air.c ${SRP}/fpv_air.c)
target_include_directories(test_fpv_air PRIVATE ${SRP})
add_test(NAME test_fpv_air COMMAND test_fpv_air)
add_executable(test_srp_fpv test_srp_fpv.c ${SRP}/srp_fpv.c ${SRP}/fpv_air.c ${SRP}/srp_msg.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/radio_fpv.c)
target_include_directories(test_srp_fpv PRIVATE ${SRP} ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/include ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_srp_fpv COMMAND test_srp_fpv)
# BLE mode: the shared codecs and helpers, and the Tab5's typed calls (radio_ble.c, over a fake radio_call()).
add_executable(test_srp_ble test_srp_ble.c ${SRP}/srp_ble.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/radio_ble.c)
target_include_directories(test_srp_ble PRIVATE ${SRP} ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/include ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_srp_ble COMMAND test_srp_ble)
# The C5's side of a GATT discovery (mode_ble.c, included) over a fake NimBLE: the order of the events (issue 173).
add_executable(test_ble_disc test_ble_disc.c ${SRP}/srp_ble.c)
target_include_directories(test_ble_disc PRIVATE ${CMAKE_CURRENT_LIST_DIR}/ble/stub ${SRP} ${C5SVC} ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_ble_disc COMMAND test_ble_disc)

# Zigbee mode: the shared codecs and the Tab5's typed calls (radio_zigbee.c, over a fake radio_call()).
add_executable(test_srp_zigbee test_srp_zigbee.c ${SRP}/srp_zigbee.c ${SRP}/srp_msg.c ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/radio_zigbee.c)
target_include_directories(test_srp_zigbee PRIVATE ${SRP} ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio/include ${CMAKE_CURRENT_LIST_DIR}/../../sapp_radio ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_srp_zigbee COMMAND test_srp_zigbee)

# sapp_scan: the C API over zxing-cpp, reading codes drawn from scan/scan_vectors.h (made by
# scan/scan_vectors.py). zxing-cpp builds as on the Tab5: readers only, C++20; its own warnings
# are not errors here either.
enable_language(CXX)
set(CMAKE_CXX_STANDARD 20)
set(SCAN ${CMAKE_CURRENT_LIST_DIR}/../../sapp_scan)
set(ZXING_READERS ON CACHE BOOL "" FORCE)
set(ZXING_WRITERS OFF CACHE STRING "" FORCE)
set(ZXING_C_API OFF CACHE BOOL "" FORCE)
set(ZXING_ENABLE_UNICODE OFF CACHE BOOL "" FORCE)
set(ZXING_ENABLE_MAXICODE OFF CACHE BOOL "" FORCE)
set(ZXING_DISABLE_PCH ON CACHE BOOL "" FORCE)
foreach(f 1D AZTEC DATAMATRIX PDF417 QRCODE)
  set(ZXING_ENABLE_${f} ON CACHE BOOL "" FORCE)
endforeach()
add_subdirectory(${SCAN}/zxing-cpp/core ${CMAKE_CURRENT_BINARY_DIR}/zxing EXCLUDE_FROM_ALL)
target_compile_options(ZXing PRIVATE -Wno-error)
add_executable(test_scan scan/test_scan.c ${SCAN}/scan.cpp)
target_include_directories(test_scan PRIVATE ${SCAN}/include ${CMAKE_CURRENT_LIST_DIR}/scan/stub)
target_link_libraries(test_scan PRIVATE ZXing)
add_test(NAME test_scan COMMAND test_scan)
# QR codes as a camera sees them, and broken ones (sapp_qrscan reads with these settings); texts cut at 512 bytes too.
foreach(t test_qr_pictures fuzz_qr)
    add_executable(${t} scan/${t}.c ${SCAN}/scan.cpp)
    target_compile_definitions(${t} PRIVATE CONFIG_SAPP_SCAN_TEXT_MAX=2960)
endforeach()
add_executable(test_qr_short scan/test_qr_pictures.c ${SCAN}/scan.cpp)
foreach(t test_qr_pictures fuzz_qr test_qr_short)
    target_sources(${t} PRIVATE ${SCAN}/../sapp_qrscan/qr_pix.c)
    target_include_directories(${t} PRIVATE ${SCAN}/include ${CMAKE_CURRENT_LIST_DIR}/scan/stub)
    target_link_libraries(${t} PRIVATE ZXing m)
    target_compile_options(${t} PRIVATE -O1 -Wno-unused-function)
endforeach()
add_test(NAME test_qr_pictures COMMAND test_qr_pictures)
add_test(NAME test_qr_short COMMAND test_qr_short)
add_test(NAME fuzz_qr COMMAND fuzz_qr 400)

# The same with the app's `new` and `delete` of CONFIG_SAPP_SCAN_WIPE, and what they leave behind.
add_executable(test_scan_wipe scan/test_scan.c scan/wipe_check.cpp ${SCAN}/scan.cpp ${SCAN}/wipe.cpp)
target_include_directories(test_scan_wipe PRIVATE ${SCAN}/include ${CMAKE_CURRENT_LIST_DIR}/scan/stub)
target_link_libraries(test_scan_wipe PRIVATE ZXing)
target_link_options(test_scan_wipe PRIVATE -Wl,--wrap=free)
add_test(NAME test_scan_wipe COMMAND test_scan_wipe)

# sapp_core's SD card settings import (sdcfg.c) with the settings store stubbed.
set(CORE ${CMAKE_CURRENT_LIST_DIR}/../../sapp_core)
add_executable(test_sdcfg test_sdcfg.c ${CORE}/sdcfg.c)
target_include_directories(test_sdcfg PRIVATE ${CORE}/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_sdcfg COMMAND test_sdcfg)

# sapp_core's settings store (settings.c) against a fake of the nvs calls: cfg_erase() of an
# absent key is ESP_OK. The cfg/stub headers come first, so their esp_err.h wins.
add_executable(test_cfg_erase test_cfg_erase.c ${CORE}/settings.c ${SHARED}/sn_shared.c ${SHARED}/sn_wifilist.c ${SHARED}/sn_ipv4.c)
target_include_directories(test_cfg_erase PRIVATE ${CMAKE_CURRENT_LIST_DIR}/cfg/stub ${CORE}/include ${SHARED} ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_cfg_erase COMMAND test_cfg_erase)

# A settings value longer than the caller's buffer is told from an absent key (issue 115).
add_executable(test_cfg_long test_cfg_long.c ${CORE}/settings.c ${SHARED}/sn_shared.c ${SHARED}/sn_wifilist.c ${SHARED}/sn_ipv4.c)
target_include_directories(test_cfg_long PRIVATE ${CMAKE_CURRENT_LIST_DIR}/cfg/stub ${CORE}/include ${SHARED} ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_cfg_long COMMAND test_cfg_long)

# sapp_core's app password (auth.c, with authlock.c) against a fake of cfg_get_str/cfg_set_str:
# with NVS writes failing, every call returns the same password (issue 84).
add_executable(test_auth test_auth.c ${CORE}/auth.c ${CORE}/authlock.c)
target_include_directories(test_auth PRIVATE ${CORE}/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_auth COMMAND test_auth)

# Random numbers for keys: the generator against NIST's example, and how sapp_core seeds and shares it (random.c) over a fake chip.
add_executable(test_random test_random.c ${CORE}/random.c ${SHARED}/sn_drbg.c ${SHARED}/sn_webauth.c)
target_include_directories(test_random PRIVATE ${CMAKE_CURRENT_LIST_DIR}/random/stub ${CORE}/include ${SHARED} ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_link_libraries(test_random PRIVATE pthread)
add_test(NAME test_random COMMAND test_random)

# sapp_core's console (console.c, included) over a fake USB-Serial-JTAG driver: replies while the port
# looks unconnected for a moment, a host that goes away, and the "bytes=N crc=HEX" end line (issue 133).
add_executable(test_console test_console.c)
target_include_directories(test_console PRIVATE ${CMAKE_CURRENT_LIST_DIR}/console/stub ${CORE}/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_console COMMAND test_console)

# sapp_gfx's Sentinel theme (theme.c) on LVGL 9.4.0 built for the PC: renders a gallery of every
# styled widget in every state to a PNG (build folder, and THEME_GALLERY_DIR when set) and checks the
# contrast pairs, shadows, checked colours and focus. LVGL is fetched, not added as a subproject
# (SOURCE_SUBDIR points at nothing), and compiled here without warnings: they are LVGL's, not ours.
# theme.c and the test keep -Wall -Wextra -Werror.
include(FetchContent)
FetchContent_Declare(lvgl GIT_REPOSITORY https://github.com/lvgl/lvgl.git GIT_TAG v9.4.0 GIT_SHALLOW TRUE
                     SOURCE_SUBDIR no-cmake-project-here)
FetchContent_MakeAvailable(lvgl)
file(GLOB_RECURSE LVGL_SRC CONFIGURE_DEPENDS ${lvgl_SOURCE_DIR}/src/*.c)
add_library(lvgl_host STATIC ${LVGL_SRC})
target_include_directories(lvgl_host PUBLIC ${lvgl_SOURCE_DIR} ${lvgl_SOURCE_DIR}/src)
target_compile_definitions(lvgl_host PUBLIC LV_CONF_PATH="${CMAKE_CURRENT_LIST_DIR}/theme/lv_conf.h")
# UBSan stays on for theme.c and the test; LVGL itself shifts negative values (lv_roller.c) and the like.
target_compile_options(lvgl_host PRIVATE -w -fno-sanitize=undefined)
# A failed LVGL assertion ends the test, as it ends an app, instead of looping forever: the same call as in
# sapp_gfx/CMakeLists.txt, with ESP-IDF's __assert_func() replaced by one that prints and aborts.
include(${GFX}/lvgl_assert.cmake)
sapp_gfx_lvgl_assert(lvgl_host)
target_sources(lvgl_host PRIVATE theme/assert_func.c)
add_executable(test_lvgl_assert test_lvgl_assert.c)
target_link_libraries(test_lvgl_assert PRIVATE lvgl_host m)
add_test(NAME test_lvgl_assert COMMAND test_lvgl_assert)

# return_btn.c too, with gfx_kbd_mark_escape() and sapp_return_to_launcher() stubbed in the test.
add_executable(test_theme test_theme.c ${GFX}/theme.c ${GFX}/return_btn.c)
# The web pages' tokens too: sapp_core/include/sn_web_style.h and the two pages of this repo.
target_include_directories(test_theme PRIVATE ${GFX}/include ${CORE}/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_compile_definitions(test_theme PRIVATE
    WEB_REMOTE_CSS="${CMAKE_CURRENT_LIST_DIR}/../../sapp_remote/page/app.css"
    WEB_MIRROR_HTML="${CMAKE_CURRENT_LIST_DIR}/../../sapp_mirror/page.html")
target_link_libraries(test_theme PRIVATE lvgl_host m)
add_test(NAME test_theme COMMAND test_theme WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

# sapp_gfx's private places in screenshots, and the 48 px font of digits beside LVGL's whole one.
add_executable(test_private test_private.c ${GFX}/private.c)
target_include_directories(test_private PRIVATE ${GFX} ${GFX}/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_link_libraries(test_private PRIVATE lvgl_host m)
add_test(NAME test_private COMMAND test_private)
# sapp_qrscan's scan, with threads for its tasks and a made-up camera and decoder: ended at any moment.
find_package(Threads REQUIRED)
set(QRSCAN ${CMAKE_CURRENT_LIST_DIR}/../../sapp_qrscan)
add_executable(test_qrscan test_qrscan.c ${QRSCAN}/qr_pix.c ${GFX}/theme.c)
target_include_directories(test_qrscan PRIVATE ${CMAKE_CURRENT_LIST_DIR}/qrscan/stub ${QRSCAN} ${QRSCAN}/include ${SCAN}/include ${GFX}/include
    ${CMAKE_CURRENT_LIST_DIR}/../../tab5_camera/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_link_libraries(test_qrscan PRIVATE lvgl_host Threads::Threads m)
add_test(NAME test_qrscan COMMAND test_qrscan)
get_target_property(lvgl_src lvgl_host SOURCES)
list(FILTER lvgl_src INCLUDE REGEX "/lv_font_montserrat_48\\.c$")
add_executable(test_digits test_digits.c ${GFX}/font_digits_48.c)
if(NOT lvgl_src)
    message(FATAL_ERROR "no lv_font_montserrat_48.c in lvgl_host")
endif()
target_link_libraries(test_digits PRIVATE lvgl_host m)
add_test(NAME test_digits COMMAND test_digits)

# sapp_gfx's keyboard focus group (kbd.c, included to reach sync_group()) over LVGL and theme.c, with the
# board, the console and FreeRTOS queues stubbed (kbd/stub, and fakes in the test). return_btn.c too:
# Esc and a tap press the Return to Sentinel button.
add_executable(test_kbd_sync test_kbd_sync.c ${GFX}/theme.c ${GFX}/kbd_nav.c ${GFX}/return_btn.c)
target_include_directories(test_kbd_sync PRIVATE ${CMAKE_CURRENT_LIST_DIR}/kbd/stub ${GFX} ${GFX}/include ${CORE}/include
                           ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_link_libraries(test_kbd_sync PRIVATE lvgl_host m)
target_link_options(test_kbd_sync PRIVATE -Wl,--wrap=lv_obj_add_flag -Wl,--wrap=lv_obj_set_flag)   # as sapp_gfx/CMakeLists.txt
add_test(NAME test_kbd_sync COMMAND test_kbd_sync)

# sapp_gfx's way out of a full-screen view (fullscreen.c) over the real kbd.c (included, as above), theme.c,
# return_btn.c and LVGL: Esc, taps, other keys and the 3 s timeout.
add_executable(test_fullscreen test_fullscreen.c ${GFX}/fullscreen.c ${GFX}/theme.c ${GFX}/kbd_nav.c ${GFX}/return_btn.c)
target_include_directories(test_fullscreen PRIVATE ${CMAKE_CURRENT_LIST_DIR}/kbd/stub ${GFX} ${GFX}/include ${CORE}/include
                           ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_link_libraries(test_fullscreen PRIVATE lvgl_host m)
add_test(NAME test_fullscreen COMMAND test_fullscreen)

# Web control's server (remote.c, included) over a fake one: every address that could end or replace the running app.
add_executable(test_remote_http test_remote_http.c ${REMOTE}/remote_ask.c ${REMOTE}/json_flat.c ${REMOTE}/body_read.c ${REMOTE}/remote_feed.c
               ${SHARED}/sn_webauth.c ${SHARED}/sn_remote.c ${SHARED}/sn_shared.c)
target_include_directories(test_remote_http PRIVATE ${CMAKE_CURRENT_LIST_DIR}/remote/http ${REMOTE} ${REMOTE}/include ${GFX}/include ${CORE}/include
                           ${SHARED} ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_link_libraries(test_remote_http PRIVATE lvgl_host m)
add_test(NAME test_remote_http COMMAND test_remote_http)

# The wait for the client's confirmation before the app leaves (leave_wait.c) over a fake lwIP and clock.
add_executable(test_leave_wait test_leave_wait.c ${REMOTE}/leave_wait.c)
target_include_directories(test_leave_wait PRIVATE ${CMAKE_CURRENT_LIST_DIR}/remote/wait ${REMOTE})
add_test(NAME test_leave_wait COMMAND test_leave_wait)

# sapp_remote's "Remote" sign and settings panel (remote_badge.c, remote_panel.c) over the real kbd.c (included, as above) and LVGL: which
# layer it is on, what it leaves alone, and the rows it asks the video window for.
add_executable(test_remote_badge test_remote_badge.c ${REMOTE}/remote_badge.c ${REMOTE}/remote_panel.c ${GFX}/theme.c ${GFX}/kbd_nav.c ${GFX}/return_btn.c)
target_include_directories(test_remote_badge PRIVATE ${CMAKE_CURRENT_LIST_DIR}/kbd/stub ${CMAKE_CURRENT_LIST_DIR}/remote/stub ${REMOTE} ${REMOTE}/include ${GFX} ${GFX}/include
                           ${CORE}/include ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_link_libraries(test_remote_badge PRIVATE lvgl_host m)
add_test(NAME test_remote_badge COMMAND test_remote_badge)

# The SD card's side of tab5_board: a stuck SDMMC controller and the last transfer before a restart (sd_bus.c, with
# ESP-IDF 6's and 5's wrappers), and a card left in the middle of a write over SPI (sd_wake.c).
foreach(v 5 6)
    add_executable(test_sd_bus_idf${v} test_sd_bus.c)
    target_include_directories(test_sd_bus_idf${v} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/sdbus/stub ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board)
    target_compile_definitions(test_sd_bus_idf${v} PRIVATE "ESP_IDF_VERSION=(${v} << 16)")
    add_test(NAME test_sd_bus_idf${v} COMMAND test_sd_bus_idf${v})
endforeach()
add_executable(test_sd_wake test_sd_wake.c ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/sd_wake.c)
add_test(NAME test_sd_wake COMMAND test_sd_wake)
# What is on a card, and formatting it as FAT32 (sd_fat32.c).
add_executable(test_sd_fat32 test_sd_fat32.c ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/sd_fat32.c)
target_include_directories(test_sd_fat32 PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/include)
add_test(NAME test_sd_fat32 COMMAND test_sd_fat32)
# The checks between a card that somebody agreed to erase and the first write to it (sd_format.c).
add_executable(test_sd_format test_sd_format.c ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/sd_format.c
               ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/sd_fat32.c)
target_include_directories(test_sd_format PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/include)
add_test(NAME test_sd_format COMMAND test_sd_format)
# The card itself (sd.c, included) over stand-ins for ESP-IDF: each header that it asks for is sd/stub/idf.h.
set(SD_STUB ${CMAKE_CURRENT_BINARY_DIR}/sd_stub)
foreach(h freertos/FreeRTOS freertos/semphr freertos/task driver/gpio driver/sdmmc_host driver/sdspi_host driver/spi_common driver/spi_master
        driver/i2c_master esp_err esp_heap_caps esp_log esp_vfs_fat esp_rom_sys diskio_impl diskio_sdmmc sd_pwr_ctrl_by_on_chip_ldo sdmmc_cmd)
    file(WRITE ${SD_STUB}/${h}.h "#include \"${CMAKE_CURRENT_LIST_DIR}/sd/stub/idf.h\"\n")
endforeach()
add_executable(test_sd test_sd.c ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/sd_format.c ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/sd_fat32.c)
target_include_directories(test_sd PRIVATE ${SD_STUB} ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/include)
add_test(NAME test_sd COMMAND test_sd)
# Block transfers of the card made again, and a failed write that stays failed (sd_retry.h).
# The second time as before ESP-IDF 6, without waiting for memory.
foreach(ms 2000 0)
    add_executable(test_sd_retry_${ms} test_sd_retry.c)
    target_compile_definitions(test_sd_retry_${ms} PRIVATE SD_RETRY_MS=${ms})
    target_include_directories(test_sd_retry_${ms} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board)
    add_test(NAME test_sd_retry_${ms} COMMAND test_sd_retry_${ms})
endforeach()
# The crypto block's clock at an early reset (crypto_clock.c, included; ESP-IDF 6 only).
add_executable(test_crypto_clock test_crypto_clock.c)
target_include_directories(test_crypto_clock PRIVATE ${CMAKE_CURRENT_LIST_DIR}/cryptoclock)
add_test(NAME test_crypto_clock COMMAND test_crypto_clock)
# The one shutdown handler these components share (shutdown.c), over a copy of ESP-IDF's table of five.
add_executable(test_bus_quiet test_bus_quiet.c)
target_include_directories(test_bus_quiet PRIVATE ${CMAKE_CURRENT_LIST_DIR}/exit/stub)
add_test(NAME test_bus_quiet COMMAND test_bus_quiet)

add_executable(test_shutdown test_shutdown.c)
target_include_directories(test_shutdown PRIVATE ${CMAKE_CURRENT_LIST_DIR}/sdbus/stub)
add_test(NAME test_shutdown COMMAND test_shutdown)

# The touch controller's side of it (touch_io.c): a corrupt number of touch slots, and a controller that does not answer.
add_executable(test_touch_io test_touch_io.c ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/touch_io.c)
target_include_directories(test_touch_io PRIVATE ${CMAKE_CURRENT_LIST_DIR}/touch/stub ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board
                           ${CMAKE_CURRENT_LIST_DIR}/stubs)
add_test(NAME test_touch_io COMMAND test_touch_io)

# usb_host_uvc's control requests (uvc_host.c, included) to a camera that answers late or never, over a model of the
# USB host library. The driver is Espressif's, not clean under -Wextra.
set(UVC ${CMAKE_CURRENT_LIST_DIR}/../../usb_host_uvc)
add_executable(test_uvc_ctrl test_uvc_ctrl.c)
target_include_directories(test_uvc_ctrl PRIVATE ${CMAKE_CURRENT_LIST_DIR}/uvc/stub ${CMAKE_CURRENT_LIST_DIR}/stubs
                           ${UVC}/include ${UVC}/include/esp_private ${UVC}/private_include)
target_compile_options(test_uvc_ctrl PRIVATE -Wno-sign-compare -Wno-unused-parameter)
add_test(NAME test_uvc_ctrl COMMAND test_uvc_ctrl)

# sapp_thread's plain-C layers: HDLC-lite and FCS, the Spinel start check, the dataset TLV codec.
set(THREAD ${CMAKE_CURRENT_LIST_DIR}/../../sapp_thread)
add_executable(test_thread test_thread.c ${THREAD}/spinel_link.c ${THREAD}/thread_codec.c)
target_include_directories(test_thread PRIVATE ${THREAD})
add_test(NAME test_thread COMMAND test_thread)

# sapp_netui's shared Wi-Fi screen (netui_wifi.c, included) over the real kbd.c (included), theme.c and LVGL,
# with sapp_net and the worker task faked in the test.
set(NET ${CMAKE_CURRENT_LIST_DIR}/../../sapp_net)
add_executable(test_netui test_netui.c ${GFX}/theme.c ${GFX}/kbd_nav.c ${GFX}/return_btn.c)
target_include_directories(test_netui PRIVATE ${CMAKE_CURRENT_LIST_DIR}/netui/stub ${CMAKE_CURRENT_LIST_DIR}/kbd/stub
                           ${GFX} ${GFX}/include ${CORE}/include ${NET}/include
                           ${CMAKE_CURRENT_LIST_DIR}/../../sapp_netui/include
                           ${CMAKE_CURRENT_LIST_DIR}/../../tab5_board/include ${CMAKE_CURRENT_LIST_DIR}/stubs)
target_link_libraries(test_netui PRIVATE lvgl_host m)
target_link_options(test_netui PRIVATE -Wl,--wrap=lv_obj_add_flag -Wl,--wrap=lv_obj_set_flag)   # as sapp_gfx/CMakeLists.txt
add_test(NAME test_netui COMMAND test_netui)

# sapp_gecko: the .gbl parser, the bootloader's menu and the XMODEM-CRC sender; then the whole update
# over a pseudo-terminal against a simulated bootloader (gecko/sim_gecko.py).
set(GECKO ${CMAKE_CURRENT_LIST_DIR}/../../sapp_gecko)
set(GECKO_SRCS ${GECKO}/gbl.c ${GECKO}/menu.c ${GECKO}/xmodem.c ${GECKO}/job.c)
foreach(t gbl menu xmodem job e2e)
  add_executable(test_gecko_${t} gecko/test_${t}.c ${GECKO_SRCS})
  target_include_directories(test_gecko_${t} PRIVATE ${GECKO}/include)
endforeach()
target_compile_definitions(test_gecko_e2e PRIVATE _DEFAULT_SOURCE)
foreach(t gbl menu xmodem job)
  add_test(NAME test_gecko_${t} COMMAND test_gecko_${t})
endforeach()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME test_gecko_e2e COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_LIST_DIR}/gecko/run_e2e.py
         $<TARGET_FILE:test_gecko_e2e>)
