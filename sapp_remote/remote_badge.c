/*
 * The "Remote" indicator, top centre. It lives on the system layer, not the top layer, as the radio
 * banner and gfx_toast() do: on the top layer the Tab5 Keyboard (kbd.c) would take it for a dialog in front of
 * the app, the video window would step aside for as long as a phone stays connected, and an app
 * that closes its dialogs by going through that layer would delete it.
 *
 * Pictures of the video window go over the system layer, so the window leaves the indicator's rows
 * free (gfx_video_top_rows()), and they are black meanwhile, as the bars beside a picture are.
 */
#include "remote_badge.h"
#include "gfx.h"
#include "gfx_theme.h"

#define GAP 8                               /* above and below the badge */

static lv_obj_t *s_strip, *s_badge;         /* the strip is the screen's width; only the badge takes taps */
static bool (*s_active)(void);
static void (*s_tapped)(void);

static void on_badge(lv_event_t *e)
{
    (void)e;
    s_tapped();
}

static int32_t strip_bottom(void)
{
    return lv_obj_get_y(s_strip) + lv_obj_get_height(s_strip);
}

/* Decided while drawing: a full-screen header (gfx_fullscreen_bar) that slides in over the window takes the
 * rows, and must not be under a black strip. */
static void on_strip_draw(lv_event_t *e)
{
    if (!gfx_video_top_rows(strip_bottom())) {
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

/* At the top; below the radio banner (sapp_radio, on the system layer too) when it shows. */
static void place(void)
{
    int32_t y = 0;
    lv_obj_t *sys = lv_layer_sys();
    for (uint32_t i = 0; i < lv_obj_get_child_count(sys); i++) {
        lv_obj_t *c = lv_obj_get_child(sys, (int32_t)i);
        if (c == s_strip || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) {
            continue;
        }
        lv_obj_update_layout(c);
        int32_t top = lv_obj_get_y(c);
        int32_t below = top + lv_obj_get_height(c);
        if (top < 48 && below > y) {
            y = below;
        }
    }
    lv_obj_set_pos(s_strip, 0, y);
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
    gfx_video_top_rows(on ? strip_bottom() : 0);
}

void rb_make(bool (*active)(void), void (*tapped)(void))
{
    s_active = active;
    s_tapped = tapped;
    s_strip = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_strip);
    lv_obj_remove_flag(s_strip, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);    /* touches go through */
    lv_obj_set_size(s_strip, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(s_strip, GAP, 0);
    lv_obj_add_flag(s_strip, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_strip, on_strip_draw, LV_EVENT_DRAW_MAIN, NULL);
    s_badge = lv_label_create(s_strip);
    lv_label_set_text(s_badge, LV_SYMBOL_EYE_OPEN " Remote");
    lv_obj_set_style_text_color(s_badge, lv_color_hex(GFX_C_ACCENT_FG), 0);
    lv_obj_set_style_bg_color(s_badge, lv_color_hex(GFX_C_ACCENT), 0);
    lv_obj_set_style_bg_opa(s_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_badge, 10, 0);
    lv_obj_set_style_pad_ver(s_badge, 5, 0);
    lv_obj_set_style_radius(s_badge, 6, 0);
    lv_obj_align(s_badge, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_add_flag(s_badge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_badge, on_badge, LV_EVENT_CLICKED, NULL);
    lv_timer_create(tick, 500, NULL);
}
