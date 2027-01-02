/*
 * The Sentinel look for every app on sapp_gfx: dark, amber accent, flat buttons with no
 * shadow, the same as the launcher. Colour tokens, fonts and metrics, the LVGL theme
 * (gfx_theme_apply, which gfx_init() calls unless CONFIG_SAPP_GFX_THEME is off) and a few
 * helpers for the parts every app builds: label, button, card, text field, header, content area,
 * row of choices, status line, dialog; from v0.28.0, the one-line label, empty state, row button,
 * status button, banner, toast, scrolling list, toolbar divider and dialog spacer; and, from v0.29.0, the
 * Return to Sentinel button (v0.29.0); from v0.30.0, the launcher's list rows (the last blocks below).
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
 * gfx_return_button() is the one function declared here that is not in theme.c (see there).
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

/* A one-time code or a clock in large digits, 48 px. With CONFIG_SAPP_GFX_DIGITS_48 from a font that has only 0-9 and the
 * space (5 KB) in place of LVGL's whole one (97 KB, CONFIG_LV_FONT_MONTSERRAT_48, then not needed). Since v0.43.0. */
#if CONFIG_SAPP_GFX_DIGITS_48
extern const lv_font_t gfx_font_digits_48;
#define GFX_F_CODE (&gfx_font_digits_48)
#elif LV_FONT_MONTSERRAT_48
#define GFX_F_CODE (&lv_font_montserrat_48)
#else
#define GFX_F_CODE GFX_F_XL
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
/* List rows, the launcher's (since v0.30.0): the Library in list mode and the Storage page. */
#define GFX_ROW_H         84    /* a standard row (gfx_list_row): icon tile, title, second line */
#define GFX_ROW_H_COMPACT 64    /* a compact row (gfx_row_button, the theme's lv_list): title and a value */
#define GFX_ROW_ICON      52    /* a standard row's icon tile, and its row action button */
#define GFX_ROW_GAP       10    /* between the standard rows of a list (gfx_list) */
#define GFX_ROW_GAP_COMPACT 16  /* between compact rows (gfx_row_button in a gfx_list, lv_list): the Storage page's */
#define GFX_RADIUS_ROW    14    /* a list row */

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
    GFX_BTN_CHIP,       /* a choice in a row: radius 10, minimum height 48, label F_SM; CHECKED amber; DISABLED
                         * a LINE outline without a fill (EDGE when CHECKED), MUTED text, as a disabled button
                         * matrix or item of one */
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
 * buttons to that row; on its first screen the last one (right-most) is its way out, the Return to
 * Sentinel button (gfx_return_button()). Returns the header. Its children are, in order: the title (child 0),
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

/*
 * ---- helpers added in v0.28.0 ----
 *
 * New API only; nothing above changed. Each lives in its own function in theme.c with its own
 * styles, made on first use, so an app that never calls one links none of it and spends no RAM on
 * it. Each follows docs/design/ui.md of the Sentinel-Tab5 repository (the rule is cited per helper).
 */

/*
 * A label on one line that ends in "..." where the text does not fit (LV_LABEL_LONG_DOT), as wide as
 * its parent (100 %) and one line of its font high: for a status slot, a row's text, a title in a
 * narrow card. The same label gfx_topbar_status() and gfx_status_line() make; a label dots only with a
 * bounded width and a height of one line, and this sets both (and keeps the height when the app
 * changes the font later). In a flex row that shares the width among several children, give it
 * lv_obj_set_flex_grow(label, 1) and a width of 0 instead of the 100 %.
 * Rule: ui.md "Rules every screen follows", 1 (the header's status text is one line that ends in "...").
 */
lv_obj_t *gfx_label_line(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color);

/*
 * An empty state: one sentence ("No networks found.", "Nothing planned") in F_MD, GFX_C_MUTED,
 * centred in `parent` both ways, its text centred; it wraps at 90 % of the parent's width. The label has
 * LV_OBJ_FLAG_IGNORE_LAYOUT, so it stays in the middle of a flex list instead of becoming its
 * first row (a list that holds only this label has nothing else to lay out). `parent` needs a
 * height of its own (a list that grows, a card of fixed height), not LV_SIZE_CONTENT. Delete the
 * returned label (or lv_obj_clean the parent) when the list fills.
 * Rule: ui.md "Cards", empty state: "one centred MUTED sentence".
 */
