/*
 * The Sentinel theme for sapp_gfx and its helpers. See gfx_theme.h.
 *
 * Why it exists: with LVGL's default theme in its light mode every lv_button has a grey shadow
 * (50 %, 3 px wide, 4 px down) that shows as a fringe around dark buttons, and widgets an app does
 * not restyle (text areas, dropdowns, the keyboard, switches, sliders, checkboxes, disabled
 * buttons) render white or light grey. gfx_theme_apply() runs LVGL's default theme in dark mode as
 * the parent and adds a child theme with the Sentinel styles, which win over the base.
 *
 * LVGL picks a style by the most specific state first, so a style on a plain state beats one on a
 * more specific state only when the more specific one does not set that property. The default theme
 * darkens a pressed widget and greys a disabled one with a recolor; every state style below sets
 * recolor_opa to 0 so the colour it names is the colour drawn.
 *
 * No ESP-IDF header here: the launcher compiles this file directly.
 */
#include <stdbool.h>
#include <stddef.h>
#include "lvgl.h"
#include "lvgl_private.h"       /* lv_theme_t is private in LVGL 9.4 */
#include "gfx_theme.h"

#define COL(h) lv_color_hex(h)

/* A button or chip keeps at least 18 px of padding each side of its text. */
_Static_assert(GFX_CHIP_PAD_X >= 18 && GFX_BTN_PAD_X >= GFX_CHIP_PAD_X, "button padding");
/* The header's buttons start GFX_MARGIN from the top and end where the header does. */
_Static_assert(GFX_TOP_H == GFX_MARGIN + GFX_BTN_H, "header height");
#define GFX_C_BAD_PR 0xE24A50   /* pressed danger button: darker than BAD, still 4.5:1 with ACCENT_FG */
#define GFX_C_OK_PR  0x35B97F   /* pressed OK status button: darker than OK, 7.4:1 with ACCENT_FG */

/* A button's colours: one style per state. */
typedef struct {
    lv_style_t base, pressed, checked, checked_pressed, disabled;
} btn_set_t;

static struct {
    bool ready;                 /* the styles below are initialised (once) */
    lv_style_t scr, scrollbar, obj;
    lv_style_t chip_dis_on;     /* a disabled chip that is chosen */
    btn_set_t normal, chip, primary, danger, ghost, keykey, dd;
    lv_style_t shape_btn, shape_chip, shape_theme;
    lv_style_t card, dialog;
    lv_style_t field, field_focus, field_dis, field_cursor, field_ph;
    lv_style_t dd_box, dd_sym, dd_list;
    lv_style_t kb, kb_item, bm;
    lv_style_t sw, sw_on, sw_dis, sw_ind_on, sw_knob, sw_knob_dis;
    lv_style_t track, indicator, knob, arc_track, arc_ind;
    lv_style_t cb_text_dis, cb_box, cb_on, cb_pr, cb_on_pr, cb_dis;
    lv_style_t roller, roller_sel;
    lv_style_t list, list_btn, list_btn_flat, list_btn_flat_pr, list_btn_raised, list_btn_raised_pr, list_text;
    lv_style_t table, cell, cell_pr;
    lv_style_t mb, mb_header, mb_content, mb_footer;
    lv_style_t tv, tab_bar, tab_btn, tab_btn_on;
    lv_style_t chart;
} S;

static lv_theme_t s_theme;      /* the child theme (the display points at it) */
static lv_display_t *s_disp;    /* the display gfx_theme_apply() was done for */

/* ------------------------------------------------------------------ style building */

static void bgfg(lv_style_t *s, uint32_t bg, uint32_t fg)
{
    lv_style_init(s);
    lv_style_set_bg_color(s, COL(bg));
    lv_style_set_bg_opa(s, LV_OPA_COVER);
    lv_style_set_text_color(s, COL(fg));
    lv_style_set_recolor_opa(s, LV_OPA_TRANSP);
}

/* Room for the keyboard focus ring (kbd.c draws it 2 to 5 px outside a control) in a list that scrolls. */
#define GFX_ROW_RING_ROOM 6

/* The surface a list row sits on: the first ancestor from `o` up that paints its background. Rows are CARD
 * on the screen (BG), as the launcher's; on a CARD (a card, a dialog) they are raised to CARD_HI, or they
 * would not show. Decided when the row is made, from the styles its parents have then. */
static bool row_on_card(lv_obj_t *o)
{
    for (; o; o = lv_obj_get_parent(o)) {
        if (lv_obj_get_style_bg_opa(o, LV_PART_MAIN) >= LV_OPA_COVER) {
            lv_color_t c = lv_obj_get_style_bg_color(o, LV_PART_MAIN);
            return ((uint32_t)c.red << 16 | (uint32_t)c.green << 8 | c.blue) == GFX_C_CARD;
        }
    }
    return false;
}

static void set_init(btn_set_t *b, uint32_t bg, uint32_t fg, uint32_t bg_pr, uint32_t bg_on, uint32_t fg_on,
                     uint32_t bg_on_pr)
{
    bgfg(&b->base, bg, fg);
    bgfg(&b->pressed, bg_pr, fg);
    bgfg(&b->checked, bg_on, fg_on);
    bgfg(&b->checked_pressed, bg_on_pr, fg_on);
    /* Disabled: the raised fill with MUTED text, so it still reads as a button on a CARD (a CARD fill
     * there showed only its grey label). MUTED on CARD_HI is 4.6:1. */
    bgfg(&b->disabled, GFX_C_CARD_HI, GFX_C_MUTED);
}

static void set_add(lv_obj_t *o, const btn_set_t *b, lv_style_selector_t part)
{
    lv_obj_add_style(o, &b->base, part);
    lv_obj_add_style(o, &b->pressed, part | LV_STATE_PRESSED);
    lv_obj_add_style(o, &b->checked, part | LV_STATE_CHECKED);
    lv_obj_add_style(o, &b->checked_pressed, part | LV_STATE_CHECKED | LV_STATE_PRESSED);
    lv_obj_add_style(o, &b->disabled, part | LV_STATE_DISABLED);
}

static void init_buttons(void)
{
    /* NORMAL: CARD_HI; a CHECKED one (a chip that is on, a tab) is amber. */
    set_init(&S.normal, GFX_C_CARD_HI, GFX_C_TEXT, GFX_C_LINE, GFX_C_ACCENT, GFX_C_ACCENT_FG, GFX_C_ACCENT_PR);
    /* A chip and a button matrix's item: the same, but a disabled one is an outline without a fill. Among the
     * choices of a row the fill is what says "can be tapped"; a greyed label alone did not (issue 128). */
    set_init(&S.chip, GFX_C_CARD_HI, GFX_C_TEXT, GFX_C_LINE, GFX_C_ACCENT, GFX_C_ACCENT_FG, GFX_C_ACCENT_PR);
    lv_style_set_bg_opa(&S.chip.disabled, LV_OPA_TRANSP);
    lv_style_set_border_color(&S.chip.disabled, COL(GFX_C_LINE));
    lv_style_set_border_width(&S.chip.disabled, 1);
    lv_style_set_pad_hor(&S.chip.disabled, GFX_CHIP_PAD_X - 1);     /* with the border: the width does not change */
    lv_style_init(&S.chip_dis_on);                                  /* the chosen one still shows which it is */
    lv_style_set_border_color(&S.chip_dis_on, COL(GFX_C_EDGE));
    set_init(&S.primary, GFX_C_ACCENT, GFX_C_ACCENT_FG, GFX_C_ACCENT_PR, GFX_C_ACCENT, GFX_C_ACCENT_FG,
             GFX_C_ACCENT_PR);
    set_init(&S.danger, GFX_C_BAD, GFX_C_ACCENT_FG, GFX_C_BAD_PR, GFX_C_BAD, GFX_C_ACCENT_FG, GFX_C_BAD_PR);
    set_init(&S.ghost, GFX_C_BG, GFX_C_TEXT, GFX_C_CARD_HI, GFX_C_ACCENT, GFX_C_ACCENT_FG, GFX_C_ACCENT_PR);
    lv_style_set_bg_opa(&S.ghost.base, LV_OPA_TRANSP);
    lv_style_set_bg_opa(&S.ghost.disabled, LV_OPA_TRANSP);
    /* Keys of the on-screen keyboard: the control keys are the CHECKED ones, a pressed key is amber. */
    set_init(&S.keykey, GFX_C_CARD_HI, GFX_C_TEXT, GFX_C_ACCENT, GFX_C_LINE, GFX_C_TEXT, GFX_C_ACCENT);
    lv_style_set_text_color(&S.keykey.pressed, COL(GFX_C_ACCENT_FG));
    lv_style_set_text_color(&S.keykey.checked_pressed, COL(GFX_C_ACCENT_FG));
    /* A dropdown is CHECKED while its list is open: it stays as it is. */
    set_init(&S.dd, GFX_C_CARD_HI, GFX_C_TEXT, GFX_C_LINE, GFX_C_CARD_HI, GFX_C_TEXT, GFX_C_LINE);

    /* The launcher's ui_button and chip_button. */
    lv_style_init(&S.shape_btn);
    lv_style_set_radius(&S.shape_btn, GFX_RADIUS);
    lv_style_set_pad_hor(&S.shape_btn, GFX_BTN_PAD_X);
    lv_style_set_pad_ver(&S.shape_btn, 14);
    lv_style_set_min_height(&S.shape_btn, GFX_BTN_H);
    lv_style_set_text_font(&S.shape_btn, GFX_F_MD);
    lv_style_init(&S.shape_chip);
    lv_style_set_radius(&S.shape_chip, GFX_RADIUS_CHIP);
    lv_style_set_pad_hor(&S.shape_chip, GFX_CHIP_PAD_X);
    lv_style_set_min_height(&S.shape_chip, GFX_CHIP_H);
    lv_style_set_text_font(&S.shape_chip, GFX_F_SM);
    /* What every lv_button gets from the theme (the padding stays LVGL's): flat, no border. */
    lv_style_init(&S.shape_theme);
    lv_style_set_radius(&S.shape_theme, GFX_RADIUS);
    lv_style_set_border_width(&S.shape_theme, 0);
    lv_style_set_shadow_width(&S.shape_theme, 0);
    lv_style_set_shadow_opa(&S.shape_theme, LV_OPA_TRANSP);
}

