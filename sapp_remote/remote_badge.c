/*
 * The "Remote" sign: 16 px high at the left end of the screen's top margin, over the title. Every header leaves
 * those 16 px (GFX_MARGIN) free of buttons, in portrait too, and has its title at the left. It is only shown: a tap goes to
 * whatever is under it. Sessions are ended where the user goes to do that (sapp_remote_panel()).
 *
 * It lives on the system layer, not the top layer, as the radio banner and gfx_toast() do: on the top layer the
 * Tab5 Keyboard (kbd.c) would take it for a dialog in front of the app, the video window would step aside for as
 * long as a phone stays connected, and an app that closes its dialogs by going through that layer would delete it.
 *
 * Pictures of the video window go over the system layer, so the window leaves the sign's rows free
 * (gfx_video_top_rows()), and they are black meanwhile, as the bars beside a picture are.
 */
#include "remote_badge.h"
#include "gfx.h"
#include "gfx_theme.h"

#define SIGN_H GFX_MARGIN

static lv_obj_t *s_strip, *s_badge;         /* the strip is the screen's width, for the black over a video */
static bool (*s_active)(void);
static bool s_band;                         /* the strip as last drawn in full: black over a video's rows */
static bool s_mixed;                        /* a part of it was drawn the other way since */

static int32_t strip_bottom(void)
{
    return lv_obj_get_y(s_strip) + SIGN_H;
}

/* Decided while drawing: a full-screen header (gfx_fullscreen_bar) that slides in over the window takes the
 * rows, and must not be under a black strip. */
static void on_strip_draw(lv_event_t *e)
{
    bool band = gfx_video_top_rows(strip_bottom());
    if (band != s_band) {
        s_mixed = true;
    }
    if (!band) {
        return;
    }
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_black();
    d.bg_opa = LV_OPA_COVER;
    lv_area_t a;
    lv_obj_get_coords(s_strip, &a);
    lv_draw_rect(lv_event_get_layer(e), &d, &a);
}

/* At the top; below what else is there on the system layer (sapp_radio's banner on a narrow screen). */
static void place(void)
{
    lv_obj_t *sys = lv_layer_sys();
    lv_obj_update_layout(sys);
    lv_area_t me;
    lv_obj_get_coords(s_badge, &me);
    int32_t y = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(sys); i++) {
        lv_obj_t *c = lv_obj_get_child(sys, (int32_t)i);
        lv_area_t a;
        lv_obj_get_coords(c, &a);
        if (c != s_strip && !lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) && a.x1 <= me.x2 && a.x2 >= me.x1 && a.y1 < y + SIGN_H &&
            a.y2 >= y) {
            y = a.y2 + 1;
        }
    }
    lv_obj_set_y(s_strip, y);
    lv_obj_update_layout(s_strip);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    bool on = s_active();
    if (on) {
        place();
    }
    if (on == lv_obj_has_flag(s_strip, LV_OBJ_FLAG_HIDDEN)) {
        if (on) {
            lv_obj_remove_flag(s_strip, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(s_strip);
        } else {
            lv_obj_add_flag(s_strip, LV_OBJ_FLAG_HIDDEN);
        }
    }
    /* A video window starts, stops or steps aside without LVGL drawing here: what is left on these rows
     * is then the strip as it was, or an old piece of the picture. */
    bool band = gfx_video_top_rows(on ? strip_bottom() : 0);
    if (band != s_band || s_mixed) {
        s_band = band;
        s_mixed = false;
        lv_obj_invalidate(s_strip);
    }
}

void rb_make(bool (*active)(void))
{
    s_active = active;
    s_strip = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_strip);
    lv_obj_remove_flag(s_strip, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_strip, lv_pct(100), SIGN_H);
    lv_obj_add_flag(s_strip, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_strip, on_strip_draw, LV_EVENT_DRAW_MAIN, NULL);
    s_badge = lv_label_create(s_strip);
    lv_label_set_text(s_badge, LV_SYMBOL_EYE_OPEN " Remote");
    lv_obj_remove_flag(s_badge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_height(s_badge, SIGN_H);
    lv_obj_set_pos(s_badge, GFX_PAD, 0);
    lv_obj_set_style_text_font(s_badge, GFX_F_SM, 0);
    lv_obj_set_style_text_color(s_badge, lv_color_hex(GFX_C_ACCENT_FG), 0);
    lv_obj_set_style_bg_color(s_badge, lv_color_hex(GFX_C_ACCENT), 0);
    lv_obj_set_style_bg_opa(s_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_badge, 8, 0);
    lv_obj_set_style_pad_top(s_badge, -1, 0);       /* a line of 18 px, whose letters are 12 px high, in 16 px */
    lv_obj_set_style_radius(s_badge, 4, 0);
    lv_timer_create(tick, 250, NULL);
}
