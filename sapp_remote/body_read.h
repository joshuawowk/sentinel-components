/*
 * The request-body read loop of sapp_remote, with the ESP-IDF calls passed in so a PC can
 * test it (tests/host/test_body_read.c). It reads until `len` bytes are in, and gives up when
 * no byte has arrived for BR_STALL_US, so a client that sends a Content-Length and then
 * nothing cannot hold the HTTP server's only task.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define BR_STALL_US (15LL * 1000000)    /* no new bytes for this long: give up */

/* What the recv callback returns besides a byte count > 0. */
#define BR_RECV_TIMEOUT (-2)            /* the socket's receive timeout (HTTPD_SOCK_ERR_TIMEOUT) */
/* Any other value <= 0 is a closed or failed socket. */

typedef enum {
    BR_OK,          /* all `len` bytes are in buf */
    BR_STALLED,     /* no bytes for BR_STALL_US */
    BR_FAILED,      /* the socket closed or failed */
} br_result_t;

typedef int (*br_recv_fn)(void *ctx, char *buf, size_t max);
typedef int64_t (*br_clock_fn)(void *ctx);      /* microseconds, monotonic */

br_result_t br_read(br_recv_fn recv, br_clock_fn now, void *ctx, char *buf, size_t len);
