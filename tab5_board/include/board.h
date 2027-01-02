/*
 * Board support for the M5Stack Tab5, written against ESP-IDF drivers directly.
 * Hardware facts and their sources: docs/research/hardware-from-source.md in
 * the tab5-re research notes (not public).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BOARD_LCD_W     720         /* native panel orientation is portrait */
#define BOARD_LCD_H     1280

typedef enum {
    BOARD_PANEL_NONE = 0,
    BOARD_PANEL_ILI9881C,           /* first hardware revision, GT911 touch   */
    BOARD_PANEL_ST7123,             /* integrated touch                       */
    BOARD_PANEL_ST7121,             /* integrated touch, different timing     */
} board_panel_t;

/* I2C bus, both IO expanders, power rails. Call first. */
esp_err_t board_init(void);
i2c_master_bus_handle_t board_i2c(void);

/* ---- rails and power (IO expander bits) ---- */
esp_err_t board_set_speaker_amp(bool on);
esp_err_t board_set_ext_5v(bool on);        /* Grove / M-Bus / keyboard port */
esp_err_t board_set_usb_a_5v(bool on);
esp_err_t board_set_wifi_power(bool on);    /* power to the ESP32-C6 */
esp_err_t board_set_ext_antenna(bool on);
esp_err_t board_set_charging(bool on);
/* Pulse the camera sensor's reset line (E1.P6) low for 10 ms; it is high (running) after board_init(). */
esp_err_t board_camera_reset(void);
/*
 * The charger's status line (IO expander E2 P6): true while it is charging the pack.
 * M5Stack's BSP calls this bit "USB-C detect", but it reads 0 on a cabled unit whose pack
 * is full, so it cannot say whether USB-C power is connected.
 */
bool board_charging(void);
void board_power_off(void);                 /* with a battery fitted: off, USB-C in or not */
/*
 * Restart by resetting the whole digital system, not just the CPUs as esp_restart()
 * does on the P4. Peripherals (SDMMC, DSI, I2S...) then start from their reset state,
 * which is what an app being started expects and what the C6 link needs to come
 * up reliably. The bootloader sees this as a warm reset.
 */
void board_restart(void) __attribute__((noreturn));

/* The headphone jack's detect line (IO expander E1.P7) as read: 1, 0, or -1 if unreadable. */
int board_hp_detect_raw(void);

/* INA226 battery monitor. Returns false if the gauge does not answer. */
bool board_battery_read(int *millivolts, int *milliamps);
/* INA226 die ID register (0x2260 on a genuine part), read once at init; 0 if it never answered. */
uint16_t board_battery_die_id(void);

/* ---- display ---- */
esp_err_t board_display_init(void);
/* True once board_display_init() has succeeded (the panel and its frame signal exist). */
bool board_display_ready(void);
/*
 * The core the display's DMA interrupt is on: the core that ran board_display_init(), or -1
 * before it. ESP-IDF gives all DW-GDMA channels one interrupt and allocates a channel's only on
 * that interrupt's core, so another DW-GDMA user (the camera's CSI, tab5_camera) has to set up
 * its channel from a task on this core.
 */
int board_display_dma_core(void);
board_panel_t board_panel(void);
const char *board_panel_name(void);
/*
 * BOARD_FB_COUNT frame buffers, BOARD_LCD_W x BOARD_LCD_H RGB565 each. The panel
 * scans the front one; drawing goes to the back one, which becomes the front at
 * the next frame boundary when swapped. Nothing is ever drawn into a buffer on
 * screen.
 */
#define BOARD_FB_COUNT 3
uint16_t *board_framebuffer(void);          /* front: the latest complete frame, what the panel shows */
uint16_t *board_framebuffer_back(void);
int board_framebuffer_back_index(void);     /* 0 .. BOARD_FB_COUNT-1 */
/*
 * Copy a w x h RGB565 image into the back buffer with its top-left corner at (x, y),
 * turned counter-clockwise by `quarter_turns` (LVGL's display rotation counts the same
 * way). Done by the pixel-processing accelerator. Without `done` it returns when the
 * copy is complete; with it, it returns at once and done(arg) is called from an
 * interrupt when the copy is complete. One copy at a time. Returns false if the
 * accelerator is unavailable or cannot take this shape (thin strips, see display.c);
 * the caller then has to do it in software.
 */
bool board_framebuffer_put(const uint16_t *src, int w, int h, int quarter_turns, int x, int y,
                           void (*done)(void *arg), void *arg);
/* The same for the w x h block at (sx, sy) of a picture whose rows are src_w pixels long. */
bool board_framebuffer_put_part(const uint16_t *src, int src_w, int sx, int sy, int w, int h, int quarter_turns,
                                int x, int y, void (*done)(void *arg), void *arg);
