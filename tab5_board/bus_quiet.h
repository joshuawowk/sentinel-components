/*
 * The decisions of bus_quiet.c, apart from its registers: in which order the DMA masters stop before a reset, and when a
 * start may reset the chip because its DMA bus is dead. Host tests: tests/host/test_bus_quiet.c.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_attr.h"
#include "esp_rom_sys.h"

void board_bus_log(void);      /* one line about this start, when there is something to say */

/* ------------------------------------------- before a reset */

typedef struct {
    bool (*on)(void);           /* its registers have a clock */
    void (*stop)(void);         /* no new transfer from here on */
    bool (*idle)(void);         /* nothing of it is on the bus */
    void (*reset)(void);        /* the whole block, with its clock on */
} bus_master_t;

#define BUS_IDLE_US 3000

/* Stop all, wait for all, and only then reset them. Returns the masters (bit 0 the first) that were still busy. */
static inline __attribute__((always_inline)) uint32_t bus_quiet_run(const bus_master_t *m, int n)
{
    uint32_t on = 0;
    for (int i = 0; i < n; i++) {
        if (m[i].on()) {
            on |= 1u << i;
            m[i].stop();
        }
    }
    uint32_t busy = on;
    for (int us = 0; busy && us < BUS_IDLE_US; us++) {
        for (int i = 0; i < n; i++) {
            if ((busy >> i & 1) && m[i].idle()) {
                busy &= ~(1u << i);
            }
        }
        if (busy) {
            esp_rom_delay_us(1);
        }
    }
    for (int i = 0; i < n; i++) {
        if (on >> i & 1) {
            m[i].reset();
        }
    }
    return busy;
}

/* ------------------------------------------- before a deep sleep
 *
 * Sentinel's bootloader stops an app after three crashes in a row, each within 30 s of the start before. It counts them in
 * LP_STORE13 and 14 (sentinel-bootloader, sentinel_guard.h), and takes every watchdog reset for a crash. An app built with
 * ESP-IDF 6.1 comes back from a deep sleep with one (see SLEEP_US in bus_quiet.c), so one that slept three times was stopped.
 * An app that goes to sleep has not crashed: its count ends there, as it does at an esp_restart(). The launch marker
 * (LP_STORE15), by which the same app starts again, is another register.
 */

/* Do these two registers hold the bootloader's count? Its magic, and its check over both. Anything else is not ours. */
static inline __attribute__((always_inline)) bool bus_guard_valid(uint32_t stamp, uint32_t word)
{
    uint32_t count = word >> 16 & 0xFF;
    return word >> 24 == 0x5C && (word & 0xFFFF) == ((stamp ^ stamp >> 16 ^ count * 0x9E37u) & 0xFFFF);
}

/* ------------------------------------------- at the start */

/* In RTC memory, which that reset leaves alone. Random after a power-on. */
typedef struct {
    uint32_t magic;
    uint32_t tries;             /* resets for a dead bus, one after the other */
    uint32_t why;               /* esp_reset_reason() of the first start that found it dead */
    uint32_t check;
} bus_heal_t;

typedef enum {
    BUS_GOOD,
    BUS_HEALED,                 /* this start is the one after the reset, and the bus works */
    BUS_RESET,                  /* dead: reset the chip now */
    BUS_STUCK,                  /* dead after the reset too: go on without */
} bus_start_t;

#define BUS_HEAL_MAGIC 0x42555331u
#define BUS_HEAL_TRIES 1u

static inline uint32_t bus_heal_check(const bus_heal_t *s)
{
    return ~(s->magic ^ s->tries * 0x9E3779B1u ^ s->why << 8);
}

/*
 * One start. `after` says that the chip comes from a reset such as ours; any other start begins to count again, so a
 * count left behind by a start that never came is no reason to give up. BUS_HEALED and BUS_STUCK give *why, the reason of
 * the start before; BUS_RESET is to be followed by bus_heal_why().
 */
static inline bus_start_t bus_heal_step(bus_heal_t *s, bool alive, bool after, uint32_t *why)
{
    uint32_t tries = 0;
    if (after && s->magic == BUS_HEAL_MAGIC && s->check == bus_heal_check(s)) {
        tries = s->tries;
        if (tries) {
            *why = s->why;
        }
    }
    bool again = !alive && tries < BUS_HEAL_TRIES;
    s->magic = BUS_HEAL_MAGIC;
    s->tries = again ? tries + 1 : 0;
    s->why = 0;
    s->check = bus_heal_check(s);
    return again ? BUS_RESET : !alive ? BUS_STUCK : tries ? BUS_HEALED : BUS_GOOD;
}

/* ESP-IDF knows this start's reason only after the constructors. */
static inline void bus_heal_why(bus_heal_t *s, uint32_t why)
{
    s->why = why;
    s->check = bus_heal_check(s);
}
