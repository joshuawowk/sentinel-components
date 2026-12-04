/* Between radio_wifi.c (events) and radio_wifi_netif.c (the bridge interface). */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "srp_wifi.h"

/* On the link task, before the app's callbacks; return at once while the interface is not
 * started. */
void radio_wifi_netif_on_state(const srp_wifi_status_t *st);
void radio_wifi_netif_on_data(const uint8_t *frame, size_t len);