lv_obj_t *gfx_empty_state(lv_obj_t *parent, const char *text);

/*
 * A compact list row that is also a button: the launcher's Storage page row (since v0.30.0; before, a raised
 * CARD_HI row of 48 px). CARD on the screen, CARD_HI when `parent` is on a card (decided when the row is made,
 * from the first ancestor that paints a background), radius 14 (GFX_RADIUS_ROW), the full width of `parent`,
 * 64 px high (GFX_ROW_H_COMPACT), padding 20 at the sides, 16 between its parts. `text` is the row's
 * main text on the left (F_MD; TEXT, and ACCENT_FG once the row is CHECKED), one line that ends in "..." and
 * takes the free width. `value` (NULL or "" for none) is the secondary text at the right end (F_SM, MUTED; a
 * size, a date, "Saved"; end it with LV_SYMBOL_RIGHT for a row that opens something), whole and never
 * squeezed. `cb` (may be NULL) is called on LV_EVENT_CLICKED. In a gfx_list() compact rows are 16 px apart
 * (GFX_ROW_GAP_COMPACT, the Storage page's): the row has a 6 px bottom margin on top of the list's 10. Pressed
 * is one step lighter (CARD_HI, or LINE on a card); the row is focusable by the keyboard like any button, so its parent needs room for the ring
 * (gfx_list(), or gfx_focus_room() on a container that does not scroll). gfx_row_marker() adds the Storage
 * page's colour square at its left.
 *
 * To mark the chosen row, lv_obj_add_state(row, LV_STATE_CHECKED) and lv_obj_remove_state() to clear:
 * the row turns amber with ACCENT_FG text, and its value follows (ACCENT_FG on amber; MUTED on amber
 * would be 1.5:1). The row is not checkable by touch: do not set LV_OBJ_FLAG_CHECKABLE (a checkable
 * row is a different control to the keyboard). The row's children are the main label (child 0) and, when
 * there is a value, the value label (child 1).
 * Rule: ui.md "Lists": the compact row; "Selected" uses LV_STATE_CHECKED.
 */
lv_obj_t *gfx_row_button(lv_obj_t *parent, const char *text, const char *value, lv_event_cb_t cb, void *user);

/*
 * A button whose fill shows a state: green (OK) or red (BAD) with ACCENT_FG text (9.3:1 on OK, 5.5:1
 * on BAD). A Self Test verdict, an Alerts button that is red while there are alerts. It is an action,
 * not the destructive kind: use GFX_BTN_DANGER for an action that deletes, forgets or erases. Size,
 * padding and font are a normal button's (GFX_BTN_NORMAL: radius 12, 56 high, F_MD); pressed is a
 * darker fill (OK 0x35B97F, BAD 0xE24A50, DANGER's pressed red; ACCENT_FG on them 7.4:1 and 4.7:1); a
 * disabled one is CARD_HI with MUTED text like every button. It is focusable like a button. Use the
 * button as the one of its row that carries the state; the status colours mean status, not decoration.
 * gfx_status_button_set() changes the state of a live one (the keyboard ring and the app's own styles are
 * kept). Rule: ui.md "Colours": text on a coloured background is ACCENT_FG; status colours are status.
 */
typedef enum {
    GFX_SBTN_OK,        /* GFX_C_OK fill */
    GFX_SBTN_BAD,       /* GFX_C_BAD fill */
} gfx_status_btn_t;

lv_obj_t *gfx_status_button(lv_obj_t *parent, const char *text, gfx_status_btn_t state, lv_event_cb_t cb, void *user);
void gfx_status_button_set(lv_obj_t *btn, gfx_status_btn_t state);

