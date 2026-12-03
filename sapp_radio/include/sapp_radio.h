/*
 * sapp_radio: an app's link to the C5 radio service, Sentinel's own firmware on the ESP32-C5
 * (firmware/c5_radio). The protocol is in shared/srp.h and shared/srp_msg.h.
 *
 *   radio_init(NULL);                       // pins and rate from Kconfig (menu "Sentinel radio")
 *   ...
 *   if (radio_ready()) {
 *       srp_status_t st;
 *       radio_status(&st);
 *   }
 *
 * radio_init() returns at once; a link task connects in the background: hello at the boot rate
 * (115200 bit/s), then the configured rate, checked with a ping and dropped back to the boot rate
 * if the check fails. It reconnects the same way when the C5 stops answering (a restart puts the
 * C5 back on the boot rate) or announces that it restarted. While no C5 answers, calls return
 * SRP_E_BUSY.
 *
 * Calls are serialised; any task may make them. Events (radio_on_event) are delivered on the link
 * task, or inside a call that was reading when they arrived, with the link held: keep the callback
 * short. Radio calls from it return SRP_E_BUSY (radio_info() false).
 *
 * Console: `radio` shows the link and the C5; `radio ping [count] [bytes]`, `radio stat`,
 * `radio rate <bit/s> [rtscts]`, `radio mode <name>`, `radio reboot`.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "srp.h"
#include "srp_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int uart_port;
    int tx_gpio;            /* Tab5 pin to the C5's RX */
    int rx_gpio;            /* Tab5 pin from the C5's TX */
    int rts_gpio;           /* -1: not wired */
    int cts_gpio;           /* -1: not wired */
    uint32_t baud;          /* link rate after the hello; SRP_BOOT_BAUD stays on the boot rate */
} radio_cfg_t;

#define RADIO_CFG_DEFAULT() {                       \
    .uart_port = CONFIG_SAPP_RADIO_UART_PORT,       \
    .tx_gpio = CONFIG_SAPP_RADIO_TX_GPIO,           \
    .rx_gpio = CONFIG_SAPP_RADIO_RX_GPIO,           \
    .rts_gpio = CONFIG_SAPP_RADIO_RTS_GPIO,         \
    .cts_gpio = CONFIG_SAPP_RADIO_CTS_GPIO,         \
    .baud = CONFIG_SAPP_RADIO_BAUD,                 \
}

/* Open the UART, register the `radio` console command and start connecting. cfg NULL: Kconfig.
 * ESP_ERR_INVALID_ARG when the TX or RX pin is not set; ESP_ERR_INVALID_STATE when already open. */
esp_err_t radio_init(const radio_cfg_t *cfg);

bool radio_ready(void);
/* The C5's hello from the last connect. False while no C5 answers. */
bool radio_info(srp_hello_t *out);
/* The link rate in use now. */
uint32_t radio_baud(void);

typedef void (*radio_event_cb_t)(void *ctx, const srp_frame_t *f);
void radio_on_event(radio_event_cb_t cb, void *ctx);

/* One request; see srp_call() in shared/srp_client.h for the arguments and results. */
int radio_call(uint8_t type, const void *req, size_t req_len, void *rsp, size_t rsp_cap, size_t *rsp_len,
               uint32_t timeout_ms);
int radio_status(srp_status_t *out);
int radio_set_mode(uint8_t mode);
/* Text of the C5's error reply to the last call that failed with one ("" when it had none). */
const char *radio_err_text(void);

#ifdef __cplusplus
}
#endif
