/* sapp_radio: calls between the component's own files. */
#pragma once
#include <stdint.h>

/* Counts the connects to the C5, from 1. A change means the C5 may have restarted and dropped the
 * settings an app gave it. */
uint32_t radio_link_gen(void);

/* For the typed calls (radio_*.c): a request refused on this side before it was sent, because an
 * argument is out of range. Sets radio_err_text() to say so (skipped when the radio lock is not free
 * within a short wait) and returns SRP_ERR_BAD_PAYLOAD, so no earlier C5 reason is left in place. */
int radio_refused_here(void);

/* radio_set_mode() without the claim: for the Wi-Fi bridge (radio_wifi_netif.c), which sets the
 * Wi-Fi mode on sapp_net's behalf. */
int radio_set_mode_raw(uint8_t mode);

/* Sharing the C5 with sapp_net (sapp_radio.h): radio_share_begin() takes the share lock and is
 * true while sapp_net may drive the C5 (then call radio_share_end()); false, lock not held, once
 * the app claimed it or when sapp_net never opened the link. */
#include <stdbool.h>
bool radio_share_begin(void);
void radio_share_end(void);