/* Rows [y0, y1) of the back buffer were written by the CPU (pushes them out of the cache). */
void board_framebuffer_commit(int y0, int y1);
/*
 * Show the back buffer from the next frame boundary on, and make the next buffer
 * in turn the back buffer. Returns at once; that buffer may still be on screen,
 * so call board_framebuffer_wait() before writing to it.
 */
void board_framebuffer_swap(void);
void board_framebuffer_wait(void);
/* Drop the front buffer from the CPU cache before reading it: the accelerator writes
 * frame buffers behind the cache's back. */
void board_framebuffer_invalidate_front(void);
esp_err_t board_backlight(int percent);
/* Debug: drive the DSI host test pattern (0 = off/normal, 1 = vertical bars, 2 = horizontal
 * bars, 3 = BER) to tell a DSI/timing/panel fault from a frame-buffer one. See display.c.
 * Returns ESP_ERR_INVALID_ARG for a type outside 0-3, ESP_ERR_INVALID_STATE with no panel. */
esp_err_t board_display_test_pattern(int type);

/* ---- touch: native (portrait) coordinates ---- */
esp_err_t board_touch_init(void);
bool board_touch_read(uint16_t *x, uint16_t *y);        /* the first contact only */

/*
 * All contacts, up to `max` (the drivers keep 5, CONFIG_ESP_LCD_TOUCH_MAX_POINTS). Returns
 * how many; 0 for none or a failed read. The order is the controller's, not a finger's
 * identity: the ST7123 packs its valid slots (a lifted first finger moves the second to
 * index 0) and gives no track id, the GT911 does (`id`).
 */
#define BOARD_TOUCH_MAX 5
typedef struct {
    uint16_t x, y;
    uint8_t id;             /* the GT911's track id; 0 on the ST7123 */
} board_touch_pt_t;
int board_touch_points(board_touch_pt_t *pts, int max);

/* ---- Tab5 Keyboard (A164), on its own I2C bus; see keyboard.c ---- */
typedef struct {
    uint8_t modifier;       /* HID modifier bits: 0x01/0x10 Ctrl, 0x02/0x20 Shift, 0x04/0x40 Alt */
    uint8_t keycode;        /* HID usage; 0 = the key was released */
} board_kbd_event_t;
/* Claims I2C controller 1 (GPIO0/1) for the keyboard; board_init() calls it. An app never opens
 * a bus on controller 1 or with i2c_port = -1: tab5_board holds both HP I2C controllers. */
esp_err_t board_kbd_claim_bus(void);
esp_err_t board_kbd_start(void);            /* polls in the background; hot-plug */
bool board_kbd_present(void);
uint8_t board_kbd_mode_found(void);         /* mode it was in when found: 0 = as powered up */
/* Registers 0x00-0x03, 0x10-0x11 and, if no event is queued, 0x30. -1 if absent. */
int board_kbd_regs(uint8_t sys[4], uint8_t mode[2], uint8_t hid[2]);
uint8_t board_kbd_version(void);            /* keyboard firmware version */
uint32_t board_kbd_connects(void);
uint32_t board_kbd_events(void);            /* key events received so far */
bool board_kbd_get(board_kbd_event_t *ev);  /* next key event, if any */
void board_kbd_inject(const board_kbd_event_t *ev);    /* queue a press + release (testing) */
/* The newest `max` events, newest first, with their age in ms. */
int board_kbd_history(board_kbd_event_t *out, uint32_t *age_ms, int max);
/*
 * Raw keys (games): the keyboard reports every key's press and release by its place in the
 * matrix, so keys held together can be told apart (HID mode's release names no key). While raw,
 * board_kbd_get() gets nothing and board_kbd_get_key() gets the keys; turn it off again before
 * anything reads board_kbd_get() (sapp_gfx does while LVGL runs: go raw only while
 * gfx_pause(true) holds). Switching drops the keys queued so far. usage/modifier are what the key
 * sends in HID mode with nothing else held ("!" is Shift + 1); 0 for sym, which has none.
 */
typedef struct {
    uint8_t row, col;       /* 0-4, 0-13: row 0 is Esc 1 2 ..., row 4 Ctrl Alt Z ... Space */
    bool pressed;
    uint8_t usage;          /* HID keyboard usage */
    uint8_t modifier;       /* HID modifier bits that key adds (Shift for the symbol keys) */
} board_kbd_key_t;
esp_err_t board_kbd_set_raw(bool on);
bool board_kbd_raw(void);
bool board_kbd_get_key(board_kbd_key_t *k);
/* Queue one raw event (testing). With usage and modifier 0, they are those of the key at row/col. */
void board_kbd_inject_key(const board_kbd_key_t *k);
int board_kbd_scan(uint8_t *found, int max);    /* addresses answering on the keyboard bus */
void board_kbd_release(void);               /* leave it as it powers up; called by board_restart() */