/*
 * A banner: a full-width line of a condition in the colour of its kind, with ACCENT_FG text on every
 * kind (INFO 6.5:1, WARN 12.9:1, BAD 5.5:1; white on red is 3.4:1). Radius 16 as a card, at least 56
 * high (GFX_BTN_H), padding 24 at the sides and 12 above and below, text F_MD, centred, wrapping to as many
 * lines as it needs. Not clickable and not focusable. For a condition on the screen (several DHCP servers
 * answered, a wrong mode); the radio panels' own "Licensed Laboratory" banner is separate. Hide it with
 * LV_OBJ_FLAG_HIDDEN when the condition ends (a hidden object takes no room in a flex column).
 * gfx_banner_set() changes the kind and the text of a live one.
 * Rule: ui.md "Status and banners": a BAD background with ACCENT_FG text; "Colours": text on any status
 * colour is ACCENT_FG. The guide gives no size or font for a banner: the height (Ethernet Tap's 56), the
 * radius (a card's), the padding (a card's at the sides, the web .banner's 12 above and below) and F_MD
 * (the body size; Ethernet Tap used F_LG, a title size) are this helper's choices.
 */
typedef enum {
    GFX_BANNER_INFO,    /* GFX_C_INFO */
    GFX_BANNER_WARN,    /* GFX_C_WARN */
    GFX_BANNER_BAD,     /* GFX_C_BAD */
} gfx_banner_kind_t;

lv_obj_t *gfx_banner(lv_obj_t *parent, const char *text, gfx_banner_kind_t kind);
void gfx_banner_set(lv_obj_t *banner, gfx_banner_kind_t kind, const char *text);

/*
 * A toast: a short message that shows for `ms` milliseconds (0: 2000) and removes itself, centred
 * 16 px (GFX_MARGIN) above the bottom of the screen (over the last line of the screen, a status line say),
 * at most 80 % of the screen wide. CARD_HI with a 1 px EDGE border (CARD_HI on BG is only 1.3:1, so the
 * edge marks it), radius 12, text F_MD in TEXT. Not clickable: a touch goes through it. One toast at
 * a time: a new one replaces the one on screen. Returns the toast (the app need not keep it), NULL
 * with no display.
 * It is on lv_layer_sys(), not lv_layer_top(): the keyboard (kbd.c) takes the last visible child of
 * lv_layer_top() for the front-most dialog, so a toast there would take the keyboard focus and Esc from
 * the screen while it shows (and the video window would step aside for it). The system layer is above
 * the top layer, so a toast shows over a dialog.
 * The guide has no toast; look, place and time are this helper's choices (the banner's text size, a
 * dialog's border and radius family, the radio banner's layer).
 */
lv_obj_t *gfx_toast(const char *text, uint32_t ms);

/*
 * A scrolling list: a transparent flex column (gap 10, GFX_ROW_GAP; 8 before v0.30.0) that scrolls vertically, as wide as its parent
 * and growing to fill the height the parent leaves (flex grow 1), with room for the focus ring. The ring
 * (kbd.c: 3 px, 2 px outside the control) would be clipped at the edge of a container that scrolls, and
 * gfx_focus_room() is not for one (it would draw scrolled-out rows). So the list pads its rows in by 6 px
 * on every side, and is 6 px wider than the space on each side (margin -6 sideways), so the rows still end
 * on the edges of the space left and right. Up and down the rows are 6 px inside the space, at the first
 * row and at the last: a margin cannot give that back (LVGL's flex grow ignores the margins of the item it
 * grows), so the first row starts 6 px below the top of the space and the last ends 6 px above its bottom,
 * and whatever follows the list is in its right place. Needs a flex column for a parent (a column of
 * gfx_body(), a card with LV_FLEX_FLOW_COLUMN). The 6 px each side must not be clipped: a card's padding
 * (24) and gfx_body() have room; a plain container that is exactly the list's width needs gfx_focus_room().
 * Add rows with gfx_list_row(), gfx_row_button() or any control; their width is the list's content width. The scrollbar is
 * the theme's. Rule: ui.md "Lists" ("scrolls inside its column") and "Keyboard" ("the focus ring is never
 * clipped").
 */