static void init_styles(void)
{
    if (S.ready) {
        return;
    }
    S.ready = true;

    init_buttons();

    lv_style_init(&S.scr);
    lv_style_set_bg_color(&S.scr, COL(GFX_C_BG));
    lv_style_set_bg_opa(&S.scr, LV_OPA_COVER);
    lv_style_set_text_color(&S.scr, COL(GFX_C_TEXT));
    lv_style_init(&S.scrollbar);
    lv_style_set_bg_color(&S.scrollbar, COL(GFX_C_LINE));
    lv_style_set_bg_opa(&S.scrollbar, LV_OPA_COVER);
    lv_style_set_width(&S.scrollbar, 4);
    lv_style_set_radius(&S.scrollbar, 2);
    lv_style_set_pad_all(&S.scrollbar, 4);

    lv_style_init(&S.obj);
    lv_style_set_bg_color(&S.obj, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.obj, LV_OPA_COVER);
    lv_style_set_border_color(&S.obj, COL(GFX_C_LINE));
    lv_style_set_border_width(&S.obj, 1);
    lv_style_set_radius(&S.obj, GFX_RADIUS_CARD);
    lv_style_set_text_color(&S.obj, COL(GFX_C_TEXT));
    lv_style_set_shadow_width(&S.obj, 0);

    lv_style_init(&S.card);
    lv_style_set_bg_color(&S.card, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.card, LV_OPA_COVER);
    lv_style_set_radius(&S.card, GFX_RADIUS_CARD);
    lv_style_set_pad_all(&S.card, GFX_PAD);
    lv_style_set_border_color(&S.card, COL(GFX_C_LINE));
    lv_style_set_border_width(&S.card, 1);
    lv_style_set_text_color(&S.card, COL(GFX_C_TEXT));
    lv_style_init(&S.dialog);
    lv_style_set_bg_color(&S.dialog, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.dialog, LV_OPA_COVER);
    lv_style_set_radius(&S.dialog, GFX_RADIUS_DIALOG);
    lv_style_set_pad_all(&S.dialog, 32);
    lv_style_set_pad_row(&S.dialog, 20);
    lv_style_set_border_color(&S.dialog, COL(GFX_C_LINE));
    lv_style_set_border_width(&S.dialog, 1);
    lv_style_set_text_color(&S.dialog, COL(GFX_C_TEXT));

    /* text area */
    lv_style_init(&S.field);
    lv_style_set_bg_color(&S.field, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.field, LV_OPA_COVER);
    lv_style_set_border_color(&S.field, COL(GFX_C_EDGE));
    lv_style_set_border_width(&S.field, 2);
    lv_style_set_radius(&S.field, GFX_RADIUS);
    lv_style_set_pad_all(&S.field, 14);
    lv_style_set_text_color(&S.field, COL(GFX_C_TEXT));
    lv_style_init(&S.field_focus);
    lv_style_set_border_color(&S.field_focus, COL(GFX_C_ACCENT));
    lv_style_init(&S.field_dis);
    lv_style_set_text_color(&S.field_dis, COL(GFX_C_MUTED));
    lv_style_set_recolor_opa(&S.field_dis, LV_OPA_TRANSP);
    lv_style_init(&S.field_cursor);
    lv_style_set_border_color(&S.field_cursor, COL(GFX_C_ACCENT));
    lv_style_set_border_width(&S.field_cursor, 2);
    lv_style_set_border_side(&S.field_cursor, LV_BORDER_SIDE_LEFT);
    lv_style_init(&S.field_ph);
    lv_style_set_text_color(&S.field_ph, COL(GFX_C_MUTED));

    /* dropdown */
    lv_style_init(&S.dd_box);
    lv_style_set_radius(&S.dd_box, GFX_RADIUS);
    lv_style_set_border_color(&S.dd_box, COL(GFX_C_EDGE));
    lv_style_set_border_width(&S.dd_box, 2);
    lv_style_set_shadow_width(&S.dd_box, 0);
    lv_style_init(&S.dd_sym);
    lv_style_set_text_color(&S.dd_sym, COL(GFX_C_TEXT));
    lv_style_set_recolor_opa(&S.dd_sym, LV_OPA_TRANSP);
    lv_style_init(&S.dd_list);
    lv_style_set_bg_color(&S.dd_list, COL(GFX_C_CARD_HI));
    lv_style_set_bg_opa(&S.dd_list, LV_OPA_COVER);
    lv_style_set_border_color(&S.dd_list, COL(GFX_C_LINE));
    lv_style_set_border_width(&S.dd_list, 1);
    lv_style_set_radius(&S.dd_list, GFX_RADIUS);
    lv_style_set_text_color(&S.dd_list, COL(GFX_C_TEXT));
    lv_style_set_shadow_width(&S.dd_list, 0);

    /* keyboard, button matrix */
    lv_style_init(&S.kb);
    lv_style_set_bg_color(&S.kb, COL(GFX_C_RAIL));
    lv_style_set_bg_opa(&S.kb, LV_OPA_COVER);
    lv_style_set_border_width(&S.kb, 0);
    lv_style_set_radius(&S.kb, 0);
    lv_style_set_pad_all(&S.kb, 8);
    lv_style_set_pad_row(&S.kb, 8);
    lv_style_set_pad_column(&S.kb, 8);
    lv_style_set_text_color(&S.kb, COL(GFX_C_TEXT));
    lv_style_init(&S.kb_item);
    lv_style_set_radius(&S.kb_item, GFX_RADIUS_CHIP);
    lv_style_set_border_width(&S.kb_item, 0);
    lv_style_set_shadow_width(&S.kb_item, 0);
    lv_style_init(&S.bm);
    lv_style_set_bg_opa(&S.bm, LV_OPA_TRANSP);
    lv_style_set_border_width(&S.bm, 0);
    lv_style_set_pad_all(&S.bm, 0);
    lv_style_set_pad_row(&S.bm, 8);
    lv_style_set_pad_column(&S.bm, 8);
    /* LVGL sizes a matrix's items as its height divided by its rows and has no item minimum, so the
     * minimum goes on the matrix: a one-row matrix's items are never shorter than GFX_CHIP_H. The
     * keyboard has its own branch (kb) and keeps its own sizing. */
    lv_style_set_min_height(&S.bm, GFX_CHIP_H);

    /* switch */
    lv_style_init(&S.sw);
    lv_style_set_bg_color(&S.sw, COL(GFX_C_LINE));
    lv_style_set_bg_opa(&S.sw, LV_OPA_COVER);
    lv_style_set_border_color(&S.sw, COL(GFX_C_EDGE));
    lv_style_set_border_width(&S.sw, 2);
    lv_style_set_radius(&S.sw, LV_RADIUS_CIRCLE);
    lv_style_set_shadow_width(&S.sw, 0);
    lv_style_init(&S.sw_on);
    lv_style_set_bg_color(&S.sw_on, COL(GFX_C_ACCENT));
    lv_style_set_border_width(&S.sw_on, 0);
    lv_style_init(&S.sw_dis);
    lv_style_set_border_color(&S.sw_dis, COL(GFX_C_LINE));
    lv_style_set_recolor_opa(&S.sw_dis, LV_OPA_TRANSP);
    lv_style_init(&S.sw_ind_on);
    lv_style_set_bg_color(&S.sw_ind_on, COL(GFX_C_ACCENT));
    lv_style_set_bg_opa(&S.sw_ind_on, LV_OPA_COVER);
    lv_style_set_radius(&S.sw_ind_on, LV_RADIUS_CIRCLE);
    lv_style_init(&S.sw_knob);
    lv_style_set_bg_color(&S.sw_knob, COL(GFX_C_TEXT));
    lv_style_set_bg_opa(&S.sw_knob, LV_OPA_COVER);
    lv_style_init(&S.sw_knob_dis);
    lv_style_set_bg_color(&S.sw_knob_dis, COL(GFX_C_MUTED));
    lv_style_set_recolor_opa(&S.sw_knob_dis, LV_OPA_TRANSP);

    /* slider, bar, arc, spinner */
    lv_style_init(&S.track);
    lv_style_set_bg_color(&S.track, COL(GFX_C_LINE));
    lv_style_set_bg_opa(&S.track, LV_OPA_COVER);
    lv_style_set_radius(&S.track, LV_RADIUS_CIRCLE);
    lv_style_init(&S.indicator);
    lv_style_set_bg_color(&S.indicator, COL(GFX_C_ACCENT));
    lv_style_set_bg_opa(&S.indicator, LV_OPA_COVER);
    lv_style_set_radius(&S.indicator, LV_RADIUS_CIRCLE);
    lv_style_init(&S.knob);
    lv_style_set_bg_color(&S.knob, COL(GFX_C_TEXT));
    lv_style_set_bg_opa(&S.knob, LV_OPA_COVER);
    lv_style_set_radius(&S.knob, LV_RADIUS_CIRCLE);
    lv_style_init(&S.arc_track);
    lv_style_set_arc_color(&S.arc_track, COL(GFX_C_LINE));
    lv_style_set_arc_width(&S.arc_track, 10);
    lv_style_set_arc_rounded(&S.arc_track, true);
    lv_style_init(&S.arc_ind);
    lv_style_set_arc_color(&S.arc_ind, COL(GFX_C_ACCENT));
    lv_style_set_arc_width(&S.arc_ind, 10);
    lv_style_set_arc_rounded(&S.arc_ind, true);

    /* checkbox: the box is its indicator part */
    lv_style_init(&S.cb_text_dis);
    lv_style_set_text_color(&S.cb_text_dis, COL(GFX_C_MUTED));
    lv_style_init(&S.cb_box);
    lv_style_set_bg_color(&S.cb_box, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.cb_box, LV_OPA_COVER);
    lv_style_set_border_color(&S.cb_box, COL(GFX_C_EDGE));
    lv_style_set_border_width(&S.cb_box, 2);
    lv_style_set_radius(&S.cb_box, 6);
    lv_style_set_text_color(&S.cb_box, COL(GFX_C_ACCENT_FG));
    lv_style_init(&S.cb_on);
    lv_style_set_bg_color(&S.cb_on, COL(GFX_C_ACCENT));
    lv_style_set_border_color(&S.cb_on, COL(GFX_C_ACCENT));
    lv_style_set_text_color(&S.cb_on, COL(GFX_C_ACCENT_FG));
    lv_style_init(&S.cb_pr);
    lv_style_set_bg_color(&S.cb_pr, COL(GFX_C_CARD_HI));
    lv_style_set_recolor_opa(&S.cb_pr, LV_OPA_TRANSP);
    lv_style_init(&S.cb_on_pr);
    lv_style_set_bg_color(&S.cb_on_pr, COL(GFX_C_ACCENT_PR));
    lv_style_set_border_color(&S.cb_on_pr, COL(GFX_C_ACCENT_PR));
    lv_style_set_text_color(&S.cb_on_pr, COL(GFX_C_ACCENT_FG));
    lv_style_set_recolor_opa(&S.cb_on_pr, LV_OPA_TRANSP);
    lv_style_init(&S.cb_dis);
    lv_style_set_bg_color(&S.cb_dis, COL(GFX_C_CARD));
    lv_style_set_border_color(&S.cb_dis, COL(GFX_C_LINE));
    lv_style_set_text_color(&S.cb_dis, COL(GFX_C_MUTED));
    lv_style_set_recolor_opa(&S.cb_dis, LV_OPA_TRANSP);

    /* roller */
    lv_style_init(&S.roller);
    lv_style_set_bg_color(&S.roller, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.roller, LV_OPA_COVER);
    lv_style_set_border_color(&S.roller, COL(GFX_C_EDGE));
    lv_style_set_border_width(&S.roller, 2);
    lv_style_set_radius(&S.roller, GFX_RADIUS);
    lv_style_set_text_color(&S.roller, COL(GFX_C_MUTED));
    lv_style_init(&S.roller_sel);
    lv_style_set_bg_color(&S.roller_sel, COL(GFX_C_ACCENT));
    lv_style_set_bg_opa(&S.roller_sel, LV_OPA_COVER);
    lv_style_set_text_color(&S.roller_sel, COL(GFX_C_ACCENT_FG));

    /* list: since v0.30.0 the launcher's compact rows (the Storage page): separate rows 10 px apart on the
     * list's surface, CARD (CARD_HI when the list is on a card), radius 14, at least 64 high, padding 20 at
     * the sides, 16 apart. The list itself is transparent, with 6 px of room for the keyboard focus ring. */
    lv_style_init(&S.list);
    lv_style_set_bg_opa(&S.list, LV_OPA_TRANSP);
    lv_style_set_border_width(&S.list, 0);
    lv_style_set_radius(&S.list, 0);
    lv_style_set_pad_all(&S.list, GFX_ROW_RING_ROOM);
    lv_style_set_margin_hor(&S.list, -GFX_ROW_RING_ROOM);  /* as gfx_list(): in a flex column the rows end on its edges */
    lv_style_set_pad_row(&S.list, GFX_ROW_GAP_COMPACT);
    lv_style_set_text_color(&S.list, COL(GFX_C_TEXT));
    lv_style_init(&S.list_btn);
    lv_style_set_border_width(&S.list_btn, 0);
    lv_style_set_text_color(&S.list_btn, COL(GFX_C_TEXT));
    lv_style_set_text_font(&S.list_btn, GFX_F_MD);
    lv_style_set_radius(&S.list_btn, GFX_RADIUS_ROW);
    lv_style_set_min_height(&S.list_btn, GFX_ROW_H_COMPACT);
    lv_style_set_pad_hor(&S.list_btn, 20);
    /* lv_list_add_button() sizes the row to its content, where flex does not centre across: the padding
     * does (20 + a 22 px line + 20, then the 64 minimum). */
    lv_style_set_pad_ver(&S.list_btn, 20);
    lv_style_set_pad_column(&S.list_btn, GFX_GAP);
    lv_style_set_shadow_width(&S.list_btn, 0);
    bgfg(&S.list_btn_flat, GFX_C_CARD, GFX_C_TEXT);
    bgfg(&S.list_btn_flat_pr, GFX_C_CARD_HI, GFX_C_TEXT);
    bgfg(&S.list_btn_raised, GFX_C_CARD_HI, GFX_C_TEXT);
    bgfg(&S.list_btn_raised_pr, GFX_C_LINE, GFX_C_TEXT);
    lv_style_init(&S.list_text);
    lv_style_set_bg_opa(&S.list_text, LV_OPA_TRANSP);
    lv_style_set_text_color(&S.list_text, COL(GFX_C_MUTED));
    lv_style_set_text_font(&S.list_text, GFX_F_SM);
    lv_style_set_pad_hor(&S.list_text, 4);
    lv_style_set_pad_top(&S.list_text, 8);

    /* table */
    lv_style_init(&S.table);
    lv_style_set_bg_color(&S.table, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.table, LV_OPA_COVER);
    lv_style_set_border_width(&S.table, 0);
    lv_style_set_text_color(&S.table, COL(GFX_C_TEXT));
    lv_style_init(&S.cell);
    lv_style_set_bg_color(&S.cell, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.cell, LV_OPA_COVER);
    lv_style_set_border_color(&S.cell, COL(GFX_C_LINE));
    lv_style_set_border_width(&S.cell, 1);
    lv_style_set_text_color(&S.cell, COL(GFX_C_TEXT));
    bgfg(&S.cell_pr, GFX_C_CARD_HI, GFX_C_TEXT);

    /* message box */
    lv_style_init(&S.mb);
    lv_style_set_bg_color(&S.mb, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.mb, LV_OPA_COVER);
    lv_style_set_border_color(&S.mb, COL(GFX_C_LINE));
    lv_style_set_border_width(&S.mb, 1);
    lv_style_set_radius(&S.mb, GFX_RADIUS_DIALOG);
    lv_style_set_pad_all(&S.mb, GFX_PAD);
    lv_style_set_pad_row(&S.mb, GFX_GAP);
    lv_style_set_text_color(&S.mb, COL(GFX_C_TEXT));
    lv_style_init(&S.mb_header);
    lv_style_set_bg_opa(&S.mb_header, LV_OPA_TRANSP);
    lv_style_set_pad_all(&S.mb_header, 0);
    lv_style_set_text_font(&S.mb_header, GFX_F_LG);
    lv_style_set_text_color(&S.mb_header, COL(GFX_C_TEXT));
    lv_style_init(&S.mb_content);
    lv_style_set_pad_all(&S.mb_content, 0);
    lv_style_set_text_color(&S.mb_content, COL(GFX_C_TEXT));
    lv_style_init(&S.mb_footer);
    lv_style_set_pad_all(&S.mb_footer, 0);
    lv_style_set_pad_column(&S.mb_footer, GFX_GAP);

    /* tab view */
    lv_style_init(&S.tv);
    lv_style_set_bg_color(&S.tv, COL(GFX_C_BG));
    lv_style_set_bg_opa(&S.tv, LV_OPA_COVER);
    lv_style_set_text_color(&S.tv, COL(GFX_C_TEXT));
    lv_style_init(&S.tab_bar);
    lv_style_set_bg_color(&S.tab_bar, COL(GFX_C_RAIL));
    lv_style_set_bg_opa(&S.tab_bar, LV_OPA_COVER);
    lv_style_set_border_width(&S.tab_bar, 0);
    lv_style_set_radius(&S.tab_bar, 0);
    lv_style_init(&S.tab_btn);
    lv_style_set_radius(&S.tab_btn, GFX_RADIUS_CHIP);
    lv_style_set_border_width(&S.tab_btn, 0);
    lv_style_set_shadow_width(&S.tab_btn, 0);
    lv_style_init(&S.tab_btn_on);      /* LVGL's checked tab has an underline: the amber button replaces it */
    lv_style_set_border_width(&S.tab_btn_on, 0);

    /* chart */
    lv_style_init(&S.chart);
    lv_style_set_bg_color(&S.chart, COL(GFX_C_CARD));
    lv_style_set_bg_opa(&S.chart, LV_OPA_COVER);
    lv_style_set_border_color(&S.chart, COL(GFX_C_LINE));
    lv_style_set_border_width(&S.chart, 1);
    lv_style_set_radius(&S.chart, GFX_RADIUS);
    lv_style_set_line_color(&S.chart, COL(GFX_C_LINE));
    lv_style_set_text_color(&S.chart, COL(GFX_C_TEXT));
}

