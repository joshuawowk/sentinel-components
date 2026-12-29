/* The modes and modules built into the Zigbee image (modes.h): the Zigbee mode, no SPI modules. */
#include <stddef.h>
#include "sdkconfig.h"
#include "modes.h"

extern const c5r_mode_t c5r_mode_zigbee;

const c5r_mode_t *const c5r_modes[] = {
#if CONFIG_C5R_MODE_ZIGBEE
    &c5r_mode_zigbee,
#endif
    NULL,
};

const c5r_module_t *const c5r_modules[] = {
    NULL,
};