lv_obj_t *gfx_list(lv_obj_t *parent);

/*
 * A divider between groups in a toolbar row: an 18 px wide, GFX_CHIP_H (48) high box that is not
 * clickable (neither a Tab stop nor a touch target), holding a 2 x 32 px bar in GFX_C_EDGE (LINE is lost on
 * the screen background), radius 1, centred. The row's own gap sits each side of the 18 px. Use it in a
 * row that holds chips (48 high); in a row of 56 px buttons the box is shorter than the buttons and still
 * centred on the row's cross axis in a flex row. Rule: ui.md "Buttons", "Groups in a toolbar".
 */
lv_obj_t *gfx_divider(lv_obj_t *parent);

/*
 * A spacer for a dialog's row of buttons (gfx_dialog_buttons()): it takes all the free width, so the
 * buttons before it stay at the left and the ones after it at the right. Add the destructive action
 * first, then the spacer, then Cancel and the main action:
 *     gfx_button(row, "Delete all", GFX_BTN_DANGER, ...); gfx_dialog_spacer(row);
 *     gfx_button(row, "Cancel", ...);  gfx_button(row, "Save", GFX_BTN_PRIMARY, ...);
 * Zero height, not clickable, no focus; the row's 16 px gap sits each side of it. The last button still
 * ends at the row's right edge. The row is as the dialog made it (this does not change gfx_dialog()).
 * Rule: ui.md "Dialogs": one right-aligned row, Cancel or Close first, then the main action; a
 * destructive action is DANGER. The guide does not place a destructive action at the left; the spacer
 * only makes that possible.
 */
lv_obj_t *gfx_dialog_spacer(lv_obj_t *row);

/* A colour (0xRRGGBB) for a name, stable: the launcher's per-app tile colour (the same FNV-1a hash
 * and eight-colour palette as its ui_color_for), for a header icon that matches the tile. For small
 * touches only: not for text on a card unless the colour passes 4.5:1. */
uint32_t gfx_app_color(const char *name);

/*
 * ---- helpers added in v0.29.0 ----
 *
 * New API only; no function above changed.
 */

/*
 * The app's way out: a button with a house icon and the words "Return to Sentinel" (LV_SYMBOL_HOME
 * "  Return to Sentinel"). gfx_button() makes it a GFX_BTN_NORMAL button, so it looks like every other
 * header button: CARD_HI, 56 px high, radius 12, label F_MD. Add it to the actions row of gfx_topbar() on
 * the app's first screen, last, so it is the right-most button of the header. It is marked with
 * gfx_kbd_mark_escape(), so Esc on that screen presses it (gfx.h, "Esc").
 * With `cb` NULL, a tap (or Esc) calls sapp_return_to_launcher(), which runs the app's sapp_on_exit()
 * functions and restarts into the launcher. An app that must ask or save first passes its own `cb`, called
 * on LV_EVENT_CLICKED with `user` as for gfx_button(), and calls sapp_return_to_launcher() itself when it is
 * ready. Returns the button; its label is child 0. Keep the label as it is: in a header too full for it,
 * move a lesser button into a menu rather than shorten this one.
 * It is in return_btn.c, not theme.c, because it calls sapp_core. The launcher, which compiles theme.c on
 * its own, does not have it: the launcher is where it returns to.
 * Rule: Josh, 2026-12-09 (sentinel-files issue 14): every app's way out is "Return to Sentinel" with a
 * house icon, not "Exit". It replaces the 2026-12-08 rule of an Exit button at the right of the header.
 * The label was first "Return to launcher"; Josh corrected it to "Return to Sentinel" on 2026-12-09, the
 * same day as the rule (v0.29.1). Since v0.29.0.
 */
lv_obj_t *gfx_return_button(lv_obj_t *actions, lv_event_cb_t cb, void *user);


/*
 * ---- helpers added in v0.30.0: list rows ----
 *
 * The launcher's rows for every app (ClickUp CLKUP-3831): gfx_list_row() is the Library in list mode, the
 * compact gfx_row_button() (restyled above) the Storage page. The theme's lv_list has the compact look too.
 * Put rows in a gfx_list(), 10 px apart. Rule: ui.md "Lists".
 */

