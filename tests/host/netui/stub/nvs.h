/* Host test stub for test_netui.c: the error codes netui_wifi.c names. */
#pragma once
#include "esp_err.h"
#define ESP_ERR_NVS_INVALID_STATE 0x1110
#ifndef ESP_ERR_INVALID_STATE
#define ESP_ERR_INVALID_STATE 0x103
#endif
#ifndef ESP_ERR_NOT_FOUND
#define ESP_ERR_NOT_FOUND 0x105
#endif
