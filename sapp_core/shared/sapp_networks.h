/* The launcher's saved Wi-Fi networks, for sapp_net (settings.c). Between components only: apps use sapp_net.h. */
#pragma once
#include "sn_wifilist.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The networks the launcher shares, the one it used last first; l is empty under a launcher from before the list, with
 * sharing off, and without the launcher. Reads flash. The caller wipes l (sn_wifilist_wipe). Returns their number. */
int sapp_networks_get(sn_wifilist_t *l);

#ifdef __cplusplus
}
#endif