/* ------------------------------------------------------------------ the theme */

static void add_scroll(lv_obj_t *o)
{
    lv_obj_add_style(o, &S.scrollbar, LV_PART_SCROLLBAR);
}

#if LV_USE_TEXTAREA
/* Only text areas use it: without LV_USE_TEXTAREA it would be unused (-Wunused-function, #111). */
static void add_field(lv_obj_t *ta)
{
    lv_obj_add_style(ta, &S.field, 0);
    lv_obj_add_style(ta, &S.field_focus, LV_STATE_FOCUSED);
    lv_obj_add_style(ta, &S.field_dis, LV_STATE_DISABLED);
    lv_obj_add_style(ta, &S.field_cursor, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_add_style(ta, &S.field_ph, LV_PART_TEXTAREA_PLACEHOLDER);
    add_scroll(ta);
}
#endif

#if LV_USE_BUTTONMATRIX
static bool matrix_has(const lv_obj_t *m, const lv_style_t *style)
{
    for (uint32_t i = 0; i < m->style_cnt; i++) {
        if (m->styles[i].style == style && m->styles[i].selector == LV_PART_ITEMS) {
            return true;
        }
    }
    return false;
}

/* LVGL draws the items of a matrix in their own states and leaves out the matrix's own: one disabled as a whole
 * (lv_obj_add_state) looked like any other. While it is disabled its items have the disabled look in every state.
 * On LV_EVENT_STYLE_CHANGED, which a change of that state sends; not once an app has taken the theme's styles off. */
static void matrix_state_cb(lv_event_t *e)
{
    lv_obj_t *m = lv_event_get_target_obj(e);
    bool off = lv_obj_has_state(m, LV_STATE_DISABLED) && matrix_has(m, &S.chip.base);
    if (off == matrix_has(m, &S.chip.disabled)) {
        return;                 /* also from the calls below, which send the event again */
    }
    if (off) {
        lv_obj_add_style(m, &S.chip.disabled, LV_PART_ITEMS);
        lv_obj_add_style(m, &S.chip.disabled, LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_add_style(m, &S.chip_dis_on, LV_PART_ITEMS | LV_STATE_CHECKED);
    } else {
        lv_obj_remove_style(m, &S.chip.disabled, LV_PART_ITEMS);
        lv_obj_remove_style(m, &S.chip.disabled, LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_remove_style(m, &S.chip_dis_on, LV_PART_ITEMS | LV_STATE_CHECKED);
    }
}
#endif

/* The default theme's apply callback sorts widgets by exact class; this follows it branch by branch. */
static void theme_apply_cb(lv_theme_t *th, lv_obj_t *obj)
{
    (void)th;
    lv_obj_t *parent = lv_obj_get_parent(obj);

    /* The keyboard focus ring is kbd.c's alone. LVGL's default theme gives most widgets a 50 % outline
     * (and some a background) for LV_STATE_FOCUS_KEY, which has more weight than kbd.c's style on
     * LV_STATE_FOCUSED and would draw instead of it: take those styles off. */
    lv_obj_remove_style(obj, NULL, LV_PART_ANY | LV_STATE_FOCUS_KEY);

    if (parent == NULL) {                       /* a screen */
        lv_obj_add_style(obj, &S.scr, 0);
        add_scroll(obj);
        return;
    }

    if (lv_obj_check_type(obj, &lv_obj_class)) {
#if LV_USE_TABVIEW
        if (lv_obj_check_type(parent, &lv_tabview_class) && lv_obj_get_child(parent, 1) == obj) {
            return;                             /* the content area */
        } else if (lv_obj_check_type(parent, &lv_tabview_class) && lv_obj_get_child(parent, 0) == obj) {
            lv_obj_add_style(obj, &S.tab_bar, 0);
            return;
        } else if (lv_obj_check_type(lv_obj_get_parent(parent), &lv_tabview_class)) {
            add_scroll(obj);                    /* a tab's page */
            return;
        }
#endif
#if LV_USE_WIN
        if (lv_obj_check_type(parent, &lv_win_class)) {
            return;                             /* not in the spec: LVGL's dark styles */
        }
#endif
#if LV_USE_CALENDAR
        if (lv_obj_check_type(parent, &lv_calendar_class)) {
            return;
        }
#endif
        lv_obj_add_style(obj, &S.obj, 0);
        add_scroll(obj);
    }
#if LV_USE_BUTTON
    else if (lv_obj_check_type(obj, &lv_button_class)) {
#if LV_USE_TABVIEW
        lv_obj_t *tv = lv_obj_get_parent(parent);       /* parent is the tab bar */
        if (tv && lv_obj_get_child(tv, 0) == parent && lv_obj_check_type(tv, &lv_tabview_class)) {
            set_add(obj, &S.normal, 0);
            lv_obj_add_style(obj, &S.tab_btn, 0);
            lv_obj_add_style(obj, &S.tab_btn_on, LV_STATE_CHECKED);
            return;
        }
#endif
        set_add(obj, &S.normal, 0);
        lv_obj_add_style(obj, &S.shape_theme, 0);
    }
#endif
#if LV_USE_BUTTONMATRIX
    else if (lv_obj_check_type(obj, &lv_buttonmatrix_class)) {
#if LV_USE_CALENDAR
        if (lv_obj_check_type(parent, &lv_calendar_class)) {
            return;
        }
#endif
        lv_obj_add_style(obj, &S.bm, 0);
        set_add(obj, &S.chip, LV_PART_ITEMS);
        lv_obj_add_style(obj, &S.chip_dis_on, LV_PART_ITEMS | LV_STATE_CHECKED | LV_STATE_DISABLED);
        lv_obj_add_style(obj, &S.shape_theme, LV_PART_ITEMS);
        lv_obj_add_event_cb(obj, matrix_state_cb, LV_EVENT_STYLE_CHANGED, NULL);
    }
#endif
#if LV_USE_BAR
    else if (lv_obj_check_type(obj, &lv_bar_class)) {
        lv_obj_add_style(obj, &S.track, 0);
        lv_obj_add_style(obj, &S.indicator, LV_PART_INDICATOR);
    }
#endif
#if LV_USE_SLIDER
    else if (lv_obj_check_type(obj, &lv_slider_class)) {
        lv_obj_add_style(obj, &S.track, 0);
        lv_obj_add_style(obj, &S.indicator, LV_PART_INDICATOR);
        lv_obj_add_style(obj, &S.knob, LV_PART_KNOB);
    }
#endif
#if LV_USE_TABLE
    else if (lv_obj_check_type(obj, &lv_table_class)) {
        lv_obj_add_style(obj, &S.table, 0);
        add_scroll(obj);
        lv_obj_add_style(obj, &S.cell, LV_PART_ITEMS);
        lv_obj_add_style(obj, &S.cell_pr, LV_PART_ITEMS | LV_STATE_PRESSED);
    }
#endif
#if LV_USE_CHECKBOX
    else if (lv_obj_check_type(obj, &lv_checkbox_class)) {
        lv_obj_add_style(obj, &S.cb_text_dis, LV_STATE_DISABLED);
        lv_obj_add_style(obj, &S.cb_box, LV_PART_INDICATOR);
        lv_obj_add_style(obj, &S.cb_on, LV_PART_INDICATOR | LV_STATE_CHECKED);
        lv_obj_add_style(obj, &S.cb_pr, LV_PART_INDICATOR | LV_STATE_PRESSED);
        lv_obj_add_style(obj, &S.cb_on_pr, LV_PART_INDICATOR | LV_STATE_CHECKED | LV_STATE_PRESSED);
        lv_obj_add_style(obj, &S.cb_dis, LV_PART_INDICATOR | LV_STATE_DISABLED);
    }
#endif
#if LV_USE_SWITCH
    else if (lv_obj_check_type(obj, &lv_switch_class)) {
        lv_obj_add_style(obj, &S.sw, 0);
        lv_obj_add_style(obj, &S.sw_on, LV_STATE_CHECKED);
        lv_obj_add_style(obj, &S.sw_dis, LV_STATE_DISABLED);
        lv_obj_add_style(obj, &S.sw_ind_on, LV_PART_INDICATOR | LV_STATE_CHECKED);
        lv_obj_add_style(obj, &S.sw_knob, LV_PART_KNOB);
        lv_obj_add_style(obj, &S.sw_knob_dis, LV_PART_KNOB | LV_STATE_DISABLED);
    }
#endif
#if LV_USE_CHART
    else if (lv_obj_check_type(obj, &lv_chart_class)) {
        lv_obj_add_style(obj, &S.chart, 0);
        add_scroll(obj);
    }
#endif
#if LV_USE_ROLLER
    else if (lv_obj_check_type(obj, &lv_roller_class)) {
        lv_obj_add_style(obj, &S.roller, 0);
        lv_obj_add_style(obj, &S.roller_sel, LV_PART_SELECTED);
    }
#endif
#if LV_USE_DROPDOWN
    else if (lv_obj_check_type(obj, &lv_dropdown_class)) {
        set_add(obj, &S.dd, 0);
        lv_obj_add_style(obj, &S.dd_box, 0);
        lv_obj_add_style(obj, &S.dd_sym, LV_PART_INDICATOR);
    } else if (lv_obj_check_type(obj, &lv_dropdownlist_class)) {
        lv_obj_add_style(obj, &S.dd_list, 0);
        add_scroll(obj);
        set_add(obj, &S.normal, LV_PART_SELECTED);
    }
#endif
#if LV_USE_ARC
    else if (lv_obj_check_type(obj, &lv_arc_class)) {
        lv_obj_add_style(obj, &S.arc_track, 0);
        lv_obj_add_style(obj, &S.arc_ind, LV_PART_INDICATOR);
        lv_obj_add_style(obj, &S.knob, LV_PART_KNOB);
    }
#endif
#if LV_USE_SPINNER
    else if (lv_obj_check_type(obj, &lv_spinner_class)) {
        lv_obj_add_style(obj, &S.arc_track, 0);
        lv_obj_add_style(obj, &S.arc_ind, LV_PART_INDICATOR);
    }
#endif
#if LV_USE_TEXTAREA
    else if (lv_obj_check_type(obj, &lv_textarea_class)) {
        add_field(obj);
    }
#endif
#if LV_USE_KEYBOARD
    else if (lv_obj_check_type(obj, &lv_keyboard_class)) {
        lv_obj_add_style(obj, &S.kb, 0);
        set_add(obj, &S.keykey, LV_PART_ITEMS);
        lv_obj_add_style(obj, &S.kb_item, LV_PART_ITEMS);
    }
#endif
#if LV_USE_LIST
    else if (lv_obj_check_type(obj, &lv_list_class)) {
        lv_obj_add_style(obj, &S.list, 0);
        add_scroll(obj);
    } else if (lv_obj_check_type(obj, &lv_list_text_class)) {
        lv_obj_add_style(obj, &S.list_text, 0);
    } else if (lv_obj_check_type(obj, &lv_list_button_class)) {
        bool raised = row_on_card(lv_obj_get_parent(obj));
        lv_obj_add_style(obj, &S.list_btn, 0);
        lv_obj_add_style(obj, raised ? &S.list_btn_raised : &S.list_btn_flat, 0);
        lv_obj_add_style(obj, raised ? &S.list_btn_raised_pr : &S.list_btn_flat_pr, LV_STATE_PRESSED);
    }
#endif
#if LV_USE_MSGBOX
    else if (lv_obj_check_type(obj, &lv_msgbox_class)) {
        lv_obj_add_style(obj, &S.mb, 0);
    } else if (lv_obj_check_type(obj, &lv_msgbox_header_class)) {
        lv_obj_add_style(obj, &S.mb_header, 0);
    } else if (lv_obj_check_type(obj, &lv_msgbox_content_class)) {
        lv_obj_add_style(obj, &S.mb_content, 0);
        add_scroll(obj);
    } else if (lv_obj_check_type(obj, &lv_msgbox_footer_class)) {
        lv_obj_add_style(obj, &S.mb_footer, 0);
    } else if (lv_obj_check_type(obj, &lv_msgbox_header_button_class) ||
               lv_obj_check_type(obj, &lv_msgbox_footer_button_class)) {
        set_add(obj, &S.normal, 0);
        lv_obj_add_style(obj, &S.shape_theme, 0);
    }
#endif
#if LV_USE_TABVIEW
    else if (lv_obj_check_type(obj, &lv_tabview_class)) {
        lv_obj_add_style(obj, &S.tv, 0);
    }
#endif
}

/* An object a theme restyled that should have none (the display's layers start without styles). */
static void strip_layer(lv_obj_t *layer)
{
    if (layer && lv_obj_get_style_bg_opa(layer, LV_PART_MAIN) != LV_OPA_TRANSP) {
        lv_obj_remove_style_all(layer);
    }
}

void gfx_theme_apply(lv_display_t *disp)
{
    if (disp == NULL) {
        disp = lv_display_get_default();
    }
    if (disp == NULL) {
        return;
    }
    init_styles();
#if LV_USE_THEME_DEFAULT
    if (disp == s_disp) {
        return;                 /* done for this display */
    }
    lv_theme_t *base = lv_theme_default_init(disp, COL(GFX_C_ACCENT), COL(GFX_C_OK), true, GFX_F_MD);
    s_theme = *base;            /* colours, fonts and flags as the base has them */
    lv_theme_set_parent(&s_theme, base);
    lv_theme_set_apply_cb(&s_theme, theme_apply_cb);
    s_theme.parent = base;
    lv_display_set_theme(disp, &s_theme);
    s_disp = disp;

    /* lv_display_create() styled the screens with the light theme. The theme goes on the active
     * screen again, and LVGL's re-theming of the display's first screen must not leave the layers
     * with a background. */
    lv_theme_apply(lv_display_get_screen_active(disp));
    strip_layer(lv_display_get_layer_bottom(disp));
    strip_layer(lv_display_get_layer_top(disp));
    strip_layer(lv_display_get_layer_sys(disp));
#endif
}

/* ------------------------------------------------------------------ helpers */

lv_obj_t *gfx_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text ? text : "");
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, COL(color), 0);
    return l;
}

