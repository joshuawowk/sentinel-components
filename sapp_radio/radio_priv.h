/* sapp_radio: calls between the component's own files. */
#pragma once
#include <stdint.h>

/* Counts the connects to the C5, from 1. A change means the C5 may have restarted and dropped the
 * settings an app gave it. */
uint32_t radio_link_gen(void);
