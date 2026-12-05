/*
 * C5 radio service core: answers the Sentinel radio protocol (sapp_radio/shared/srp*.h) on one
 * byte link. Plain C with no ESP-IDF dependency; main.c supplies the link and the chip, and
 * tests/host runs this file against the Tab5's client.
 *
 * Built-in messages: hello, ping, status, link rate, restart, region and mode. A radio mode adds
 * its own message types with svc_register() and sends what it receives with svc_event().
 *
 * Every call runs on one task (main.c's link task), except svc_event(), which may be called from
 * any task when the platform supplies lock() and unlock(). Handlers and set_mode run without the
 * lock, so they may send events, and may wait for a task that is sending one.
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

typedef struct svc svc_t;

/* Answer one request: write the reply payload into rsp (room for cap bytes), set *rsp_len and
 * return SRP_OK, or return an srp_err_t (svc_err_text() adds a reason). */
typedef int (*svc_handler_t)(svc_t *s, const srp_frame_t *req, uint8_t *rsp, size_t cap, size_t *rsp_len);

typedef struct {
    void *ctx;
    int (*write)(void *ctx, const uint8_t *data, size_t len);      /* all bytes; <= 0 on failure */
    /* Wait until written bytes have left, then change the link rate. NULL: the link has none. */
    void (*set_baud)(void *ctx, uint32_t baud, bool rtscts);
    void (*reboot)(void *ctx);                                       /* after the reply has left */
    uint32_t (*now_ms)(void *ctx);
    void (*status)(void *ctx, srp_status_t *st);    /* uptime, heap and reset reason; may be NULL */
    /* Stop the current radio mode and start `mode` (SRP_MODE_IDLE: just stop). SRP_OK or an
     * srp_err_t; on an error the C5 is idle. NULL: only idle exists. */
    int (*set_mode)(void *ctx, uint8_t mode);
    void (*lock)(void *ctx);                        /* optional: guards writes for svc_event() */
    void (*unlock)(void *ctx);
    uint8_t mac[6];
    char fw_version[32];
    uint32_t max_baud;
    uint32_t caps;
} svc_platform_t;

struct svc {
    svc_platform_t pf;
    srp_parser_t parser;
    uint8_t tx[SRP_MAX_FRAME];          /* frames going out, under the lock */
    uint8_t rsp[SRP_MAX_PAYLOAD];       /* the reply a handler builds, without the lock */
    svc_handler_t handlers[0x100];      /* every message type, 0x00-0xFF */
    uint8_t region;
    uint8_t mode;
    uint32_t baud;
    bool rtscts;
    uint8_t event_seq;
    char err_text[48];
    uint32_t last_good;         /* when the last good frame arrived */
    /* a rate change waiting for its first good frame */
    bool confirming;
    uint32_t confirm_since;
    uint32_t old_baud;
    bool old_rtscts;
    /* what the reply just sent asked for */
    bool after_baud, after_reboot;
    uint32_t next_baud;
    bool next_rtscts;
};

void svc_init(svc_t *s, const svc_platform_t *pf);
void svc_register(svc_t *s, uint8_t type, svc_handler_t h);
/* Bytes from the link. */
void svc_input(svc_t *s, const uint8_t *data, size_t len);
/* Call every few tens of milliseconds: reverts a rate change nobody confirmed, and goes back to
 * the boot rate when the link has been quiet for SRP_IDLE_REVERT_MS. */
void svc_tick(svc_t *s);
/* Send an event. 0, or -1 when the payload is too long or the link failed. */
int svc_event(svc_t *s, uint8_t type, const void *payload, size_t len);
/* The hello event, sent once the link is up after a start. */
void svc_announce(svc_t *s);
void svc_err_text(svc_t *s, const char *text);

#ifdef __cplusplus
}
#endif
