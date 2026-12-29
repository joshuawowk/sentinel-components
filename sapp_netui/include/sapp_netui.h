/*
 * sapp_netui: the shared Wi-Fi screen, for apps that let the user pick and join a network on the
 * Tab5 itself (the launcher's shared network needs no screen in the app).
 *
 *   netui_wifi_open(NULL);         // from the UI task or with gfx_lock() held
 *
 * A full-screen view on lv_layer_top() in the shared theme (sapp_gfx): a header with Scan and Back
 * (Back is marked for Esc), a card for the network in use and a list of the networks in reach.
 *   - The list comes from net_scan(): both radios when the app has the C5 (sapp_net.h, "The C5
 *     without app code"), so 5 GHz-only networks show; each row gives the band, the signal and
 *     whether the network is saved. A tap joins an open network, or asks for the password in a
 *     dialog (the on-screen keyboard, or the Tab5 Keyboard). The password is hidden each time the
 *     dialog opens, with "Show password" beside the field, and the console's `kbd` never prints it.
 *   - With the keyboard, a new scan keeps the focus on the same network, else it goes to Scan.
 *   - The card shows the network, its state and address, the link of the radio that carries it
 *     (net_wifi_link(): radio, band, channel, PHY, signal), and Forget.
 *   - With the C5 built in, the card has "Wi-Fi radio: Auto, C6, C5" for the network
 *     (net_wifi_set_pick()), and the password dialog has the same choice for a new network. When
 *     the C5 cannot carry Wi-Fi, one line says why (net_c5_state_text()) and C5 is not offered
 *     (a network already pinned to C5 keeps the choice, so it can be changed back). An app
 *     without the C5 shows no radio choice.
 * Scanning and joining block for seconds, so they run on a worker task; the view never waits
 * for them. Closing (Back, Esc, netui_wifi_close()) never waits either.
 *
 * Needs sapp_gfx (v0.29.0 or later helpers) and sapp_net. RAM: the view's objects while it is
 * open, one 6 KB worker task while a scan or join runs.
 */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* Called on the UI task after the view closed (Back, Esc or netui_wifi_close()). */
    void (*on_close)(void *ctx);
    void *ctx;
} netui_wifi_cfg_t;

/* Open the view (once; a second call while it is open does nothing). cfg may be NULL. */
void netui_wifi_open(const netui_wifi_cfg_t *cfg);
bool netui_wifi_is_open(void);
/* Close it, as Back does. */
void netui_wifi_close(void);

#ifdef __cplusplus
}
#endif
