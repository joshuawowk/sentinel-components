/*
 * The Sentinel look for every app on sapp_gfx: dark, amber accent, flat buttons with no
 * shadow, the same as the launcher. Colour tokens, fonts and metrics, the LVGL theme
 * (gfx_theme_apply, which gfx_init() calls unless CONFIG_SAPP_GFX_THEME is off) and a few
 * helpers for the parts every app builds: label, button, card, text field, header, content area,
 * row of choices, status line, dialog.
 *
 * The screen frame (1280x720; the numbers follow the screen size when it is rotated):
 *
 *     y   0..72   header: gfx_topbar(). Its buttons start 16 px from the top (GFX_MARGIN) and are 56 high.
 *     y  72..88   gap
 *     y  88..704  content: gfx_body(). x = 24..1256 (GFX_PAD from each side)
 *     y 704..720  bottom margin: 16 px (GFX_MARGIN), the same as the top
 *
 * Every screen is built as gfx_topbar(screen) and gfx_body(screen). A multi-column screen puts
 * its columns in the body, and each column's last card or list ends on the body's bottom (y = 704);
 * a column's cards stretch with lv_obj_set_flex_grow to get there.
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
#define GFX_TOP_H         72    /* header height: GFX_MARGIN above its 56 px buttons */
#define GFX_MARGIN        16    /* top and bottom margin of the screen; the gap between header and body */
#define GFX_PAD           24    /* screen and card padding; the side margin of the body */
#define GFX_GAP           16
#define GFX_BTN_PAD_X     26    /* horizontal padding of a button (the launcher's ui_button) */
#define GFX_CHIP_PAD_X    18    /* horizontal padding of a chip: the least any button or chip has each side */

/*
 * Make `disp` look like the launcher: LVGL's default theme in dark mode with amber as its
 * primary colour, and on top of it the Sentinel styles for every widget class the app's LVGL
 * configuration has (screen, containers, button, text area, dropdown, keyboard, switch, slider,
 * bar, arc, checkbox, roller, list, table, message box, tab view, spinner, chart).
 * gfx_init() calls it before the first draw; an app only calls it itself with
 * CONFIG_SAPP_GFX_THEME off. Calling it again for the same display does nothing.
 * Focus: the Tab5 Keyboard's ring (kbd.c) is the only one; the theme takes LVGL's own off.
 * A button matrix (lv_buttonmatrix, not the keyboard) has min_height GFX_CHIP_H: LVGL sizes its
 * items as the matrix's height divided by its rows and has no item minimum, so a one-row matrix's
 * items are never shorter than 48. For r rows, the app sets the height (at least
 * r * GFX_CHIP_H + (r - 1) * 8, the theme's row gap). The keyboard keeps its own sizing.
 */
void gfx_theme_apply(lv_display_t *disp);

/* ---- helpers ---- */

/* A label with a font and a colour (0xRRGGBB). */
lv_obj_t *gfx_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color);

/*
 * Same look as the launcher's buttons: pad 26x14, minimum height 56, radius 12, label F_MD. A chip
 * (GFX_BTN_CHIP) has pad 18 at each side. Every kind keeps at least 18 px (GFX_CHIP_PAD_X) of
 * padding each side of its text. An app must not set a width narrower than the text plus that
 * padding (lv_obj_set_width on a button or chip, or a column too narrow for it): let the button
 * size itself, or give it room, or stack it (see gfx_chip_row for rows of choices).
 */
typedef enum {
    GFX_BTN_NORMAL,     /* CARD_HI; pressed LINE; CHECKED amber */
    GFX_BTN_PRIMARY,    /* amber with ACCENT_FG text; pressed ACCENT_PR */
    GFX_BTN_DANGER,     /* red with ACCENT_FG text */
    GFX_BTN_GHOST,      /* no background, TEXT; pressed CARD_HI */
    GFX_BTN_CHIP,       /* a choice in a row: radius 10, minimum height 48, label F_SM; CHECKED amber */
} gfx_btn_kind_t;

/* A button with a centred label; `cb` (may be NULL) is called on LV_EVENT_CLICKED. In a row made by
 * gfx_chip_row() it also grows to share the row (see there). */
lv_obj_t *gfx_button(lv_obj_t *parent, const char *text, gfx_btn_kind_t kind, lv_event_cb_t cb, void *user);

