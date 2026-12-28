/*
 * XMODEM-CRC sender: 128-byte blocks, CRC16, the last one padded with 0xFF. It waits for the
 * receiver's 'C', sends, then EOT. A single CAN from the receiver ends the transfer.
 */
#pragma once
#include "gecko_io.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GECKO_XM_BLOCK 128

typedef enum {
    GECKO_XM_OK = 0,
    GECKO_XM_NO_START,          /* no 'C' */
    GECKO_XM_REMOTE_CANCEL,     /* CAN */
    GECKO_XM_TIMEOUT,           /* no ACK after every retry */
    GECKO_XM_NAK,               /* refused after every retry */
    GECKO_XM_TIME_LIMIT,        /* the whole transfer took too long */
    GECKO_XM_CANCELLED,         /* by the user; CAN was sent */
    GECKO_XM_IO,                /* the port is gone */
    GECKO_XM_SOURCE,            /* the data could not be read; CAN was sent */
} gecko_xm_err_t;

typedef struct {                /* 0 = the default in brackets */
    uint32_t start_timeout_ms;  /* for the first 'C' [10000] */
    uint32_t reply_timeout_ms;  /* for each ACK [3000] */
    uint32_t total_timeout_ms;  /* the whole transfer [600000] */
    uint8_t retries;            /* extra sends of a block or EOT [10] */
    void (*progress)(void *ctx, uint32_t sent, uint32_t total); /* after each acknowledged block */
    void *progress_ctx;
} gecko_xm_opts_t;

typedef struct {
    uint32_t acked_bytes;       /* file bytes acknowledged */
    uint32_t retries;           /* repeated sends */
} gecko_xm_stats_t;

uint16_t gecko_crc16(const uint8_t *data, size_t len);
/* opts and stats may be NULL. */
gecko_xm_err_t gecko_xmodem_send(const gecko_io_t *io, const gecko_file_t *data, const gecko_xm_opts_t *opts,
                                 gecko_xm_stats_t *stats);

#ifdef __cplusplus
}
#endif
