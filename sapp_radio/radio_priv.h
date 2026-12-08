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
