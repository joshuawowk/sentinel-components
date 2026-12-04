/*
 * USB keyboard reports to keys, characters and lines, with no ESP-IDF dependency (unit-tested
 * on a PC, tests/host/test_kbdrep.c). Usages are the HID Keyboard/Keypad page (0x07).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KR_MOD_CTRL  0x11   /* left or right */
#define KR_MOD_SHIFT 0x22
#define KR_MOD_ALT   0x44
#define KR_MOD_GUI   0x88

typedef struct {
    uint8_t usage;      /* 0x04 'a' .. 0xE7; modifiers alone give no event */
    uint8_t mods;       /* the report's modifier byte when the key went down or up */
    bool down;
} kr_event_t;

/* What the previous report held, to find the keys that changed. */
typedef struct {
    uint8_t keys[6];
    uint8_t mods;
    bool caps;          /* Caps Lock, toggled by its key-down */
} kr_state_t;

void kr_reset(kr_state_t *s);

/*
 * One input report. `len` 8 is the boot layout (modifiers, reserved, six keys); a longer report
 * whose first byte is a report ID (`has_id`) is read after that byte. A report full of 0x01
 * (phantom state: too many keys) changes nothing. Releases come before presses. Returns the
 * number of events written to `ev` (at most `max`), or -1 for a report too short to be one.
 */
int kr_feed(kr_state_t *s, const uint8_t *rep, size_t len, bool has_id, kr_event_t *ev, int max);

/*
 * The character a key types on a US layout: printable ASCII, '\n' for Enter (and keypad Enter),
 * '\t' for Tab, '\b' for Backspace, 0x1B for Escape, 0 for keys that type nothing (arrows,
 * function keys) and for any key with Ctrl, Alt or GUI held. Keypad digits type digits (Num Lock
 * is assumed on: a scanner sends them for "Alt codes" and leading zeros).
 */
char kr_char(uint8_t usage, uint8_t mods, bool caps);

/*
 * Whether a HID report descriptor describes a keyboard (Generic Desktop, usage Keyboard), and
 * whether its reports start with a report ID. For devices without the boot interface subclass:
 * many barcode scanners are plain report-protocol keyboards.
 */
bool kr_desc_keyboard(const uint8_t *desc, size_t len, bool *has_id);

/*
 * Lines typed on one keyboard: a barcode scanner in keyboard mode types the code and Enter (or
 * Tab), far faster than a person.
 */
#define KR_LINE_MAX 256

typedef struct {
    char text[KR_LINE_MAX];
    size_t len;
    bool overflow;          /* characters past KR_LINE_MAX - 1 were dropped */
    bool done;              /* the last character ended the line */
    int64_t first_us, last_us;
    uint32_t gaps_us_max;   /* longest pause between two keys of the line, Enter included */
} kr_line_t;

void kr_line_reset(kr_line_t *l);

/*
 * One typed character at time `t_us`. Backspace removes the last character, Escape drops the
 * line, other control characters are ignored. Returns true when Enter or Tab ends a line that
 * is not empty: the line is then in `l` (kr_line_fast() tells whether a scanner typed it) until
 * the next call, which starts a new one.
 */
bool kr_line_char(kr_line_t *l, char ch, int64_t t_us);

/* True if the finished line came at scanner speed: at least 4 characters, none of the pauses
 * between them longer than `max_gap_us` (a person needs well over 30 ms per key). */
bool kr_line_fast(const kr_line_t *l, uint32_t max_gap_us);

#ifdef __cplusplus
}
#endif
