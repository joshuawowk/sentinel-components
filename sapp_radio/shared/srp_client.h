/*
 * Sentinel radio protocol, the Tab5's side: requests, replies and events over any byte link.
 *
 * One request is in flight at a time. srp_call() sends a request and reads the link until the
 * reply with the same type and seq arrives; events that arrive meanwhile go to the event
 * callback. srp_pump() reads the link for events while no request is running. The caller
 * serialises srp_call() and srp_pump() (sapp_radio holds a mutex); an event callback must not
 * call either (they return SRP_E_BUSY).
 *
 * Plain C with no ESP-IDF dependency: tests/host runs it against the C5 service core.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "srp.h"
#include "srp_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *ctx;
    /* Send all len bytes. 0 or negative on failure. */
    int (*write)(void *ctx, const uint8_t *data, size_t len);
    /* Up to cap bytes; waits at most timeout_ms for the first. Bytes read, 0 on timeout,
     * negative on failure. */
    int (*read)(void *ctx, uint8_t *buf, size_t cap, uint32_t timeout_ms);
    /* Change the local link rate; NULL when the link has none (USB). 0 on success. */
    int (*set_baud)(void *ctx, uint32_t baud, bool rtscts);
    uint32_t (*now_ms)(void *ctx);
    void (*sleep_ms)(void *ctx, uint32_t ms);
} srp_io_t;

typedef void (*srp_event_cb_t)(void *ctx, const srp_frame_t *f);

typedef struct {
    srp_io_t io;
    srp_parser_t parser;
    uint8_t tx[SRP_MAX_FRAME];
    uint8_t scratch[SRP_MAX_PAYLOAD];   /* srp_ping's reply */
    uint8_t rx[1024];
    uint8_t seq;
    uint32_t baud;
    bool rtscts;
    srp_event_cb_t on_event;
    void *event_ctx;
    uint32_t stray;             /* replies nobody waited for (late, after a timeout) */
    uint32_t events;
    char err_text[64];          /* text of the last error reply, "" when it had none */
    /* private: the request in flight */
    bool waiting, got, in_event;
    uint8_t want_type, want_seq, got_flags;
    uint8_t *rsp;
    size_t rsp_cap, rsp_len;
    uint8_t err_code;
} srp_client_t;

void srp_client_init(srp_client_t *c, const srp_io_t *io, uint32_t baud, bool rtscts);
void srp_client_on_event(srp_client_t *c, srp_event_cb_t cb, void *ctx);

/*
 * Send a request and wait for its reply. rsp may be NULL; a longer reply is cut to rsp_cap and
 * *rsp_len says how much was kept. Returns SRP_OK, a positive srp_err_t from the C5 (its text in
 * c->err_text), or a negative SRP_E_* code.
 */
int srp_call(srp_client_t *c, uint8_t type, const void *req, size_t req_len,
             void *rsp, size_t rsp_cap, size_t *rsp_len, uint32_t timeout_ms);
/* Read the link for up to timeout_ms and deliver events. Frames handled, or SRP_E_*. */
int srp_pump(srp_client_t *c, uint32_t timeout_ms);

int srp_hello(srp_client_t *c, srp_hello_t *out, uint32_t timeout_ms);
int srp_ping(srp_client_t *c, const void *data, size_t len, uint32_t timeout_ms);
int srp_status(srp_client_t *c, srp_status_t *out, uint32_t timeout_ms);
int srp_set_region(srp_client_t *c, uint8_t region, bool sold);
int srp_set_mode(srp_client_t *c, uint8_t mode);
int srp_reboot(srp_client_t *c);
/*
 * Move both ends to a new link rate and check it with a ping. When the check fails, the Tab5
 * looks for the C5 where its rules put it (the old rate, the new one, then the boot rate) and
 * returns SRP_E_BAUD with c->baud on the rate that answered, SRP_OK if the new rate answers after
 * all, or SRP_E_TIMEOUT when none does. Takes up to about 6 s when the link is bad.
 */
int srp_set_baud(srp_client_t *c, uint32_t baud, bool rtscts);

#ifdef __cplusplus
}
#endif
