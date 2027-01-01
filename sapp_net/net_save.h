/* The app's own network in its settings (wifi_ssid, wifi_pass), beside the one the launcher shares. */
#pragma once
#include <stdbool.h>
#include <stddef.h>

/* Save a network as the app's own. A power cut on the way leaves the old one, the new one, or none of its own: then the
 * launcher's is joined. Never a name with the other's password. */
bool net_own_save(const char *ssid, const char *pass);

/* The password that goes with the network in wifi_ssid: the launcher's with the launcher's network only, never with one the
 * app saved itself, and the reverse. "" when there is none. */
void net_own_pass(char *pass, size_t n);
