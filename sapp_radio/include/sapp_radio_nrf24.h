/*
 * sapp_radio: typed calls for the nRF24 module on the C5 (protocol: shared/srp_nrf24.h).
 *
 *   radio_init(NULL);
 *   radio_on_event(on_event, NULL);             // receives SRP_T_NRF_* events
 *   if (radio_nrf_present()) {
 *       srp_nrf_scan_t sc = {0, 125, 0, 20, 0};
 *       radio_nrf_scan(&sc);                   // rows arrive as SRP_T_NRF_SCAN events
 *   }
 *
 *   static void on_event(void *ctx, const srp_frame_t *f) {
 *       srp_nrf_row_t row;
 *       if (f->type == SRP_T_NRF_SCAN && srp_nrf_row_get(f->payload, f->len, &row)) { ... }
 *   }
 *
 * Every call returns SRP_OK, a positive srp_err_t from the C5 (radio_err_text() has its reason,
 * such as why a transmit is not allowed in the region), or a negative SRP_E_* code.
 * radio_nrf_console() adds the console command `nrf24` (info, stop, scan, carrier, packets, link).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "srp_nrf24.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The C5 answered and reported an nRF24 that passed its probe. */
bool radio_nrf_present(void);
int radio_nrf_info(srp_nrf_info_t *out);
/* actual may be NULL. Stops the running job. */
int radio_nrf_config(const srp_nrf_cfg_t *cfg, srp_nrf_cfg_t *actual);
int radio_nrf_scan(const srp_nrf_scan_t *scan);
int radio_nrf_packets(bool on);
int radio_nrf_carrier(const srp_nrf_carrier_req_t *req);
/* Send with the configured settings; SRP_ERR_DENIED when the region does not allow it. flags:
 * SRP_NRF_TXF_*. */
int radio_nrf_tx(const uint8_t *data, uint8_t len, uint16_t repeat, uint16_t gap_ms, uint8_t flags);
int radio_nrf_stop(void);
/*
 * ESB link (srp_nrf24.h, "ESB link"): the C5 polls one device with the settings of the last
 * radio_nrf_config() and returns its acknowledgement payloads as SRP_T_NRF_LINK events
 * (srp_nrf_link_ev_get, srp_nrf_link_rec_next). SRP_ERR_DENIED (reason in radio_err_text())
 * when the region does not allow those settings.
 */
int radio_nrf_link_start(const srp_nrf_link_t *l);
/* Queue one uplink packet (1..32 bytes); free_slots (may be NULL) gets the C5's free queue slots
 * after it. SRP_ERR_BUSY when the queue is full, SRP_ERR_MODE when no link runs. Not from the
 * event callback. */
int radio_nrf_link_send(const uint8_t *data, uint8_t len, uint8_t *free_slots);
int radio_nrf_link_stop(void);
void radio_nrf_console(void);

#ifdef __cplusplus
}
#endif