/* kbd.c gives each control it can focus a shared style at exactly LV_STATE_FOCUSED (the ring: an
 * outline). lv_obj_remove_style_all() takes it off, and kbd.c adds it once per control, so a control
 * restyled while it lives would lose its ring for good. The restyling helpers below save the styles
 * of that kind (not local ones) before stripping and put them back after. No other style of the theme
 * or LVGL's default theme sits at that selector with an outline (the default theme's is at
 * LV_STATE_FOCUS_KEY, which gfx_theme_apply takes off). */
#define KEEP_MAX 4
typedef struct {
    const lv_style_t *s[KEEP_MAX];
    int n;
} kept_t;

static kept_t focus_keep(const lv_obj_t *o)
{
    kept_t k = {.n = 0};
    for (uint32_t i = 0; i < o->style_cnt && k.n < KEEP_MAX; i++) {
        const lv_obj_style_t *st = &o->styles[i];
        lv_style_value_t v;
        if (st->style && !st->is_local && !st->is_trans && st->selector == LV_STATE_FOCUSED &&
            lv_style_get_prop(st->style, LV_STYLE_OUTLINE_WIDTH, &v) == LV_STYLE_RES_FOUND) {
            k.s[k.n++] = st->style;
        }
    }
    return k;
}

static void focus_restore(lv_obj_t *o, const kept_t *k)
{
    for (int i = 0; i < k->n; i++) {
        lv_obj_add_style(o, k->s[i], LV_STATE_FOCUSED);
    }
}

static void chip_child_cb(lv_event_t *e);

/* A child of a gfx_chip_row() grows to share the row; the row is told apart by its event callback.
 * lv_obj_remove_style_all() (gfx_style_button) drops local styles, the grow among them, so it is set again. */
static void chip_row_grow(lv_obj_t *child)
{
    lv_obj_t *row = lv_obj_get_parent(child);
    if (row == NULL) {
        return;
    }
    for (uint32_t i = 0, n = lv_obj_get_event_count(row); i < n; i++) {
        if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(row, i)) == chip_child_cb) {
            lv_obj_set_flex_grow(child, 1);
            return;
        }
    }
}

