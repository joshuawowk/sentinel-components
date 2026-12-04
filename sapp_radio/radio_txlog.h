/* sapp_radio: the transmit log, inside the component (sapp_radio.h, "Transmit log"). */
#pragma once
#include <stdint.h>

#define TXLOG_DBM_UNKNOWN INT16_MIN       /* not known: "-" */
#define TXLOG_DBM_MIN     (INT16_MIN + 1) /* the chip's minimum output (SRP_CC_TX_MIN): "min" */

/* A transmit the C5 accepted: `packets` packets (repeats included) of `bytes` bytes in all. */
void txlog_note(const char *module, uint32_t freq_hz, int16_t chip_dbm, uint8_t region, uint32_t packets,
                uint32_t bytes);
/* From the link task, without the link held: closes a burst that has gone quiet and appends what
 * was closed to the file on the SD card. */
void txlog_tick(void);
/* The console's `radio txlog`. */
void txlog_print(void);
