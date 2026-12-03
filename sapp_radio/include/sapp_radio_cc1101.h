/*
 * sapp_radio: typed calls for the CC1101 module on the C5 (protocol: shared/srp_cc1101.h).
 *
 *   radio_init(NULL);
 *   radio_on_event(on_event, NULL);             // receives SRP_T_CC_* events
 *   if (radio_cc_present()) {
 *       srp_cc_sweep_t sw = {425000000, 25000, 1001, 0, 58000, 0};
 *       radio_cc_sweep(&sw);                   // rows arrive as SRP_T_CC_SWEEP events
 *   }
 *
 *   static void on_event(void *ctx, const srp_frame_t *f) {
 *       srp_cc_row_t row;
 *       if (f->type == SRP_T_CC_SWEEP && srp_cc_row_get(f->payload, f->len, &row)) { ... }
 *   }
 *
 * Every call returns SRP_OK, a positive srp_err_t from the C5 (radio_err_text() has its reason,
 * such as why a transmit is not allowed in the region), or a negative SRP_E_* code.
 * radio_cc_console() adds the console command `cc1101` (info, stop, sweep, rssi, pulses, packets).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "srp_cc1101.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The C5 answered and reported a CC1101 that passed its probe. */
bool radio_cc_present(void);
int radio_cc_info(srp_cc_info_t *out);
/* actual may be NULL. Stops the running job. */
int radio_cc_config(const srp_cc_cfg_t *cfg, srp_cc_cfg_t *actual);
int radio_cc_sweep(const srp_cc_sweep_t *sweep);
int radio_cc_packets(bool on);
int radio_cc_pulses(const srp_cc_pulses_req_t *req);
int radio_cc_rssi(const srp_cc_rssi_req_t *req);
/* Send with the configured settings; SRP_ERR_DENIED when the region does not allow it. */
int radio_cc_tx(const uint8_t *data, uint16_t len, uint16_t repeat, uint16_t gap_ms);
int radio_cc_stop(void);
void radio_cc_console(void);

#ifdef __cplusplus
}
#endif
