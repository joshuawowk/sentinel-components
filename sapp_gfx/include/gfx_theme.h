/*
 * The Sentinel look for every app on sapp_gfx: dark, amber accent, flat buttons with no
 * shadow, the same as the launcher. Colour tokens, fonts and metrics, the LVGL theme
 * (gfx_theme_apply, which gfx_init() calls unless CONFIG_SAPP_GFX_THEME is off) and a few
 * helpers for the parts every app builds: label, button, card, text field, header, dialog.
 *
 * Pure LVGL: no ESP-IDF header here or in theme.c, so the launcher compiles theme.c directly.
 * All functions run on the UI task or with gfx_lock held, like any LVGL call.
 *
 * The tokens are prefixed GFX_ because many apps define their own C_* macros.
 */
#pragma once
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- colours (0xRRGGBB; wrap in lv_color_hex()) ---- */
#define GFX_C_BG        0x0D1014    /* screen */
#define GFX_C_RAIL      0x12161C    /* side rails, keyboard background */
#define GFX_C_CARD      0x1A1F27    /* cards, dialogs, fields */
#define GFX_C_CARD_HI   0x242B36    /* buttons, raised rows */
#define GFX_C_LINE      0x2C3440    /* dividers, card borders, pressed button, bar and slider track */
#define GFX_C_EDGE      0x6B7686    /* edges that identify a control: field, checkbox box, switch off-track */
#define GFX_C_TEXT      0xE8ECF1
#define GFX_C_MUTED     0x8A94A3    /* secondary text, placeholders; also an "off" status icon, never GFX_C_LINE
                                     * (1.52:1 on BG) */
#define GFX_C_ACCENT    0xF5A524    /* amber: primary buttons, checked, selected, focused field, indicators */
#define GFX_C_ACCENT_PR 0xD98E12    /* pressed primary */
#define GFX_C_ACCENT_FG 0x1A1204    /* text on amber and on red */
#define GFX_C_OK        0x3FCF8E    /* status: good */
#define GFX_C_BAD       0xF2555A    /* status: error. Red is a background with ACCENT_FG text (danger button,
                                     * banner; white is 3.37:1), or text on CARD or BG (4.90:1 or more). Never
                                     * text on CARD_HI (4.22:1) or LINE. */
#define GFX_C_WARN      0xFFD166    /* status: warning */
#define GFX_C_INFO      0x4C9AFF    /* status: information */

/* ---- fonts (an app without one of the Montserrat sizes gets LVGL's default font for it) ---- */
#if LV_FONT_MONTSERRAT_16
#define GFX_F_SM (&lv_font_montserrat_16)
#else
#define GFX_F_SM LV_FONT_DEFAULT
#endif
#if LV_FONT_MONTSERRAT_20
#define GFX_F_MD (&lv_font_montserrat_20)   /* body, buttons */
#else
#define GFX_F_MD LV_FONT_DEFAULT
#endif
#if LV_FONT_MONTSERRAT_24
#define GFX_F_LG (&lv_font_montserrat_24)   /* dialog and section titles */
#else
#define GFX_F_LG LV_FONT_DEFAULT
#endif
#if LV_FONT_MONTSERRAT_32
#define GFX_F_XL (&lv_font_montserrat_32)   /* screen titles */
#else
#define GFX_F_XL LV_FONT_DEFAULT
#endif

/* ---- metrics (pixels) ---- */
#define GFX_RADIUS        12    /* buttons, fields */
#define GFX_RADIUS_CHIP   10
#define GFX_RADIUS_CARD   16
#define GFX_RADIUS_DIALOG 20
#define GFX_BTN_H         56    /* button minimum height */
#define GFX_CHIP_H        48
#define GFX_TOP_H         68    /* header height */
#define GFX_PAD           24    /* screen and card padding */
#define GFX_GAP           16

/*
 * Make `disp` look like the launcher: LVGL's default theme in dark mode with amber as its
 * primary colour, and on top of it the Sentinel styles for every widget class the app's LVGL
 * configuration has (screen, containers, button, text area, dropdown, keyboard, switch, slider,
 * bar, arc, checkbox, roller, list, table, message box, tab view, spinner, chart).
 * gfx_init() calls it before the first draw; an app only calls it itself with
 * CONFIG_SAPP_GFX_THEME off. Calling it again for the same display does nothing.
 * Focus: the Tab5 Keyboard's ring (kbd.c) is the only one; the theme takes LVGL's own off.
 */
void gfx_theme_apply(lv_display_t *disp);

/* ---- helpers ---- */

/* A label with a font and a colour (0xRRGGBB). */
lv_obj_t *gfx_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color);

/* Same look as the launcher's buttons: pad 26x14, minimum height 56, radius 12, label F_MD. */
typedef enum {
    GFX_BTN_NORMAL,     /* CARD_HI; pressed LINE; CHECKED amber */
    GFX_BTN_PRIMARY,    /* amber with ACCENT_FG text; pressed ACCENT_PR */
    GFX_BTN_DANGER,     /* red with ACCENT_FG text */
    GFX_BTN_GHOST,      /* no background, TEXT; pressed CARD_HI */
    GFX_BTN_CHIP,       /* a choice in a row: radius 10, minimum height 48, label F_SM; CHECKED amber */
} gfx_btn_kind_t;

/* A button with a centred label; `cb` (may be NULL) is called on LV_EVENT_CLICKED. */
lv_obj_t *gfx_button(lv_obj_t *parent, const char *text, gfx_btn_kind_t kind, lv_event_cb_t cb, void *user);

/* Give a button the app already made one of the kinds. It removes the button's other styles, so
 * call it right after lv_button_create(); a style the app sets after it wins, as usual. The colours
 * come from the button's styles, so the label (text left unset) follows the button's state: a
 * CHECKED chip turns amber and its text turns ACCENT_FG. */
void gfx_style_button(lv_obj_t *btn, gfx_btn_kind_t kind);

/* A card: CARD, radius 16, padding 24, border 1 LINE; it does not scroll. */
lv_obj_t *gfx_card(lv_obj_t *parent);
void gfx_style_card(lv_obj_t *obj);

/* A text area as the theme styles one (for an app that removed the styles from it). */
void gfx_style_field(lv_obj_t *textarea);

/*
 * The standard header: full width, height 68, padding 24 at the sides, BG; the title (F_XL) on
 * the left and, right-aligned, a transparent row for the app's header buttons (gap 16), which
 * is stored in *actions when `actions` is not NULL. The app adds its own buttons to that row,
 * Exit last (right-most). Returns the header.
 */
lv_obj_t *gfx_topbar(lv_obj_t *parent, const char *title, lv_obj_t **actions);

/*
 * A dialog: a card `width` pixels wide, centered on lv_layer_top() over a 60 % black shade that
 * swallows touches. CARD, radius 20, padding 32, 20 between rows, border 1 LINE; `title` (may be
 * NULL) is its first row (F_LG). Returns the card; its parent is the shade, so deleting the
 * parent closes the dialog.
 */
lv_obj_t *gfx_dialog(const char *title, int width);
/* The dialog's row of buttons: full width, gap 16, right-aligned. Add Cancel/Close first, then the
 * main action. */
lv_obj_t *gfx_dialog_buttons(lv_obj_t *card);

/* A colour (0xRRGGBB) for a name, stable: the launcher's per-app tile colour (the same FNV-1a hash
 * and eight-colour palette as its ui_color_for), for a header icon that matches the tile. For small
 * touches only: not for text on a card unless the colour passes 4.5:1. */
uint32_t gfx_app_color(const char *name);

#ifdef __cplusplus
}
#endif
