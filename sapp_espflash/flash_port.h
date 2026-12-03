/*
 * The loader library's port (esp_loader_port_ops_t) on top of ser.c: bytes in and out through the
 * USB serial adapter, DTR/RTS sequences from resetseq.c to enter the ROM bootloader and to restart
 * the target, the baud rate change, the timer and the log. esp-serial-flasher's own UART and USB
 * ports are not compiled (CONFIG_SERIAL_FLASHER_PORT_* are all off).
 */
#pragma once
#include <stdint.h>
#include "esp_loader.h"

typedef struct {
    esp_loader_port_t base;
    uint16_t vid, pid;          /* the adapter, to choose the reset sequence */
    int reset_mode;             /* RS_MODE_AUTO or RS_MODE_NONE */
    int64_t t_end_us;
    uint32_t min_timeout_ms;    /* while non-zero, no command waits less (long compressed writes) */
} fl_port_t;

extern const esp_loader_port_ops_t fl_port_ops;
