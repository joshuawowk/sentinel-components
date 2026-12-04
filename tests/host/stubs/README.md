Just enough of ESP-IDF and lwIP for `sapp_wg/wireguard/wireguard.c` to build on a PC
(test_wg_handshake.c): the types its structures name, and the log macros.

`esp_err.h` and `sdkconfig.h` also let `sapp_radio/radio_espnow.c` build for `test_srp_espnow.c`.

`esp_timer.h` and `freertos/FreeRTOS.h` let `sapp_radio/txlog.c` build for `test_txlog.c`.