/* Give a button the app already made one of the kinds. It removes the button's other styles, so
 * call it right after lv_button_create(); a style the app sets after it wins, as usual. (A button in
 * a gfx_chip_row() keeps its flex grow through it.) The colours
 * come from the button's styles, so the label (text left unset) follows the button's state: a
 * CHECKED chip turns amber and its text turns ACCENT_FG. It may be called again on a live button
 * (Run turning into a DANGER Stop): the keyboard focus ring (the shared style kbd.c puts on a
 * control at LV_STATE_FOCUSED) is kept through the restyle. Styles the app set locally are lost
 * as before. */
void gfx_style_button(lv_obj_t *btn, gfx_btn_kind_t kind);

/* A card: CARD, radius 16, padding 24, border 1 LINE; it does not scroll. gfx_style_card, like
 * gfx_style_button, keeps the keyboard focus ring of an object that has one. */
lv_obj_t *gfx_card(lv_obj_t *parent);
void gfx_style_card(lv_obj_t *obj);

/* A text area as the theme styles one (for an app that removed the styles from it). It adds styles
 * and removes none, so the focus ring is untouched; calling it twice on one field adds them twice. */
void gfx_style_field(lv_obj_t *textarea);

/*
 * The standard header: full width, height GFX_TOP_H (72), padding 24 at the sides and 16 (GFX_MARGIN)
 * at the top, BG. Its row of buttons (56 high, GFX_BTN_H) starts 16 px from the top of the
 * screen and ends at y = 72; the title (F_XL) and the status slot are vertically centred on the
 * buttons. The title is on the left and, right-aligned, a transparent row for the app's header
 * buttons (gap 16) is stored in *actions when `actions` is not NULL. The app adds its own
 * buttons to that row, Exit last (right-most). Returns the header. Its children are, in order: the title (child 0),
 * the status slot (child 1, see gfx_topbar_status), the actions row (child 2). The header and the
 * row have gfx_focus_room() done, so a focus ring on a button is not clipped.
 */
lv_obj_t *gfx_topbar(lv_obj_t *parent, const char *title, lv_obj_t **actions);

/*
 * The header's status slot, between the title and the actions: for a path, a date and a status, a
 * message. A transparent column, vertically centred, left-aligned, with 16 px of padding at each side (so
 * its text is 16 px from the title and from the actions), taking all the room the title and the
 * actions leave; it clips and does not scroll. Add labels to it
 * (gfx_label(slot, ...)): each label added becomes one line that ends in "..." where the text does
 * not fit (long mode DOT, width 100 %, height one line of its font), so long text never pushes the
 * actions off. Other children are the app's to size.
 *
 * The slot exists from gfx_topbar() but stays hidden, and the title grows to fill the bar as it
 * always did, until this function is first called: an app that never calls it gets the same
 * layout as before. The first call shows the slot; the title then takes its text's width, at most
 * what the actions leave (ending in "..." beyond that), and the slot the rest. A slot with no
 * children takes the space and draws nothing. Returns NULL when `bar` is not a gfx_topbar().
 * The slot clips, so a focusable control inside it needs gfx_focus_room(slot) (and the same height
 * as its row) for its ring.
 */
lv_obj_t *gfx_topbar_status(lv_obj_t *bar);

/*
 * The content area of a screen: a transparent, non-scrolling container with no padding and no
 * border, at x = 24 (GFX_PAD), y = 88 (GFX_TOP_H + GFX_MARGIN), as wide as `screen` less 24 px at each
 * side and as high as it less 88 px at the top and 16 px (GFX_MARGIN) at the bottom: on 1280x720,
 * (24, 88) to (1256, 704). The size comes from `screen` as it is now, so a rotated screen gets its
 * own numbers. Call it with the screen (or a full-screen container that is not a flex or grid
 * container, because the position is set by hand), after gfx_topbar(). Build the columns of the screen in
 * it; give it a flex flow and gap (lv_obj_set_flex_flow, lv_obj_set_style_pad_column(body,
 * GFX_GAP, 0)) when it holds columns, and let each column end on its bottom. Like the header it
 * has gfx_focus_room(), so a focus ring on a control at its edge is not clipped.
 */
lv_obj_t *gfx_body(lv_obj_t *screen);

