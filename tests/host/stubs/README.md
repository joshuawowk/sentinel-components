Just enough of ESP-IDF and lwIP for `sapp_wg/wireguard/wireguard.c` to build on a PC
(test_wg_handshake.c): the types its structures name, and the log macros.

`esp_err.h` and `sdkconfig.h` also let `sapp_radio/radio_espnow.c` build for `test_srp_espnow.c`.

`esp_err.h` also lets `sapp_gfx/return_btn.c` (through `gfx.h` and `sapp.h`) build for `test_theme.c`.

`esp_timer.h` and `freertos/FreeRTOS.h` let `sapp_radio/txlog.c` build for `test_txlog.c`.

`esp_log.h` also serves `test_exit.c` and `test_camera_exit.c`; the rest of their stubs is in `exit/stub/` and
`camera/stub/`.