/*
 * A standard list row, the launcher's Library row in list mode: a button the full width of `parent`, 84 px
 * high (GFX_ROW_H), radius 14, padding 16 at the sides and 16 between its parts; CARD on the screen,
 * CARD_HI on a card (as gfx_row_button()). From the left:
 *   - an icon tile, 52 x 52 (GFX_ROW_ICON), radius 12, in gfx_app_color(title) with the glyph in F_MD
 *     ACCENT_FG. `icon` NULL: no tile. "": the title's initials (gfx_initials(), the launcher's app tile).
 *     Otherwise the text shown, a symbol (LV_SYMBOL_DIRECTORY) or one or two letters. gfx_row_icon() changes
 *     it, its colour, or makes it the "new" tile;
 *   - the title, F_MD, TEXT (ACCENT_FG when CHECKED), over the second line `detail`, F_SM MUTED, 2 px below.
 *     Both are one line that ends in "...". `detail` NULL or "": no second line, and the title centres;
 *   - `value` at the right, F_SM MUTED, whole ("On the Tab5", "1.4 MB", LV_SYMBOL_RIGHT for a chevron);
 *     gfx_row_value_color() gives it a status colour (the Library's green "On the Tab5");
 *   - the row action, when gfx_row_action() adds one.
 * `cb` (may be NULL) is called on LV_EVENT_CLICKED. Pressed is one step lighter. CHECKED makes the row amber,
 * its second line and value ACCENT_FG; DISABLED is CARD_HI with MUTED text, as every button. The whole row is
 * one keyboard focus stop, the row action a second one. A row that shows something but does nothing: pass a
 * NULL `cb` and lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE).
 * Change the texts of a live row (a page of rows reused for the next page) with gfx_list_row_set(). Don't
 * reach into its children: their order is not part of the API.
 */
lv_obj_t *gfx_list_row(lv_obj_t *parent, const char *icon, const char *title, const char *detail, const char *value,
                       lv_event_cb_t cb, void *user);
/* New texts for a gfx_list_row(): NULL keeps one, "" takes the second line or the value away. Ignored on
 * anything else. The icon keeps its glyph; call gfx_row_icon() for a new one. */
void gfx_list_row_set(lv_obj_t *row, const char *title, const char *detail, const char *value);
/*
 * The icon tile of a gfx_list_row(), made if the row has none. `icon` as for gfx_list_row() (NULL keeps the
 * glyph). `color` (0xRRGGBB) fills the tile; gfx_app_color(name) is the launcher's colour for a name, and a
 * kind of item (a folder, a file type) may have a fixed one. `fresh` true is the "new" tile, the launcher's
 * icon of an app that is only in the library: the tile one step off the row (CARD_HI on a CARD row), a 3 px
 * edge in `color`, the glyph in TEXT. Use it for something not installed, not opened or not seen yet.
 */
void gfx_row_icon(lv_obj_t *row, const char *icon, uint32_t color, bool fresh);
/*
 * A row action: a 52 px square button at the right end of a gfx_list_row(), radius 12, one step off the row
 * (CARD_HI on a CARD row, CARD on a raised one), pressed LINE, `symbol` (NULL: LV_SYMBOL_LIST, the launcher's
 * "more") in F_MD MUTED. It opens a menu of the row's actions (ui.md "Row actions"). `cb` is called on its
 * LV_EVENT_CLICKED; a press on it does not press the row. Called again, it changes the symbol and adds `cb`
 * (keep one callback: pass NULL the second time). Hide it with LV_OBJ_FLAG_HIDDEN. Returns the button, NULL
 * when `row` is not a gfx_list_row().
 */
lv_obj_t *gfx_row_action(lv_obj_t *row, const char *symbol, lv_event_cb_t cb, void *user);
/*
 * The Storage page's colour marker on a compact row (gfx_row_button()): a 22 x 22 square, radius 6, in `color`,
 * 20 px from the row's left edge; the text moves 38 px right. Drawn on the row, not a child, so the row's
 * children stay as gfx_row_button() documents. Calling it again changes the colour.
 */
