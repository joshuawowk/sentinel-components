/*
 * USB serial adapters on the Tab5's USB-A port: CDC-ACM devices (an ESP chip's own USB-Serial-JTAG
 * too; not USB network adapters, which are CDC as well) and the FTDI, CP210x and CH34x chips, through Espressif's esp-usb host drivers. Lists what is
 * plugged in, opens one port at a time, sets line settings and DTR/RTS, sends, and receives either
 * through a callback or into a 32 KB buffer read with usbser_read().
 *
 * Used by Serial console and ESP32 Flasher (sapp_espflash). One open port per app.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define USBSER_MAX_PORTS 6

typedef struct {
    char id[12];            /* "usb0", "usb1": the position in usbser_list() */
    uint8_t addr;           /* USB device address */
    uint16_t vid, pid;
    char chip[12];          /* "CDC-ACM", "FTDI", "CP210x", "CH34x" */
    char name[40];          /* product string, or the chip */
    uint8_t itf;            /* CDC-ACM: the USB interface with the port, not always 0 in a device with several functions */
} usbser_port_t;

typedef struct {
    uint32_t baud;
    uint8_t data_bits;      /* 5..8 */
    char parity;            /* N E O M S */
    uint8_t stop;           /* 10, 15, 20 (1, 1.5, 2 stop bits) */
    bool rtscts;            /* hardware flow control: FTDI only, else ESP_ERR_NOT_SUPPORTED */
} usbser_line_t;

#define USBSER_LINE_8N1(b) ((usbser_line_t){.baud = (b), .data_bits = 8, .parity = 'N', .stop = 10, .rtscts = false})

typedef enum { USBSER_CLOSED = 0, USBSER_OPEN, USBSER_LOST } usbser_state_t;

typedef struct {
    /* Received bytes, on the USB driver's task: copy them and return, never block. NULL: they go
     * to the built-in buffer, read with usbser_read() and usbser_read_some(). */
    void (*rx)(const uint8_t *data, size_t len, void *arg);
    /* Optional. The device reported framing, parity or overrun errors (CDC-ACM serial state). */
    void (*line_errors)(uint32_t n, void *arg);
    /* Optional. The open device was unplugged (usbser_state() is USBSER_LOST from then on). */
    void (*lost)(void *arg);
    void *arg;
    uint16_t out_buffer_size;   /* 0: 512. Larger writes are split by the driver. */
    uint16_t in_buffer_size;    /* 0: the driver's choice */
    bool dtr, rts;              /* control lines right after opening (true = asserted) */
} usbser_cfg_t;

/*
 * Once, after board_init(): powers USB-A, installs the USB host library and the CDC-ACM driver,
 * and starts tracking devices. If the app installed the USB host library itself (and runs its
 * event loop), this only adds the drivers and the device tracking.
 */
esp_err_t usbser_start(void);

/* Adapters now present, in the order they were plugged in. */
int usbser_list(usbser_port_t *out, int max);
/* The device list changed since `*gen` (start with 0): updates *gen, text says what changed last. */
bool usbser_changed(uint32_t *gen, char *text, size_t cap);

/* Opens `port` with `line`; cfg NULL = 512-byte output buffer, built-in receive buffer, DTR and
 * RTS released. Closes the port that was open. */
esp_err_t usbser_open(const usbser_port_t *port, const usbser_line_t *line, const usbser_cfg_t *cfg);
void usbser_close(void);                                  /* not from the rx callback */

/* For a user of the port that shares it with the rest of the app (sapp_radio looking for the C5).
 * usbser_open_if_free() opens only when no port is open: ESP_ERR_INVALID_STATE, and nothing is
 * closed, when one is. *token names that open (usbser_token(): the last successful one).
 * usbser_lock_token() is true, and no port can be opened or closed until usbser_unlock(), while the
 * port that token names is still the one open (unplugged but not closed counts); false, nothing
 * held, after somebody else closed it or opened another. */
esp_err_t usbser_open_if_free(const usbser_port_t *port, const usbser_line_t *line, const usbser_cfg_t *cfg,
                              uint32_t *token);
uint32_t usbser_token(void);
bool usbser_lock_token(uint32_t token);
void usbser_unlock(void);
usbser_state_t usbser_state(void);
bool usbser_current(usbser_port_t *port, usbser_line_t *line);
esp_err_t usbser_set_line(const usbser_line_t *line);
esp_err_t usbser_set_baud(uint32_t baud);                 /* the open line with another rate */
esp_err_t usbser_set_ctrl(bool dtr, bool rts);
void usbser_get_ctrl(bool *dtr, bool *rts);
esp_err_t usbser_send(const uint8_t *data, size_t len, uint32_t timeout_ms);
esp_err_t usbser_break(uint32_t ms);                      /* ESP_ERR_NOT_SUPPORTED on CH34x */

/* ---- the built-in receive buffer (when cfg->rx is NULL) ---- */
/* Exactly len bytes; ESP_ERR_TIMEOUT after timeout_ms; ESP_ERR_INVALID_STATE once the port is closed or lost. */
esp_err_t usbser_read(uint8_t *out, size_t len, uint32_t timeout_ms);
/* Whatever arrives within timeout_ms, up to max bytes (0 on a quiet line). */
size_t usbser_read_some(uint8_t *out, size_t max, uint32_t timeout_ms);
void usbser_flush(void);                                  /* drop what has been received */
uint32_t usbser_dropped(void);                            /* bytes lost to a full buffer since opening */

#ifdef __cplusplus
}
#endif