void gfx_style_button(lv_obj_t *btn, gfx_btn_kind_t kind)
{
    init_styles();
    const btn_set_t *set = &S.normal;
    switch (kind) {
    case GFX_BTN_PRIMARY: set = &S.primary; break;
    case GFX_BTN_DANGER:  set = &S.danger; break;
    case GFX_BTN_GHOST:   set = &S.ghost; break;
    case GFX_BTN_CHIP:    set = &S.chip; break;
    case GFX_BTN_NORMAL:
    default:              break;
    }
    kept_t ring = focus_keep(btn);
    lv_obj_remove_style_all(btn);
    lv_obj_add_style(btn, kind == GFX_BTN_CHIP ? &S.shape_chip : &S.shape_btn, 0);
    set_add(btn, set, 0);
    if (kind == GFX_BTN_CHIP) {
        lv_obj_add_style(btn, &S.chip_dis_on, LV_STATE_CHECKED | LV_STATE_DISABLED);
    }
    focus_restore(btn, &ring);
    lv_obj_t *l = lv_obj_get_child(btn, 0);
    if (l && lv_obj_check_type(l, &lv_label_class)) {
        lv_obj_center(l);
    }
    chip_row_grow(btn);         /* remove_style_all took the grow the row gave it */
}

lv_obj_t *gfx_button(lv_obj_t *parent, const char *text, gfx_btn_kind_t kind, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    gfx_style_button(b, kind);
    lv_obj_t *l = lv_label_create(b);       /* the colour and the font come from the button's styles */
    lv_label_set_text(l, text ? text : "");
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    }
    return b;
}

void gfx_style_card(lv_obj_t *obj)
{
    init_styles();
    kept_t ring = focus_keep(obj);
    lv_obj_remove_style_all(obj);
    lv_obj_add_style(obj, &S.card, 0);
    focus_restore(obj, &ring);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

lv_obj_t *gfx_card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    gfx_style_card(c);
    return c;
}

void gfx_style_field(lv_obj_t *textarea)
{
    init_styles();
#if LV_USE_TEXTAREA
    add_field(textarea);
#else
    (void)textarea;
#endif
}

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

/* The keyboard focus ring (kbd.c) is drawn 2..5 px outside a control. A row exactly as tall as its
 * buttons would clip it: this lets the row draw its children that far beyond its edge. */
static void focus_room_cb(lv_event_t *e)
{
    lv_event_set_ext_draw_size(e, 8);
}

void gfx_focus_room(lv_obj_t *obj)
{
    if (obj == NULL) {
        return;
    }
    lv_obj_add_flag(obj, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    uint32_t n = lv_obj_get_event_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(obj, i)) == focus_room_cb) {
            lv_obj_refresh_ext_draw_size(obj);
            return;                 /* already done: one callback is enough */
        }
    }
    lv_obj_add_event_cb(obj, focus_room_cb, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_refresh_ext_draw_size(obj);
}

/* A label in the status slot: one line, "..." where the text does not fit. A label dots only with a
 * bounded width and a height of one line of its own font. gfx_label() sets the font after it creates
 * the label, so the height follows the font (LV_EVENT_STYLE_CHANGED). */
static void status_label_fit(lv_obj_t *l)
{
    int32_t h = lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN));
    if (lv_obj_get_style_height(l, LV_PART_MAIN) != h) {
        lv_obj_set_height(l, h);
    }
}

static void status_label_style_cb(lv_event_t *e)
{
    status_label_fit(lv_event_get_target_obj(e));
}

/* LV_EVENT_CHILD_CREATED on the slot: the parameter is the new child. */
static void status_child_cb(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_param(e);
    if (c == NULL || !lv_obj_check_type(c, &lv_label_class)) {
        return;
    }
    lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_add_event_cb(c, status_label_style_cb, LV_EVENT_STYLE_CHANGED, NULL);
    status_label_fit(c);
}

/* With the status slot in use the title takes its text's width and no more, and the slot takes what
 * is left; the title may not push the actions off, so it stops at the room the actions leave, less
 * the slot's two paddings. LVGL's flex layout has no shrink for a fixed-size item, hence this cap.
 * LV_EVENT_LAYOUT_CHANGED on the bar, user data: the title; the bar's children are title, slot, actions. */
static void bar_fit_title(lv_event_t *e)
{
    lv_obj_t *bar = lv_event_get_target_obj(e);
    lv_obj_t *title = lv_event_get_user_data(e);
    lv_obj_t *actions = lv_obj_get_child(bar, 2);
    int32_t cap = lv_obj_get_content_width(bar) - (actions ? lv_obj_get_width(actions) : 0) - 2 * GFX_GAP;
    if (cap < 0) {
        cap = 0;
    }
    if (lv_obj_get_style_max_width(title, LV_PART_MAIN) != cap) {
        lv_obj_set_style_max_width(title, cap, LV_PART_MAIN);
    }
}