/* ---- microSD ---- */
#define BOARD_SD_MOUNT "/sdcard"
esp_err_t board_sd_mount(void);     /* ESP_ERR_TIMEOUT: no card; ESP_FAIL: not FAT/exFAT */
/* Files open at once on the card; 6 unless set. Takes effect at the next mount. */
void board_sd_set_max_files(int n);
/*
 * True while the card is mounted over SPI. A card leaves SPI mode only on a power cycle, and
 * a launcher that mounted it over SPI leaves it so: SD-mode init then gets no answer and the
 * mount falls back to SPI (slower, but the same files).
 */
bool board_sd_is_spi(void);
/* Transfers of a card in SPI mode given up for want of memory since the start: reads, writes and status alike, after all tries.
 * Compare it before and after file work that failed: FatFs reports every reason as the same disk error. */
uint32_t board_sd_nomem_count(void);
/* How often the SDMMC controller (card and ESP32-C6) had stopped and was brought back since the start: by its clock, by
 * a reset, or not at all (sd_bus.c). */
typedef struct {
    unsigned clock, reset, failed;
} board_sdmmc_repairs_t;
void board_sdmmc_repairs(board_sdmmc_repairs_t *out);
/*
 * Call `fn` from esp_restart(), as esp_register_shutdown_handler() does, without using up another of ESP-IDF's five
 * places: all functions given here share one (shutdown.c). The newest is called first; a function given twice is called
 * once, at its first place. Handlers that the app or ESP-IDF registers itself after the first call here (usually
 * sapp_init()'s) run before all of these. A panic calls none. Fails, with an error in the log, when ESP-IDF has no place
 * left (tried again at the next call) or more than eight are given.
 */
esp_err_t board_on_restart(void (*fn)(void));
/*
 * The last thing before a reset that this code does not make through esp_restart() or board_restart(), which do it
 * themselves: stops the DMA of the SD host, the AHB DMA, both USB controllers and the Ethernet MAC, waits until each is
 * off the bus (up to 3 ms) and resets them. Without it a reset can leave their bus dead for every app that
 * follows (bus_quiet.c). Interrupts are off and the other core is stalled afterwards, and the RTC watchdog runs: reset at
 * once, because the chip resets by itself about a second later. Registers only, in IRAM. Returns the masters that did not come
 * to rest, 0 for none.
 */
uint32_t board_bus_quiet(void);
void board_bus_quiet_panic(void);           /* the same first of all in a panic handler: ten seconds instead of one */
/* board_bus_quiet(), then a reset of the digital core. */
void board_core_reset(void) __attribute__((noreturn));
void board_sd_unmount(void);
bool board_sd_mounted(void);
uint64_t board_sd_size_bytes(void);
/* Unmount FAT but keep the card initialised, to hand it over whole (USB mass storage):
 * its sdmmc_card_t, or NULL with no card mounted. From then on board_sd_mounted() is false
 * and mounting is refused until restart. */
void *board_sd_lend(void);

/*
 * Formatting a card as FAT32, cards over 32 GB too: a partition table, 32 KB clusters, both aligned to the card's erase
 * blocks, label SENTINEL. It erases the card, so it takes two calls: show the user what board_sd_look() found and ask, then
 * hand exactly that to board_sd_format().
 */
#include "board_sd_found.h"

/* A card that is not mounted is started and read twice at the lowest speed, which takes about a second. Not from the UI task. Of a mounted
 * one a few sectors are read: after writing files it is still the same. */
void board_sd_look(board_sd_found_t *out);
/*
 * Erase the card that `want` describes. Close every file first. A card that is mounted is unmounted, or the
 * caller did that right after another board_sd_look(). Then the card is looked at again, and unless it is the same card with the same content,
 * nothing is written. `progress` is called from the same task.
 * ESP_OK: formatted, not mounted yet. ESP_FAIL: a write failed; the card is BOARD_SD_UNFINISHED, or as it was if not even the
 * first one worked.
 * With every other error nothing was written: ESP_ERR_NOT_FOUND the card was changed or taken out, ESP_ERR_INVALID_RESPONSE it can't be read,
 * ESP_ERR_INVALID_STATE not one to be formatted, ESP_ERR_INVALID_SIZE too small (under 40 MB) or over 1 TB, ESP_ERR_NO_MEM.
 */
esp_err_t board_sd_format(const board_sd_found_t *want, void (*progress)(void *user, uint32_t done, uint32_t total), void *user);

/*
 * Buffer for bulk card I/O. The SD drivers only do multi-sector transfers into
 * DMA-capable memory; anything else (PSRAM in particular) is silently moved one
 * 512-byte sector at a time, which is roughly ten times slower. Internal RAM first; PSRAM
 * when internal RAM has no block that large any more. Free with free().
 */
void *board_io_buffer(size_t size);
void board_io_force_psram(bool on);     /* test hook: board_io_buffer() as if internal RAM were in pieces */

/* ---- RTC (RX8130) ---- */
bool board_rtc_get(int64_t *unix_time);
bool board_rtc_set(int64_t unix_time);

#ifdef __cplusplus
}
#endif