/*
 * A row of choices (chips, options, a "1 min / 5 min / 15 min" picker) that fills its column: full
 * width, transparent, gap 8, height of its content. Every child added to it gets flex grow 1, so
 * the children share the width equally; a row of four chips in a 600 px column has four chips of 148 px.
 * Add the chips with gfx_button(row, text, GFX_BTN_CHIP, cb, user) (or any object: the grow is set
 * on whatever is created in the row, and gfx_style_button() on a button in the row keeps it).
 * Do not set a width on a child. Each chip's text keeps 18 px of padding at each side, so the row
 * needs room for its longest text plus 36 px times the number of chips; for more choices than fit,
 * use two rows. It has gfx_focus_room(), so a focus ring is not clipped.
 */
lv_obj_t *gfx_chip_row(lv_obj_t *parent);

/*
 * A status or count line ("Ping finished.", "24 items"): the last line of the column it belongs to,
 * directly under it. A full-width label, text right-aligned, F_SM, GFX_C_MUTED, one line
 * that ends in "..." where the text does not fit. Set its text and colour with gfx_status_set().
 */
typedef enum {
    GFX_ST_MUTED,   /* GFX_C_MUTED: a count, an idle note */
    GFX_ST_OK,      /* GFX_C_OK: done, good */
    GFX_ST_WARN,    /* GFX_C_WARN */
    GFX_ST_INFO,    /* GFX_C_INFO */
    GFX_ST_BAD,     /* GFX_C_BAD: an error. Red text is for BG or CARD only (4.90:1 or more); the line is not on CARD_HI */
} gfx_status_kind_t;

lv_obj_t *gfx_status_line(lv_obj_t *parent);
/* Set the text (NULL is empty) and its colour. `line` NULL is ignored. */
void gfx_status_set(lv_obj_t *line, gfx_status_kind_t kind, const char *text);

/*
 * Room for the keyboard focus ring: the ring (kbd.c) is drawn 2 to 5 px outside a control, and a
 * container exactly as tall (or wide) as its children clips it. This lets `obj` draw its children
 * up to 8 px beyond its edge (LV_OBJ_FLAG_OVERFLOW_VISIBLE and an extended draw size). For a row of
 * buttons, a button bar, a header: gfx_topbar() and gfx_dialog_buttons() already do it for theirs.
 * Safe to call more than once. A parent that also fits its child exactly clips the ring there; call
 * it on that parent too. Not for a container that scrolls: it would draw scrolled-out children
 * beyond its edge.
 */
void gfx_focus_room(lv_obj_t *obj);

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

/*
 * A form dialog's body: a column for its fields (gap 20) between the title and the button row, which
 * scrolls when the card would not fit. Call it on a card from gfx_dialog(), after the title and before
 * gfx_dialog_buttons(); add the fields to what it returns. The card then stays centred at its natural
 * height, at most the screen less 16 px (GFX_MARGIN) above and below: a taller card is cut to that,
 * and its body takes what is left and scrolls, so the title and the buttons stay in view. The body
 * reaches 8 px past the card's content on each side (margin -8, padding 8), so the keyboard focus ring
 * of a full-width field is not clipped and the fields still line up with the title. Calling it again
 * on the same card returns the same body. Since v0.28.0; gfx_dialog() itself is unchanged.
 */
lv_obj_t *gfx_dialog_body(lv_obj_t *card);
/*
 * Keep a form dialog clear of an on-screen keyboard. While `kb` shows (neither it nor a parent is
 * hidden), the card sits 16 px from the top and ends at least 16 px above the keyboard's top edge, its
 * body cut and scrolling if it must be, with the field the keyboard types into scrolled into view. When
 * `kb` is hidden, whoever hides it (the app, sapp_gfx while the Tab5 Keyboard is attached), or deleted,
 * the card is centred again. The card follows before the next frame is drawn: nothing to call on show
 * or hide. The room comes from where `kb` actually is, so any height works.
 *
 * `card` must have a gfx_dialog_body(). `kb` must not be inside the card: create it on the shade
 * (lv_obj_get_parent(card)) or on lv_layer_top(). Either wrong returns false and changes nothing. NULL
 * `kb` stops following one. The app still shows the keyboard on a field's CLICKED (not on FOCUSED, and
 * not while gfx_kbd_present()), and hides it on its READY and CANCEL. Since v0.28.0.
 */
bool gfx_dialog_keyboard(lv_obj_t *card, lv_obj_t *kb);

/* A colour (0xRRGGBB) for a name, stable: the launcher's per-app tile colour (the same FNV-1a hash
 * and eight-colour palette as its ui_color_for), for a header icon that matches the tile. For small
 * touches only: not for text on a card unless the colour passes 4.5:1. */
uint32_t gfx_app_color(const char *name);

#ifdef __cplusplus
}
#endif