lv_obj_t *gfx_topbar(lv_obj_t *parent, const char *title, lv_obj_t **actions)
{
    lv_obj_t *bar = plain(parent);
    lv_obj_set_size(bar, lv_pct(100), GFX_TOP_H);
    lv_obj_set_style_pad_hor(bar, GFX_PAD, 0);
    lv_obj_set_style_pad_top(bar, GFX_MARGIN, 0);       /* the buttons' row (56 high) is the rest of the bar */
    lv_obj_set_style_bg_color(bar, COL(GFX_C_BG), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *t = gfx_label(bar, title, GFX_F_XL, GFX_C_TEXT);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);       /* one line, "..." when it does not fit */
    lv_obj_set_height(t, lv_font_get_line_height(GFX_F_XL));
    lv_obj_set_flex_grow(t, 1);

    /* The status slot: hidden (the flex layout skips it) until gfx_topbar_status() is called, so a
     * header whose app never asks lays out exactly as before. */
    lv_obj_t *slot = plain(bar);
    lv_obj_set_height(slot, lv_pct(100));
    lv_obj_set_flex_grow(slot, 1);
    lv_obj_set_style_pad_hor(slot, GFX_GAP, 0);         /* the gap after the title and before the actions */
    lv_obj_set_flex_flow(slot, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(slot, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_event_cb(slot, status_child_cb, LV_EVENT_CHILD_CREATED, NULL);
    lv_obj_add_flag(slot, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *row = plain(bar);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, GFX_GAP, 0);
    gfx_focus_room(bar);
    gfx_focus_room(row);
    if (actions) {
        *actions = row;
    }
    return bar;
}

lv_obj_t *gfx_topbar_status(lv_obj_t *bar)
{
    if (bar == NULL || lv_obj_get_child_count(bar) < 3) {
        return NULL;                                    /* not a gfx_topbar() */
    }
    lv_obj_t *title = lv_obj_get_child(bar, 0), *slot = lv_obj_get_child(bar, 1);
    bool ours = false;
    for (uint32_t i = 0, n = lv_obj_get_event_count(slot); i < n; i++) {
        ours |= lv_event_dsc_get_cb(lv_obj_get_event_dsc(slot, i)) == status_child_cb;
    }
    if (!ours) {
        return NULL;
    }
    if (lv_obj_has_flag(slot, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_flex_grow(title, 0);
        lv_obj_set_width(title, LV_SIZE_CONTENT);
        lv_obj_add_event_cb(bar, bar_fit_title, LV_EVENT_LAYOUT_CHANGED, title);
        lv_obj_remove_flag(slot, LV_OBJ_FLAG_HIDDEN);
    }
    return slot;
}

/* ---- content area, row of choices, status line */

lv_obj_t *gfx_body(lv_obj_t *screen)
{
    lv_obj_t *body = plain(screen);
    lv_obj_update_layout(screen);       /* a container made with percentages has its size only after this */
    int32_t w = lv_obj_get_width(screen), h = lv_obj_get_height(screen);
    lv_obj_set_pos(body, GFX_PAD, GFX_TOP_H + GFX_MARGIN);
    lv_obj_set_size(body, w - 2 * GFX_PAD, h - (GFX_TOP_H + GFX_MARGIN) - GFX_MARGIN);
    gfx_focus_room(body);
    return body;
}

/* LV_EVENT_CHILD_CREATED on a chip row: the parameter is the new child. */
static void chip_child_cb(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_param(e);
    /* The event bubbles up from a child's own children (the label in a chip): only a child of the row grows. */
    if (c && lv_obj_get_parent(c) == lv_event_get_current_target_obj(e)) {
        lv_obj_set_flex_grow(c, 1);
    }
}

lv_obj_t *gfx_chip_row(lv_obj_t *parent)
{
    lv_obj_t *row = plain(parent);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_add_event_cb(row, chip_child_cb, LV_EVENT_CHILD_CREATED, NULL);
    gfx_focus_room(row);
    return row;
}

lv_obj_t *gfx_status_line(lv_obj_t *parent)
{
    lv_obj_t *l = gfx_label(parent, "", GFX_F_SM, GFX_C_MUTED);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_event_cb(l, status_label_style_cb, LV_EVENT_STYLE_CHANGED, NULL);
    status_label_fit(l);                /* one line of its font: a label dots only at a fixed height */
    return l;
}

void gfx_status_set(lv_obj_t *line, gfx_status_kind_t kind, const char *text)
{
    if (line == NULL) {
        return;
    }
    uint32_t c = GFX_C_MUTED;
    switch (kind) {
    case GFX_ST_OK:   c = GFX_C_OK; break;
    case GFX_ST_WARN: c = GFX_C_WARN; break;
    case GFX_ST_INFO: c = GFX_C_INFO; break;
    case GFX_ST_BAD:  c = GFX_C_BAD; break;
    case GFX_ST_MUTED:
    default:          break;
    }
    lv_obj_set_style_text_color(line, COL(c), 0);
    lv_label_set_text(line, text ? text : "");
}

lv_obj_t *gfx_dialog(const char *title, int width)
{
    init_styles();
    lv_obj_t *shade = plain(lv_layer_top());
    lv_obj_set_size(shade, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(shade, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(shade, LV_OPA_60, 0);
    lv_obj_add_flag(shade, LV_OBJ_FLAG_CLICKABLE);         /* swallow touches behind the dialog */

    lv_obj_t *card = plain(shade);
    lv_obj_add_style(card, &S.dialog, 0);
    lv_obj_set_width(card, width);
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 0);
    if (title) {
        gfx_label(card, title, GFX_F_LG, GFX_C_TEXT);
    }
    return card;
}

lv_obj_t *gfx_dialog_buttons(lv_obj_t *card)
{
    lv_obj_t *bar = plain(card);
    lv_obj_set_size(bar, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bar, GFX_GAP, 0);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    gfx_focus_room(bar);
    return bar;
}

/* ---- form dialogs: gfx_dialog_body() and gfx_dialog_keyboard() ---- */

#define FORM_RING 8         /* room around the body's controls for the keyboard focus ring (2..5 px out) */
#define FORM_MIN_H 120      /* the least a capped card is given, however tall the keyboard */

typedef struct {
    lv_obj_t *card, *body, *kb;
    lv_display_t *disp;
    bool up;                /* laid out for the keyboard showing */
    bool capped;            /* the card is cut to the room and the body scrolls */
    bool dirty;             /* lay out again at the next refresh */
    bool busy;              /* laying out: size changes are our own */
} form_t;

static void form_card_deleted(lv_event_t *e);

static form_t *form_of(lv_obj_t *card)
{
    uint32_t n = card ? lv_obj_get_event_count(card) : 0;
    for (uint32_t i = 0; i < n; i++) {
        lv_event_dsc_t *d = lv_obj_get_event_dsc(card, i);
        if (lv_event_dsc_get_cb(d) == form_card_deleted) {
            return lv_event_dsc_get_user_data(d);
        }
    }
    return NULL;
}

static bool form_shown(lv_obj_t *o)
{
    for (lv_obj_t *p = o; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
    }
    return o != NULL;
}

static bool form_inside(lv_obj_t *o, lv_obj_t *outer)
{
    for (; o; o = lv_obj_get_parent(o)) {
        if (o == outer) {
            return true;
        }
    }
    return false;
}

/* Centred at its natural height, at most the screen less GFX_MARGIN above and below; or, while the
 * keyboard shows, GFX_MARGIN from the top and ending GFX_MARGIN above the keyboard at the lowest. A card
 * taller than that is cut to it and its body takes what is left and scrolls, so the title and the
 * button row stay in view. */
static void form_layout(form_t *st)
{
    lv_obj_t *card = st->card, *body = st->body, *area = lv_obj_get_parent(card);
    bool up = form_shown(st->kb);
    st->busy = true;
    int32_t scroll = lv_obj_get_scroll_y(body);
    lv_obj_scroll_to_y(body, 0, LV_ANIM_OFF);      /* a scrolled body measures short */
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_height(body, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(body, 0);
    lv_obj_update_layout(card);
    lv_area_t a;
    lv_obj_get_coords(area, &a);
    int32_t limit = lv_area_get_height(&a) - 2 * GFX_MARGIN;
    if (up) {
        lv_area_t k;
        lv_obj_update_layout(st->kb);
        lv_obj_get_coords(st->kb, &k);
        limit = k.y1 - a.y1 - 2 * GFX_MARGIN;
    }
    limit = limit < FORM_MIN_H ? FORM_MIN_H : limit;
    st->capped = lv_obj_get_height(card) > limit;
    if (st->capped) {
        lv_obj_set_height(card, limit);
        lv_obj_set_height(body, 0);
        lv_obj_set_flex_grow(body, 1);
    }
    if (up) {
        lv_obj_align(card, LV_ALIGN_TOP_MID, 0, GFX_MARGIN);
    } else {
        lv_obj_align(card, LV_ALIGN_CENTER, 0, 0);
    }
    lv_obj_update_layout(card);
    if (st->capped) {
        lv_obj_scroll_to_y(body, scroll, LV_ANIM_OFF);
    }
#if LV_USE_KEYBOARD
    /* The field being typed into stays in view as the body shrinks. */
    lv_obj_t *ta = up && lv_obj_check_type(st->kb, &lv_keyboard_class) ? lv_keyboard_get_textarea(st->kb) : NULL;
    if (ta && form_inside(ta, body)) {
        lv_obj_scroll_to_view_recursive(ta, LV_ANIM_OFF);
    }
#endif
    st->up = up;
    st->dirty = false;
    st->busy = false;
}

/* Before each refresh, ahead of LVGL's own layout pass: whoever showed or hid the keyboard (the app,
 * its close key, sapp_gfx's keyboard handling, a deletion), the card follows in that same frame. */
static void form_refr_start(lv_event_t *e)
{
    form_t *st = lv_event_get_user_data(e);
    if (st->dirty || form_shown(st->kb) != st->up) {
        form_layout(st);
    }
}

/* The card grew or shrank with its content (an error line, a field shown): fit it again, unless it is
 * capped already, when the body just scrolls. */
static void form_card_resized(lv_event_t *e)
{
    form_t *st = lv_event_get_user_data(e);
    if (!st->busy && !st->capped) {
        st->dirty = true;
    }
}

static void form_kb_deleted(lv_event_t *e)
{
    form_t *st = lv_event_get_user_data(e);
    st->kb = NULL;
}

static void form_card_deleted(lv_event_t *e)
{
    form_t *st = lv_event_get_user_data(e);
    lv_display_remove_event_cb_with_user_data(st->disp, form_refr_start, st);
    if (st->kb) {
        lv_obj_remove_event_cb_with_user_data(st->kb, form_kb_deleted, st);
    }
    lv_free(st);
}

lv_obj_t *gfx_dialog_body(lv_obj_t *card)
{
    form_t *st = form_of(card);
    if (st) {
        return st->body;
    }
    st = lv_malloc_zeroed(sizeof(*st));
    if (!st) {
        return NULL;
    }
    lv_obj_t *body = plain(card);
    /* As wide as the card's content and FORM_RING more each side, pulled out by as much, so the
     * controls line up with the title and the buttons while the ring around them is not clipped. */
    int32_t inner = lv_obj_get_style_width(card, LV_PART_MAIN) - lv_obj_get_style_pad_left(card, LV_PART_MAIN) -
                    lv_obj_get_style_pad_right(card, LV_PART_MAIN) - 2 * lv_obj_get_style_border_width(card, LV_PART_MAIN);
    lv_obj_set_size(body, inner + 2 * FORM_RING, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(body, FORM_RING, 0);
    lv_obj_set_style_margin_left(body, -FORM_RING, 0);
    lv_obj_set_style_margin_right(body, -FORM_RING, 0);
    lv_obj_set_style_margin_top(body, -FORM_RING, 0);
    lv_obj_set_style_margin_bottom(body, -FORM_RING, 0);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body, lv_obj_get_style_pad_row(card, LV_PART_MAIN), 0);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    add_scroll(body);

    st->card = card;
    st->body = body;
    st->disp = lv_obj_get_display(card);
    st->dirty = true;
    lv_obj_add_event_cb(card, form_card_deleted, LV_EVENT_DELETE, st);
    lv_obj_add_event_cb(card, form_card_resized, LV_EVENT_SIZE_CHANGED, st);
    lv_display_add_event_cb(st->disp, form_refr_start, LV_EVENT_REFR_START, st);
    return body;
}

bool gfx_dialog_keyboard(lv_obj_t *card, lv_obj_t *kb)
{
    form_t *st = form_of(card);
    if (!st || (kb && form_inside(kb, card))) {
        LV_LOG_WARN("gfx_dialog_keyboard: %s", st ? "the keyboard is inside the card" : "no gfx_dialog_body()");
        return false;
    }
    if (st->kb) {
        lv_obj_remove_event_cb_with_user_data(st->kb, form_kb_deleted, st);
    }
    st->kb = kb;
    if (kb) {
        lv_obj_add_event_cb(kb, form_kb_deleted, LV_EVENT_DELETE, st);
    }
    st->dirty = true;
    return true;
}

uint32_t gfx_app_color(const char *name)
{
    static const uint32_t pal[] = {0x4C9AFF, 0x3FCF8E, 0xF5A524, 0xE5679B, 0x9D7BFF, 0x38C6D9, 0xF2765A, 0x8BC34A};
    uint32_t h = 2166136261u;
    for (const char *p = name; p && *p; p++) {
        h = (h ^ (uint8_t)*p) * 16777619u;
    }
    return pal[h % (sizeof(pal) / sizeof(pal[0]))];
}

/* ------------------------------------------------------------------ helpers added in v0.28.0
 *
 * Each helper is its own function with its own static styles, made on first use and not part of S or
 * init_styles(), so the linker drops an unused one and an app that never calls it spends no RAM. The
 * documentation and the ui.md rule of each are in gfx_theme.h. */

lv_obj_t *gfx_label_line(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = gfx_label(parent, text, font, color);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_add_event_cb(l, status_label_style_cb, LV_EVENT_STYLE_CHANGED, NULL);
    status_label_fit(l);        /* one line of its font: a label dots only at a fixed height */
    return l;
}

lv_obj_t *gfx_empty_state(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = gfx_label(parent, text, GFX_F_MD, GFX_C_MUTED);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(90));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(l, LV_OBJ_FLAG_IGNORE_LAYOUT);      /* centred in the list, not a row of it */
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
    return l;
}

/* ---- row button */

/* The value's colour follows the row's state, which the row passes to its children (LV_OBJ_FLAG_STATE_TRICKLE):
 * MUTED, TEXT while pressed (MUTED on LINE is 4.1:1) and ACCENT_FG once CHECKED (MUTED on amber is 1.5:1). */
static struct {
    bool ready;
    lv_style_t val, val_pr, val_on, val_on_pr;
} RB;

static void rb_init(void)
{
    if (RB.ready) {
        return;
    }
    RB.ready = true;
    lv_style_init(&RB.val);
    lv_style_set_text_font(&RB.val, GFX_F_SM);
    lv_style_set_text_color(&RB.val, COL(GFX_C_MUTED));
    lv_style_init(&RB.val_pr);
    lv_style_set_text_color(&RB.val_pr, COL(GFX_C_TEXT));
    lv_style_init(&RB.val_on);
    lv_style_set_text_color(&RB.val_on, COL(GFX_C_ACCENT_FG));
    lv_style_init(&RB.val_on_pr);
    lv_style_set_text_color(&RB.val_on_pr, COL(GFX_C_ACCENT_FG));
}

/* A list row's fill, from v0.30.0: CARD on the screen, CARD_HI on a card (row_on_card); pressed one step
 * lighter. Added after the button's NORMAL set, so at equal state these win, and the set's CHECKED, CHECKED
 * and PRESSED, and DISABLED styles (higher states) still do: a chosen row is amber, a disabled one CARD_HI
 * with MUTED text. */
static struct {
    bool ready;
    lv_style_t flat, flat_pr, raised, raised_pr, compact;
} RF;

static void rf_init(void)
{
    if (RF.ready) {
        return;
    }
    RF.ready = true;
    bgfg(&RF.flat, GFX_C_CARD, GFX_C_TEXT);
    bgfg(&RF.flat_pr, GFX_C_CARD_HI, GFX_C_TEXT);
    bgfg(&RF.raised, GFX_C_CARD_HI, GFX_C_TEXT);
    bgfg(&RF.raised_pr, GFX_C_LINE, GFX_C_TEXT);
    /* The Storage page's row: radius 14, 64 high, padding 20 at the sides, 16 between its parts. */
    lv_style_init(&RF.compact);
    lv_style_set_radius(&RF.compact, GFX_RADIUS_ROW);
    lv_style_set_min_height(&RF.compact, GFX_ROW_H_COMPACT);
    lv_style_set_pad_hor(&RF.compact, 20);
    lv_style_set_pad_ver(&RF.compact, 12);
    lv_style_set_pad_column(&RF.compact, GFX_GAP);
    /* 16 px between compact rows in a gfx_list() (10): the Storage page's gap */
    lv_style_set_margin_bottom(&RF.compact, GFX_ROW_GAP_COMPACT - GFX_ROW_GAP);
}

/* A row as a button: NORMAL's states, then the row's fill for its surface. Returns whether it is raised.
 * The height is fixed, as the launcher's: LVGL's flex centres the row's parts across only in a container
 * whose height is not LV_SIZE_CONTENT (with a content height and a min-height they sit at the top). */
static bool row_base(lv_obj_t *b, lv_obj_t *parent, int32_t h)
{
    rf_init();
    gfx_style_button(b, GFX_BTN_NORMAL);
    bool raised = row_on_card(parent);
    lv_obj_add_style(b, raised ? &RF.raised : &RF.flat, 0);
    lv_obj_add_style(b, raised ? &RF.raised_pr : &RF.flat_pr, LV_STATE_PRESSED);
    lv_obj_set_size(b, lv_pct(100), h);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return raised;
}

lv_obj_t *gfx_row_button(lv_obj_t *parent, const char *text, const char *value, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    row_base(b, parent, GFX_ROW_H_COMPACT);
    lv_obj_add_style(b, &RF.compact, 0);

    /* The main text takes its font and colour from the button (TEXT; ACCENT_FG when CHECKED). */
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text ? text : "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_add_event_cb(l, status_label_style_cb, LV_EVENT_STYLE_CHANGED, NULL);
    status_label_fit(l);

    if (value && value[0]) {
        rb_init();
        lv_obj_t *v = lv_label_create(b);
        lv_label_set_text(v, value);
        lv_obj_add_style(v, &RB.val, 0);
        lv_obj_add_style(v, &RB.val_pr, LV_STATE_PRESSED);
        lv_obj_add_style(v, &RB.val_on, LV_STATE_CHECKED);
        lv_obj_add_style(v, &RB.val_on_pr, LV_STATE_CHECKED | LV_STATE_PRESSED);
        lv_obj_add_flag(b, LV_OBJ_FLAG_STATE_TRICKLE);
    }
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    }
    return b;
}

/* ---- status button */

static struct {
    bool ready;
    lv_style_t ok, ok_pr, bad, bad_pr;
} SB;

static void sb_init(void)
{
    if (SB.ready) {
        return;
    }
    SB.ready = true;
    bgfg(&SB.ok, GFX_C_OK, GFX_C_ACCENT_FG);
    bgfg(&SB.ok_pr, GFX_C_OK_PR, GFX_C_ACCENT_FG);
    bgfg(&SB.bad, GFX_C_BAD, GFX_C_ACCENT_FG);
    bgfg(&SB.bad_pr, GFX_C_BAD_PR, GFX_C_ACCENT_FG);
}

/* Takes only this helper's two styles off and the other state's on: the button's other styles, the
 * keyboard ring and whatever the app set stay. Added after the normal button's, they win at equal state;
 * the theme's DISABLED style (a more specific state) still wins, so a disabled one is CARD_HI/MUTED. */
void gfx_status_button_set(lv_obj_t *btn, gfx_status_btn_t state)
{
    if (btn == NULL) {
        return;
    }
    sb_init();
    lv_style_t *all[] = {&SB.ok, &SB.bad, &SB.ok_pr, &SB.bad_pr};
    for (int i = 0; i < 4; i++) {
        lv_obj_remove_style(btn, all[i], i < 2 ? 0 : LV_STATE_PRESSED);
    }
    bool bad = state == GFX_SBTN_BAD;
    lv_obj_add_style(btn, bad ? &SB.bad : &SB.ok, 0);
    lv_obj_add_style(btn, bad ? &SB.bad_pr : &SB.ok_pr, LV_STATE_PRESSED);
}

lv_obj_t *gfx_status_button(lv_obj_t *parent, const char *text, gfx_status_btn_t state, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = gfx_button(parent, text, GFX_BTN_NORMAL, cb, user);
    gfx_status_button_set(b, state);
    return b;
}

/* ---- banner */

static struct {
    bool ready;
    lv_style_t box, info, warn, bad;
} BN;

static void bn_init(void)
{
    if (BN.ready) {
        return;
    }
    BN.ready = true;
    lv_style_init(&BN.box);
    lv_style_set_bg_opa(&BN.box, LV_OPA_COVER);
    lv_style_set_radius(&BN.box, GFX_RADIUS_CARD);
    lv_style_set_pad_hor(&BN.box, GFX_PAD);
    lv_style_set_pad_ver(&BN.box, 12);
    lv_style_set_min_height(&BN.box, GFX_BTN_H);
    lv_style_set_text_color(&BN.box, COL(GFX_C_ACCENT_FG));
    lv_style_set_text_font(&BN.box, GFX_F_MD);
    lv_style_set_text_align(&BN.box, LV_TEXT_ALIGN_CENTER);
    lv_style_init(&BN.info);
    lv_style_set_bg_color(&BN.info, COL(GFX_C_INFO));
    lv_style_init(&BN.warn);
    lv_style_set_bg_color(&BN.warn, COL(GFX_C_WARN));
    lv_style_init(&BN.bad);
    lv_style_set_bg_color(&BN.bad, COL(GFX_C_BAD));
}

void gfx_banner_set(lv_obj_t *banner, gfx_banner_kind_t kind, const char *text)
{
    if (banner == NULL) {
        return;
    }
    bn_init();
    lv_obj_remove_style(banner, &BN.info, 0);
    lv_obj_remove_style(banner, &BN.warn, 0);
    lv_obj_remove_style(banner, &BN.bad, 0);
    lv_obj_add_style(banner, kind == GFX_BANNER_WARN ? &BN.warn : kind == GFX_BANNER_BAD ? &BN.bad : &BN.info, 0);
    lv_obj_t *l = lv_obj_get_child(banner, 0);
    if (l && lv_obj_check_type(l, &lv_label_class)) {
        lv_label_set_text(l, text ? text : "");
    }
}

lv_obj_t *gfx_banner(lv_obj_t *parent, const char *text, gfx_banner_kind_t kind)
{
    bn_init();
    lv_obj_t *b = plain(parent);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);       /* not a control: no Tab stop, no touch target */
    lv_obj_add_style(b, &BN.box, 0);
    lv_obj_set_size(b, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);       /* the main axis centres the text in the minimum height */
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = lv_label_create(b);                   /* colour, font and alignment come from the box's style */
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
    gfx_banner_set(b, kind, text);
    return b;
}

/* ---- toast */

static lv_obj_t *s_toast;

static void toast_gone_cb(lv_event_t *e)
{
    if (s_toast == lv_event_get_target_obj(e)) {
        s_toast = NULL;
    }
}

lv_obj_t *gfx_toast(const char *text, uint32_t ms)
{
    lv_display_t *d = lv_display_get_default();
    if (d == NULL) {
        return NULL;
    }
    if (s_toast) {
        lv_obj_delete(s_toast);                         /* one at a time; its DELETE event clears s_toast */
    }
    /* The system layer, above the top layer: kbd.c takes the last visible child of the top layer for
     * the front-most dialog, and a toast there would take the keyboard from the screen. */
    lv_obj_t *t = plain(lv_layer_sys());
    s_toast = t;
    lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);       /* a touch goes through to the screen */
    lv_obj_add_event_cb(t, toast_gone_cb, LV_EVENT_DELETE, NULL);
    lv_obj_set_size(t, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(t, COL(GFX_C_CARD_HI), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(t, COL(GFX_C_EDGE), 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_radius(t, GFX_RADIUS, 0);
    lv_obj_set_style_pad_hor(t, GFX_PAD, 0);
    lv_obj_set_style_pad_ver(t, 12, 0);
    lv_obj_t *l = gfx_label(t, text, GFX_F_MD, GFX_C_TEXT);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_max_width(l, lv_display_get_horizontal_resolution(d) * 8 / 10 - 2 * GFX_PAD, 0);
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -GFX_MARGIN);
    lv_obj_delete_delayed(t, ms ? ms : 2000);
    return t;
}

/* ---- list */

#define LIST_RING_ROOM GFX_ROW_RING_ROOM

lv_obj_t *gfx_list(lv_obj_t *parent)
{
    init_styles();
    lv_obj_t *l = plain(parent);
    add_scroll(l);                                      /* plain() took the theme's scrollbar style off */
    lv_obj_add_flag(l, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(l, GFX_ROW_GAP, 0);  /* 8 before v0.30.0 */
    lv_obj_set_style_pad_all(l, LIST_RING_ROOM, 0);
    /* Sideways the list is wider than the space by the ring's room, so the rows end on its edges. Not up and
     * down: LVGL's flex gives a grow item its share of the free height without its margins, so a negative
     * vertical margin would make the list 12 px short and put whatever follows it 12 px too high. */
    lv_obj_set_style_margin_hor(l, -LIST_RING_ROOM, 0);
    return l;
}

/* ---- toolbar divider, dialog spacer */

lv_obj_t *gfx_divider(lv_obj_t *parent)
{
    lv_obj_t *box = plain(parent);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);     /* not a Tab stop, not a touch target */
    lv_obj_set_size(box, 2 + 2 * 8, GFX_CHIP_H);        /* the bar and 8 px clear on each side */
    lv_obj_t *bar = plain(box);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(bar, 2, 32);
    lv_obj_center(bar);
    lv_obj_set_style_radius(bar, 1, 0);
    lv_obj_set_style_bg_color(bar, COL(GFX_C_EDGE), 0); /* LINE is lost on the screen background */
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    return box;
}

lv_obj_t *gfx_dialog_spacer(lv_obj_t *row)
{
    lv_obj_t *s = plain(row);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s, 0, 0);
    lv_obj_set_flex_grow(s, 1);
    return s;
}

/* ------------------------------------------------------------------ list rows (v0.30.0)
 *
 * The launcher's rows: gfx_list_row() is the Library in list mode (ui_item_row), gfx_row_marker() the colour
 * square of the Storage page (legend_row). Numbers in gfx_theme.h (GFX_ROW_*) and in
 * docs/design/ui.md "Lists" of the Sentinel-Tab5 repository. Styles are made on first use, as the v0.28.0
 * helpers'. */

void gfx_initials(const char *name, char out[3])
{
    /* The launcher's ui_initials: the first letter, then the first letter or digit after a separator, or a
     * capital inside the word (MeshCore -> MC). "?" for a name with neither. */
    out[0] = out[1] = out[2] = 0;
    int n = 0;
    bool boundary = true;
    for (const char *p = name; p && *p && n < 2; p++) {
        bool alnum = (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z');
        if (alnum && (boundary || (n == 1 && *p >= 'A' && *p <= 'Z'))) {
            out[n++] = (*p >= 'a' && *p <= 'z') ? (char)(*p - 32) : *p;
        }
        boundary = !alnum;
    }
    if (n == 0) {
        out[0] = '?';
    }
}

/* The parts of a standard row, kept with the row (freed with it) and found by its delete callback. */
typedef struct {
    lv_obj_t *icon, *glyph, *text, *title, *detail, *value, *action;
    char *name;             /* the title as given: a dotted label's text is cut ("Retro Pl...") */
    bool raised;
} lrow_t;

static struct {
    bool ready;
    lv_style_t shape, text, sub, sub_on, tile, tile_glyph, tile_new_glyph, act, act_flat, act_raised, act_pr,
        act_glyph;
} LR;

static void lr_init(void)
{
    if (LR.ready) {
        return;
    }
    LR.ready = true;
    /* The Library's row: radius 14, 84 high, padding 16 at the sides, 16 between its parts. */
    lv_style_init(&LR.shape);
    lv_style_set_radius(&LR.shape, GFX_RADIUS_ROW);
    lv_style_set_min_height(&LR.shape, GFX_ROW_H);
    lv_style_set_pad_hor(&LR.shape, 16);
    lv_style_set_pad_ver(&LR.shape, 10);
    lv_style_set_pad_column(&LR.shape, GFX_GAP);
    /* The text column: the title over the second line, 2 px apart. */
    lv_style_init(&LR.text);
    lv_style_set_pad_row(&LR.text, 2);
    /* The second line and the value: F_SM MUTED; ACCENT_FG on a chosen (amber) row. */
    lv_style_init(&LR.sub);
    lv_style_set_text_font(&LR.sub, GFX_F_SM);
    lv_style_set_text_color(&LR.sub, COL(GFX_C_MUTED));
    lv_style_init(&LR.sub_on);
    lv_style_set_text_color(&LR.sub_on, COL(GFX_C_ACCENT_FG));
    /* The icon tile: 52 x 52, radius 12; the app's colour with ACCENT_FG initials (F_MD). */
    lv_style_init(&LR.tile);
    lv_style_set_radius(&LR.tile, GFX_RADIUS);
    lv_style_set_bg_opa(&LR.tile, LV_OPA_COVER);
    lv_style_init(&LR.tile_glyph);
    lv_style_set_text_font(&LR.tile_glyph, GFX_F_MD);
    lv_style_set_text_color(&LR.tile_glyph, COL(GFX_C_ACCENT_FG));
    lv_style_init(&LR.tile_new_glyph);
    lv_style_set_text_font(&LR.tile_new_glyph, GFX_F_MD);
    lv_style_set_text_color(&LR.tile_new_glyph, COL(GFX_C_TEXT));
    /* The row action: a 52 px square button, radius 12, LV_SYMBOL_LIST in F_MD MUTED; one step off the row. */
    lv_style_init(&LR.act);
    lv_style_set_radius(&LR.act, GFX_RADIUS);
    lv_style_set_pad_all(&LR.act, 0);
    lv_style_set_min_height(&LR.act, GFX_ROW_ICON);
    bgfg(&LR.act_flat, GFX_C_CARD_HI, GFX_C_MUTED);
    bgfg(&LR.act_raised, GFX_C_CARD, GFX_C_MUTED);
    bgfg(&LR.act_pr, GFX_C_LINE, GFX_C_TEXT);
    lv_style_init(&LR.act_glyph);
    lv_style_set_text_font(&LR.act_glyph, GFX_F_MD);
}

static void lr_delete_cb(lv_event_t *e)
{
    lrow_t *r = lv_event_get_user_data(e);
    lv_free(r->name);
    lv_free(r);
}

static void lr_title(lrow_t *r, const char *title)
{
    lv_free(r->name);
    r->name = lv_strdup(title ? title : "");
    lv_label_set_text(r->title, r->name);
}

static lrow_t *lr_of(lv_obj_t *row)
{
    if (row == NULL) {
        return NULL;
    }
    uint32_t n = lv_obj_get_event_count(row);
    for (uint32_t i = 0; i < n; i++) {
        lv_event_dsc_t *d = lv_obj_get_event_dsc(row, i);
        if (lv_event_dsc_get_cb(d) == lr_delete_cb) {
            return lv_event_dsc_get_user_data(d);
        }
    }
    return NULL;
}

/* A chosen row is amber: its second line and value follow (MUTED on amber is 1.5:1). Only CHECKED is passed
 * on, not PRESSED: LV_OBJ_FLAG_STATE_TRICKLE would also press the row action with the row. LVGL 9.4 has no
 * state event; a state change that changes the row's styles (CHECKED does: amber) refreshes them and sends
 * LV_EVENT_STYLE_CHANGED. */
static void lr_state_cb(lv_event_t *e)
{
    lrow_t *r = lv_event_get_user_data(e);
    bool on = lv_obj_has_state(lv_event_get_current_target_obj(e), LV_STATE_CHECKED);
    lv_obj_t *subs[] = {r->detail, r->value};
    for (size_t i = 0; i < sizeof(subs) / sizeof(subs[0]); i++) {
        if (on != lv_obj_has_state(subs[i], LV_STATE_CHECKED)) {
            lv_obj_set_state(subs[i], LV_STATE_CHECKED, on);
        }
    }
}

/* A one-line label: "..." where the text does not fit. */
static lv_obj_t *lr_line(lv_obj_t *parent, bool sub)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    if (sub) {
        lv_obj_add_style(l, &LR.sub, 0);
        lv_obj_add_style(l, &LR.sub_on, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(l, status_label_style_cb, LV_EVENT_STYLE_CHANGED, NULL);
    status_label_fit(l);
    return l;
}

static void lr_text(lv_obj_t *l, const char *text)
{
    if (text == NULL) {
        return;                                         /* NULL keeps what is there */
    }
    lv_label_set_text(l, text);
    if (text[0]) {
        lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);         /* "" takes the line away: the title centres */
    }
}

lv_obj_t *gfx_list_row(lv_obj_t *parent, const char *icon, const char *title, const char *detail, const char *value,
                       lv_event_cb_t cb, void *user)
{
    lr_init();
    lrow_t *r = lv_zalloc(sizeof(*r));
    LV_ASSERT_MALLOC(r);
    lv_obj_t *b = lv_button_create(parent);
    r->raised = row_base(b, parent, GFX_ROW_H);
    lv_obj_add_style(b, &LR.shape, 0);
    lv_obj_add_event_cb(b, lr_delete_cb, LV_EVENT_DELETE, r);
    lv_obj_add_event_cb(b, lr_state_cb, LV_EVENT_STYLE_CHANGED, r);    /* LVGL 9.4 sends it on a state change */

    r->text = plain(b);
    lv_obj_remove_flag(r->text, LV_OBJ_FLAG_CLICKABLE);     /* a press anywhere on the row is the row's */
    lv_obj_add_style(r->text, &LR.text, 0);
    lv_obj_set_flex_flow(r->text, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_height(r->text, LV_SIZE_CONTENT);
    lv_obj_set_width(r->text, 0);
    lv_obj_set_flex_grow(r->text, 1);
    r->title = lr_line(r->text, false);                     /* TEXT from the button; ACCENT_FG when CHECKED */
    lv_obj_set_width(r->title, lv_pct(100));
    lr_title(r, title);
    r->detail = lr_line(r->text, true);
    lv_obj_set_width(r->detail, lv_pct(100));
    lr_text(r->detail, detail ? detail : "");
    r->value = lr_line(b, true);
    lv_obj_set_width(r->value, LV_SIZE_CONTENT);            /* whole, never squeezed: the title gives way */
    lv_obj_set_flex_grow(r->value, 0);
    lr_text(r->value, value ? value : "");

    if (icon) {
        gfx_row_icon(b, icon, gfx_app_color(title), false);
    }
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    }
    return b;
}

void gfx_list_row_set(lv_obj_t *row, const char *title, const char *detail, const char *value)
{
    lrow_t *r = lr_of(row);
    if (r == NULL) {
        return;
    }
    if (title) {
        lr_title(r, title);
    }
    lr_text(r->detail, detail);
    lr_text(r->value, value);
}

void gfx_row_icon(lv_obj_t *row, const char *icon, uint32_t color, bool fresh)
{
    lrow_t *r = lr_of(row);
    if (r == NULL) {
        return;
    }
    if (r->icon == NULL) {
        r->icon = plain(row);
        lv_obj_remove_flag(r->icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_style(r->icon, &LR.tile, 0);
        lv_obj_set_size(r->icon, GFX_ROW_ICON, GFX_ROW_ICON);
        lv_obj_move_to_index(r->icon, 0);                   /* the left end of the row */
        r->glyph = lv_label_create(r->icon);
        lv_obj_center(r->glyph);
    }
    if (icon) {
        char ini[3];
        if (icon[0] == 0) {
            gfx_initials(r->name, ini);
            icon = ini;
        }
        lv_label_set_text(r->glyph, icon);
    }
    lv_obj_remove_flag(r->icon, LV_OBJ_FLAG_HIDDEN);
    /* "New" (an app only in the library, a file not opened yet): the colour as a 3 px edge on a tile one step
     * off the row, the glyph in TEXT. The launcher's ui_icon_library_only. */
    lv_obj_set_style_bg_color(r->icon, COL(fresh ? (r->raised ? GFX_C_CARD : GFX_C_CARD_HI) : color), 0);
    lv_obj_set_style_border_color(r->icon, COL(color), 0);
    lv_obj_set_style_border_width(r->icon, fresh ? 3 : 0, 0);
    lv_obj_remove_style(r->glyph, fresh ? &LR.tile_glyph : &LR.tile_new_glyph, 0);
    lv_obj_add_style(r->glyph, fresh ? &LR.tile_new_glyph : &LR.tile_glyph, 0);
}

lv_obj_t *gfx_row_action(lv_obj_t *row, const char *symbol, lv_event_cb_t cb, void *user)
{
    lrow_t *r = lr_of(row);
    if (r == NULL) {
        return NULL;
    }
    if (r->action == NULL) {
        r->action = lv_button_create(row);
        lv_obj_remove_style_all(r->action);
        lv_obj_add_style(r->action, &LR.act, 0);
        lv_obj_add_style(r->action, r->raised ? &LR.act_raised : &LR.act_flat, 0);
        lv_obj_add_style(r->action, &LR.act_pr, LV_STATE_PRESSED);
        lv_obj_set_size(r->action, GFX_ROW_ICON, GFX_ROW_ICON);
        lv_obj_t *l = lv_label_create(r->action);
        lv_obj_add_style(l, &LR.act_glyph, 0);
        lv_obj_center(l);
    }
    lv_label_set_text(lv_obj_get_child(r->action, 0), symbol ? symbol : LV_SYMBOL_LIST);
    if (cb) {
        lv_obj_add_event_cb(r->action, cb, LV_EVENT_CLICKED, user);
    }
    return r->action;
}

void gfx_row_value_color(lv_obj_t *row, uint32_t color)
{
    lv_obj_t *v = NULL;
    lrow_t *r = lr_of(row);
    if (r) {
        v = r->value;
    } else if (row && lv_obj_get_child_count(row) >= 2 && lv_obj_check_type(lv_obj_get_child(row, 1), &lv_label_class)) {
        v = lv_obj_get_child(row, 1);                   /* gfx_row_button(): the value is child 1 */
    }
    if (v) {
        /* A local style at the default state: CHECKED (ACCENT_FG) and PRESSED (TEXT) styles still win. */
        lv_obj_set_style_text_color(v, COL(color), LV_STATE_DEFAULT);
    }
}

/* ---- the compact row's colour marker */

#define MARK_SIZE 22
#define MARK_PAD  20            /* the compact row's own side padding */

static void mark_draw_cb(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int32_t cy = (a.y1 + a.y2) / 2;
    lv_area_t m = {a.x1 + MARK_PAD, cy - MARK_SIZE / 2, a.x1 + MARK_PAD + MARK_SIZE - 1, cy - MARK_SIZE / 2 + MARK_SIZE - 1};
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = COL((uint32_t)(uintptr_t)lv_event_get_user_data(e));
    d.bg_opa = LV_OPA_COVER;
    d.radius = 6;
    lv_draw_rect(lv_event_get_layer(e), &d, &m);
}

void gfx_row_marker(lv_obj_t *row, uint32_t color)
{
    if (row == NULL) {
        return;
    }
    uint32_t n = lv_obj_get_event_count(row);
    for (uint32_t i = 0; i < n; i++) {
        lv_event_dsc_t *d = lv_obj_get_event_dsc(row, i);
        if (lv_event_dsc_get_cb(d) == mark_draw_cb) {
            lv_obj_remove_event(row, i);                /* again: the new colour replaces the old */
            break;
        }
    }
    /* Drawn on the row, not a child: the row's children stay the label (0) and the value (1). */
    lv_obj_set_style_pad_left(row, MARK_PAD + MARK_SIZE + GFX_GAP, 0);
    lv_obj_add_event_cb(row, mark_draw_cb, LV_EVENT_DRAW_MAIN_END, (void *)(uintptr_t)color);
    lv_obj_invalidate(row);
}
