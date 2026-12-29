/*
 * The modes and modules built into this firmware (modes.h). Add one line per mode or module,
 * under its Kconfig option, keeping each list NULL-terminated:
 *
 *     extern const c5r_mode_t c5r_mode_wifi;
extern const c5r_mode_t c5r_mode_espnow;
 *     ...
 *     #if CONFIG_C5R_MODE_WIFI
 *         &c5r_mode_wifi,
 *     #endif
 */
#include <stddef.h>
#include "sdkconfig.h"
#include "modes.h"

extern const c5r_mode_t c5r_mode_802154;
extern const c5r_mode_t c5r_mode_wifi;
extern const c5r_mode_t c5r_mode_wifi_promisc;
extern const c5r_mode_t c5r_mode_espnow;
extern const c5r_mode_t c5r_mode_fpv;
extern const c5r_mode_t c5r_mode_ble;

const c5r_mode_t *const c5r_modes[] = {
#if CONFIG_C5R_MODE_802154
    &c5r_mode_802154,
#endif
#if CONFIG_C5R_MODE_WIFI
    &c5r_mode_wifi,
#endif
#if CONFIG_C5R_MODE_WIFI_PROMISC
    &c5r_mode_wifi_promisc,
#endif
#if CONFIG_C5R_MODE_ESPNOW
    &c5r_mode_espnow,
#endif
#if CONFIG_C5R_MODE_FPV
    &c5r_mode_fpv,
#endif
#if CONFIG_C5R_MODE_BLE
    &c5r_mode_ble,
#endif
    NULL,
};

#if CONFIG_C5R_MOD_CC1101
extern const c5r_module_t c5r_mod_cc1101;
#endif
#if CONFIG_C5R_MOD_NRF24
extern const c5r_module_t c5r_mod_nrf24;
#endif

const c5r_module_t *const c5r_modules[] = {
#if CONFIG_C5R_MOD_CC1101
    &c5r_mod_cc1101,        /* before the nRF24: its probe only reads, so it is harmless on a shared CS */
#endif
#if CONFIG_C5R_MOD_NRF24
    &c5r_mod_nrf24,         /* after the CC1101: it skips its probe when the CC1101 answered on its CS */
#endif
    NULL,
};
