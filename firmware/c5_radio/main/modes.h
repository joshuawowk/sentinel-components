/*
 * Where radio work plugs into the C5 radio service. Two kinds:
 *
 * A mode uses the C5's own radio (srp_mode_t: 802.15.4, OpenThread RCP, Wi-Fi, BLE, ESP-NOW).
 * One runs at a time: SRP_T_SET_MODE stops the running one and starts the next, because Wi-Fi
 * traffic makes the C5 drop 802.15.4 frames.
 *
 * A module is a chip on the C5's SPI bus (CC1101, nRF24, SX1262, LR2021). It works alongside
 * any mode. It is probed once at boot and offered only when it answers.
 *
 * Each mode or module lives in its own file (mode_*.c or mod_*.c, which the build picks up)
 * and adds one line, under its Kconfig option, to a table in modes_table.c. Its message types
 * come from its range in srp_msg.h. Rules for writing one: firmware/c5_radio/README.md.
 *
 * Plain C, no ESP-IDF; tests/host/test_c5_modes.c runs it with tables of its own.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "svc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t mode;               /* srp_mode_t */
    uint32_t cap;               /* its SRP_CAP_* bit, which hello reports */
    /* Once at boot: svc_register() the mode's message types. May be NULL. */
    void (*init)(svc_t *s);
    /* SRP_OK, or an srp_err_t after undoing what it started (svc_err_text() adds a reason). */
    int (*start)(svc_t *s);
    /* Free everything start() took, so the next mode has the heap and the radio. */
    void (*stop)(svc_t *s);
} c5r_mode_t;

typedef struct {
    const char *name;
    uint32_t cap;               /* its SRP_CAP_* bit, reported only when probe() found the chip */
    /* Once at boot: true when the chip answers. */
    bool (*probe)(void);
    /* Only after a successful probe: svc_register() the module's message types. May be NULL. */
    void (*init)(svc_t *s);
} c5r_module_t;

/* NULL-terminated, in modes_table.c. */
extern const c5r_mode_t *const c5r_modes[];
extern const c5r_module_t *const c5r_modules[];

/* At boot, after svc_init(): probes the modules, runs every init(), returns the caps to report. */
uint32_t c5r_modes_init(svc_t *s);
/* The platform's set_mode (svc_platform_t): stops the running mode, starts `mode`. */
int c5r_set_mode(svc_t *s, uint8_t mode);
/* For a mode's handlers: false means answer SRP_ERR_MODE. */
bool c5r_mode_running(uint8_t mode);

#ifdef __cplusplus
}
#endif
