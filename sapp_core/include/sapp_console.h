/*
 * Line console shared by every app. The protocol is Sentinel Bootloader's, so the same
 * host tools work: a command is one line; replies are lines starting with "@ " (data),
 * "@ok " (done) or "@err " (failed); binary data comes as "@data <base64>" lines, and the
 * "@ok" of a command that sent some ends in " bytes=N crc=HEX" (the number of bytes, and their
 * CRC-32 as zlib's crc32 in eight hex digits). A host checks both and asks again when they differ.
 *
 * Commands run one at a time on the console task. A reply goes to the transport the
 * command came from: USB-Serial-JTAG, a TinyUSB CDC port, or a network connection.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*console_fn_t)(int argc, char **argv);
void console_register(const char *name, const char *help, console_fn_t fn);

void console_ok(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void console_err(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void console_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* Send bytes as "@data" lines. In pieces is fine: console_ok() adds the length and the CRC-32 of
 * everything the running command sent, so the command need not. */
void console_send_blob(const uint8_t *data, size_t len);

/*
 * A transport: where command lines come from and replies go. write() may be called from
 * any task and must not block for long (drop data if nobody is listening).
 */
typedef struct console_tp {
    const char *name;
    void (*write)(struct console_tp *tp, const char *data, size_t len);
    void *ctx;
    bool logs;          /* also receives the log as it is written */
    bool authed;        /* may run commands (network transports start unauthenticated) */
    uint32_t lines;     /* command lines received so far */
    uint32_t commands;  /* of which named a registered command (a modem probe's "AT" does not) */
    uint8_t auth_fails; /* wrong passwords given to "auth" on this transport */
    /* The remote address, for the per-source lockout in "auth" (sapp_auth.h): 16 bytes, IPv4 in
     * the first 4. Without it (peer_known false, as zeroed) the transport is the source. */
    bool peer_known;
    uint8_t peer[16];
    /* Optional: end the connection. "auth" calls it after the third wrong password. */
    void (*drop)(struct console_tp *tp);
    /* private */
    char line[512];
    size_t len;
    struct console_tp *next;
} console_tp_t;

void console_tp_add(console_tp_t *tp);
void console_tp_remove(console_tp_t *tp);
/* Bytes received on a transport; complete lines are queued for the console task. */
void console_tp_input(console_tp_t *tp, const char *data, size_t len);
/* The transport of the command now running (NULL outside a command). */
console_tp_t *console_current(void);

/* Send log text to every transport with logs=true except `skip` (called by the log hook). */
void console_broadcast_log(const char *text, size_t len, const console_tp_t *skip);

/*
 * A transport with authed == false may only run the command "auth <password>" (sapp_core
 * registers it): the app password sets authed. Network connections and the TinyUSB CDC port
 * start unauthenticated; USB-Serial-JTAG (physical access) starts authenticated.
 */

/* A log line for USB-Serial-JTAG (from the log hook), sent in one piece; false while the port's
 * driver is not installed yet. */
bool console_usj_log(const char *s, size_t n);

/*
 * Hand USB-Serial-JTAG to the app as a raw byte link, for a binary protocol on the same port
 * (the logic analyzer speaks SUMP to PulseView on it), or give it back to the console with NULL.
 * While it is handed over:
 *  - every byte received goes to fn, on the port's reader task: fn must not block;
 *  - console replies and log lines for the port are dropped (printf still reaches it: don't);
 *  - the app writes with console_usj_raw_write().
 * The command that hands the port over should reply before it does.
 */
typedef void (*console_raw_fn_t)(const uint8_t *data, size_t len, void *arg);
void console_usj_divert(console_raw_fn_t fn, void *arg);
bool console_usj_diverted(void);
/* Write to USB-Serial-JTAG, waiting up to wait_ms for room each time the transmit buffer is
 * full. Returns the bytes written: fewer than len when nobody reads the port. */
size_t console_usj_raw_write(const void *data, size_t len, uint32_t wait_ms);

/*
 * What became of the lines for USB-Serial-JTAG since the start (console "info", usb_console). A
 * reply waits for a host that looks gone for a moment (up to 200 ms a line) or does not read, up to
 * 1 s a command without the host taking anything; a log line does not wait for that.
 */
typedef struct {
    uint32_t held;          /* replies that found the port "not connected", waited and were sent */
    uint32_t held_max_ms;   /* ... the longest of those waits */
    uint32_t dropped_gone;  /* replies dropped: the port stayed "not connected" */
    uint32_t dropped_full;  /* replies dropped: connected, but the transmit buffer stayed full */
    uint32_t dropped_log;   /* log lines dropped, for either reason (counts up without a host) */
} console_usj_stats_t;
void console_usj_stats(console_usj_stats_t *out);

/* Start the console task and the USB-Serial-JTAG transport. Called by sapp_init(). The console has priority 3 and no core of
 * its own, but the first command that uses floating point ties it to the core it runs on just then (ESP-IDF does that
 * to every task). If that is a core which tasks of a higher priority keep busy, the console answers late from then on. */
void console_start(void);
/* The USB-Serial-JTAG transport, to tell it apart in console_current(). */
console_tp_t *console_usj(void);

#ifdef __cplusplus
}
#endif
