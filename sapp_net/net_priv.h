/* Between net.c (Wi-Fi, interface choice) and eth_usb.c (USB Ethernet). */
#pragma once
#include <stdbool.h>

/* eth_usb.c: Ethernet got an address (true) or lost its link or adapter (false). Posts an
 * event; net.c acts on it on the event task, in line with the Wi-Fi events. */
void net_post_eth(bool up);