void gfx_row_marker(lv_obj_t *row, uint32_t color);
/*
 * The colour of a row's value (0xRRGGBB), on a gfx_list_row() or a gfx_row_button(): GFX_C_OK for a good
 * state (the Library's "On the Tab5"), GFX_C_WARN, GFX_C_BAD, or GFX_C_MUTED back to the default. For a status
 * only, never decoration. A chosen (amber) row still shows the value in ACCENT_FG, and a
 * pressed compact row in TEXT. Ignored on a row without a value.
 *
 * The rest of a row's look is text the app gives: the Library's SD card before the size of an app that is
 * only in the library is LV_SYMBOL_SD_CARD "  " at the start of `detail`.
 */
void gfx_row_value_color(lv_obj_t *row, uint32_t color);
/* Up to two initials of a name, as the launcher's app tiles show them ("Field Reference" FR, "MeshCore" MC,
 * "files" F); "?" when the name has no letter or digit. `out` gets a terminated string. */
void gfx_initials(const char *name, char out[3]);

/*
 * ---- helpers added in v0.31.0: the way out of a full-screen view ----
 *
 * Rule: Josh, 2026-12-13 ("a tap shows the header for a few seconds"); ui.md "Full-screen views".
 */

#define GFX_FULLSCREEN_MS 3000      /* how long the header shows with no input */

/*
 * For a view whose picture fills the screen with no header: a game, a video, a mirror, one camera. The picture
 * stays clear. A tap on it, or the first Esc, slides the standard header (gfx_topbar(), on lv_layer_top()) down
 * over its top 72 px; Return to Sentinel is its right-most button and has the keyboard focus. Then:
 *   - a second Esc, Enter (on the focused button) or a tap on Return to Sentinel leaves: `leave_cb` as for
 *     gfx_return_button() (NULL: sapp_return_to_launcher(); else your callback with `user`, which leaves when
 *     it is ready, or goes back to the app's previous screen);
 *   - Tab and the arrows move between the header's buttons, as on any header;
 *   - any other key, a tap on the picture, or GFX_FULLSCREEN_MS (3 s) with no touch and no key hide it again.
 *     The key that hides it is used up.
 * Pressing any header button hides the header first, so what the button opens is not under it.
 *
 * `view` is the object that shows the picture (a full-screen container on the view's screen, or the screen
 * itself). This makes it clickable (a tap is a CLICKED, which shows or hides the header) and marks it with
 * gfx_kbd_mark_escape(), so Esc presses it while the header is away. An app that reads keys on the view itself
 * (gfx_kbd_set_raw) hands Esc back (returns false) so that it reaches the view. `title` is the header's title
 * (the game, the camera). `*actions` gets the header's button row: add the view's own buttons there (Back to the
 * camera grid, Menu); Return to Sentinel stays right-most. gfx_topbar_status(bar) adds a status slot.
 * Returns the header, hidden. It is deleted with `view`. While it shows, only the header takes keys.
 *
 * With the gfx_video window (LVGL running): the picture keeps playing under the header. While it shows, the window
 * shows pictures only below its 80 rows (the 72 px header and the 8 it keeps below it for its buttons' focus
 * rings), in the same place and size with their top rows left out; gfx_video_show() goes on returning ESP_OK. (A
 * window with fewer than 16 rows below them steps aside instead, as for a dialog: gfx.h, "Video window".)
 *
 * The focused header button shows the focus ring whenever the header shows, from a tap too.
 *
 * With LVGL paused (gfx_pause(true), the app draws the panel and reads touch and keys itself): call
 * gfx_fullscreen_peek() (with gfx_lock held) on a tap or Esc it reads, and set gfx_fullscreen_on_change(). Its
 * callback gets `shown` true before the header shows: stop drawing there, then gfx_pause(false) (LVGL repaints the
 * view's screen with the header over it). It gets false after the header hides: the drawing task then calls
 * gfx_pause(true) and draws again. The callback runs on the task that showed or hid the header: yours for
 * gfx_fullscreen_peek() and gfx_fullscreen_hide(), the UI task for a tap, a key or the timeout, so on false set a
 * flag for the drawing task. A finger still down when the header shows is not a tap on the picture when it lifts.
 * LVGL shows the view's screen while the header shows: give it the last picture (an lv_image) or a dark
 * background. Since v0.31.0. Not in theme.c: it is in fullscreen.c, with the keyboard and gfx_return_button().
 */
