/* Host test stub (see README.md): what net_c5.c uses of sapp_radio; test_net_c5_look.c has the functions. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#define ESP_ERR_INVALID_STATE 0x103
const char *esp_err_to_name(esp_err_t e);
#define SRP_CAP_WIFI 1u
#define RADIO_USB_ANY 0xffff
typedef enum { RADIO_LINK_UART, RADIO_LINK_USB } radio_link_t;
typedef struct {
    radio_link_t link;
    uint16_t usb_vid, usb_pid;
} radio_cfg_t;
#define RADIO_CFG_DEFAULT() { .link = RADIO_LINK_UART }
esp_err_t radio_init_shared(const radio_cfg_t *cfg);
bool radio_share_lost(void);
bool radio_claimed(void);
bool radio_caps(uint32_t *caps);
bool radio_link_open(void);
void radio_on_claim(void (*cb)(void *ctx), void *ctx);