lv_obj_t *gfx_fullscreen_bar(lv_obj_t *view, const char *title, lv_obj_t **actions, lv_event_cb_t leave_cb,
                             void *user);
/* Show the header now, or restart its 3 s when it shows (for a view that reads taps and keys itself). Nothing
 * when the view is not on the screen in front. */
void gfx_fullscreen_peek(lv_obj_t *bar);
/* Hide it now (the view starts something that needs the whole screen). */
void gfx_fullscreen_hide(lv_obj_t *bar);
bool gfx_fullscreen_shown(lv_obj_t *bar);
/* `cb(shown, user)` when the header starts to show and after it hides (not when it is deleted). One per bar. */
typedef void (*gfx_fullscreen_cb_t)(bool shown, void *user);
void gfx_fullscreen_on_change(lv_obj_t *bar, gfx_fullscreen_cb_t cb, void *user);
/* Another time with no input before it hides, in ms (0: GFX_FULLSCREEN_MS). Keep it near 3 s. */
void gfx_fullscreen_timeout(lv_obj_t *bar, uint32_t ms);
/*
 * Which touches on the picture show the header, for a view whose taps are input (a PC's mouse, a DOS game, a
 * keypad). Any of (Josh, 2026-12-13, items fullscreen-touch-input and fullscreen-second-esc, defaults):
 *   GFX_FS_TOUCH_ANY  a tap anywhere on the picture (the default);
 *   GFX_FS_TOUCH_TOP  a tap in the top GFX_FS_TOP_STRIP (24) px, the strip the header slides out of;
 *   GFX_FS_TOUCH_TWO  a tap with two fingers. LVGL sees one finger, so only a view that reads touch itself (LVGL
 *                     paused) can see it: it asks gfx_fullscreen_touch_peeks() and calls gfx_fullscreen_peek().
 * 0: no touch shows it (Esc still does). The helper applies ANY and TOP to taps LVGL sees on the view; a tap on the
 * picture while the header shows always hides it. Set it right after gfx_fullscreen_bar().
 */
enum { GFX_FS_TOUCH_ANY = 1 << 0, GFX_FS_TOUCH_TOP = 1 << 1, GFX_FS_TOUCH_TWO = 1 << 2 };
#define GFX_FS_TOP_STRIP 24
void gfx_fullscreen_touch(lv_obj_t *bar, unsigned touches);
/* For a view that reads touch itself: true when a tap at (x, y) (logical) with `fingers` fingers should show the
 * header, by gfx_fullscreen_touch(). Call gfx_fullscreen_peek() then. */
bool gfx_fullscreen_touch_peeks(lv_obj_t *bar, int x, int y, int fingers);
/*
 * The header button that has the focus when it shows, instead of Return to Sentinel: one in `actions`. For a view
 * reached from another screen whose second Esc goes back there: add Back to the actions, mark it with
 * gfx_kbd_mark_escape() (which wins over Return to Sentinel's mark) and focus it here. Esc, Esc then goes Back, and
 * Return to Sentinel stays right-most, one Right or Tab away. NULL: Return to Sentinel (the default, Josh's rule:
 * Esc, Esc leaves the app).
 */
void gfx_fullscreen_focus(lv_obj_t *bar, lv_obj_t *obj);
/* A header button that keeps the header up (Prev and Next stepping through cameras): its action runs, the header
 * stays, and its 3 s start again. Other buttons hide the header before their action. */
void gfx_fullscreen_button_stay(lv_obj_t *btn, bool stay);

#ifdef __cplusplus
}
#endif
