/*
 * Theme gallery for device checks of sapp_gfx's theme. Not an app for people.
 *
 * One screen, as an app builds it (gfx_topbar, gfx_body, two columns):
 *   - left, on the screen: standard rows (gfx_list_row) in a gfx_list, as the launcher's Library in list
 *     mode: an installed app, a "new" app (the outlined tile), a folder and a file with row actions, a
 *     chosen row, a row with no icon and a chevron, and more rows to scroll;
 *   - right, on a card: compact rows (gfx_row_button with gfx_row_marker), as the launcher's Storage page,
 *     a chosen one, and the theme's lv_list.
 * A tap on a row (or Enter on it) marks it chosen; a row action shows a toast. Esc or Return to Sentinel
 * leaves. Compare a screenshot with the launcher's Library (list mode) and Storage page.
 *
 * The console command `lvassert` fails an LVGL assertion on purpose, to check that it panics and leaves a crash
 * record (sapp_gfx/lvgl_assert.h). Only here: no app has it.
 */
#include <stdio.h>
#include "esp_log.h"
#include "lvgl.h"
#include "board.h"
#include "gfx.h"
#include "gfx_theme.h"
#include "sapp.h"
#include "sapp_console.h"

static const char *TAG = "gallery";

static void on_row(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_current_target_obj(e);
    lv_obj_set_state(row, LV_STATE_CHECKED, !lv_obj_has_state(row, LV_STATE_CHECKED));
}

static void on_action(lv_event_t *e)
{
    gfx_toast(lv_event_get_user_data(e), 0);
}

static void standard_rows(lv_obj_t *list)
{
    lv_obj_t *r = gfx_list_row(list, "", "Retro Plus", "v0.1.0  " LV_SYMBOL_BULLET "  1.4 MB  " LV_SYMBOL_BULLET
                               "  started 3 days ago", "On the Tab5", on_row, NULL);
    gfx_row_value_color(r, GFX_C_OK);
    gfx_row_action(r, NULL, on_action, "Retro Plus: actions");
    r = gfx_list_row(list, "", "Room Sentry", "6f53cba  " LV_SYMBOL_BULLET "  " LV_SYMBOL_SD_CARD "  3.0 MB  " LV_SYMBOL_BULLET
                     "  never started", "In the library", on_row, NULL);
    gfx_row_icon(r, NULL, gfx_app_color("Room Sentry"), true);
    gfx_row_action(r, NULL, on_action, "Room Sentry: actions");
    r = gfx_list_row(list, LV_SYMBOL_DIRECTORY, "audio", "2026-12-04 16:36", "12 items", on_row, NULL);
    gfx_row_icon(r, NULL, GFX_C_INFO, false);
    gfx_row_action(r, NULL, on_action, "audio: actions");
    r = gfx_list_row(list, LV_SYMBOL_FILE, "field-survey-north-ridge-all-stations-final-v3.csv", "2026-12-07 14:05",
                     "48 KB", on_row, NULL);
    gfx_row_icon(r, NULL, GFX_C_OK, false);
    gfx_row_action(r, NULL, on_action, "csv: actions");
    lv_obj_add_state(r, LV_STATE_CHECKED);
    gfx_list_row(list, NULL, "A row with no icon and no second line", NULL, LV_SYMBOL_RIGHT, on_row, NULL);
    static const char *const APPS[] = {"Camera Bench", "Asset Inventory", "Screen Streamer", "Audio Toolkit",
                                       "Field Reference", "MeshCore", "Network Toolkit", "Serial Console"};
    for (size_t i = 0; i < sizeof(APPS) / sizeof(APPS[0]); i++) {
        char sub[64];
        snprintf(sub, sizeof(sub), "v0.%u.0  " LV_SYMBOL_BULLET "  %s%u.%u MB", (unsigned)(i + 1),
                 i % 3 ? "" : LV_SYMBOL_SD_CARD "  ", (unsigned)(1 + i % 3), (unsigned)(i * 3 % 10));
        r = gfx_list_row(list, "", APPS[i], sub, i % 3 ? "On the Tab5" : "In the library", on_row, NULL);
        if (i % 3 == 0) {
            gfx_row_icon(r, NULL, gfx_app_color(APPS[i]), true);
        } else {
            gfx_row_value_color(r, GFX_C_OK);
        }
        gfx_row_action(r, NULL, on_action, (void *)APPS[i]);
    }
}

static void compact_rows(lv_obj_t *card)
{
    gfx_label(card, "Storage", GFX_F_LG, GFX_C_ACCENT);
    lv_obj_t *list = gfx_list(card);
    lv_obj_t *r = gfx_row_button(list, "Sentinel Bootloader and settings", "1.0 MB reserved", NULL, NULL);
    gfx_row_marker(r, GFX_C_MUTED);
    static const char *const APPS[] = {"Retro Plus", "Room Sentry", "Camera Bench", "Asset Inventory"};
    for (size_t i = 0; i < sizeof(APPS) / sizeof(APPS[0]); i++) {
        char v[40];
        snprintf(v, sizeof(v), "%u.%u MB in %u parts  " LV_SYMBOL_RIGHT, (unsigned)(1 + i), (unsigned)(4 * i % 10),
                 (unsigned)(1 + i % 2));
        r = gfx_row_button(list, APPS[i], v, on_row, NULL);
        gfx_row_marker(r, gfx_app_color(APPS[i]));
    }
    r = gfx_row_button(list, "A chosen row", "Saved", on_row, NULL);
    lv_obj_add_state(r, LV_STATE_CHECKED);
    gfx_label(card, "lv_list", GFX_F_LG, GFX_C_ACCENT);
    lv_obj_t *ls = lv_list_create(card);
    lv_obj_set_width(ls, lv_pct(100));
    lv_obj_set_height(ls, 2 * GFX_ROW_H_COMPACT + GFX_ROW_GAP_COMPACT + 12);
    lv_list_add_text(ls, "Section");
    for (int i = 0; i < 3; i++) {
        char t[24];
        snprintf(t, sizeof(t), "lv_list entry %d", i + 1);
        lv_obj_add_event_cb(lv_list_add_button(ls, LV_SYMBOL_FILE, t), on_row, LV_EVENT_CLICKED, NULL);
    }
}

/* As a press handler of an app with a NULL object: on the UI task, with the screen locked. */
static void fail_assertion(void *arg)
{
    (void)arg;
    lv_obj_get_child(NULL, 0);
}

static void cmd_lvassert(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    console_ok("lvassert: the app panics now");
    gfx_lock();
    lv_async_call(fail_assertion, NULL);
    gfx_unlock();
}

void app_main(void)
{
    gfx_early_init();
    /* static: before v0.30.0 sapp_init() kept the pointer, and a compound literal died with app_main */
    static const sapp_info_t info = {.name = "Theme gallery", .id = "gallery"};
    sapp_init(&info);
    /* The order every app uses: gfx_init() needs the panel (board_display_init()) and touch. */
    esp_err_t err = board_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "board init failed: %s", esp_err_to_name(err));
        return;
    }
    err = board_display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
        return;
    }
    board_touch_init();
    gfx_init();
    console_register("lvassert", "lvassert: fail an LVGL assertion on purpose (this test app only)", cmd_lvassert);
    gfx_register_cmds();                /* shot, tap, drag, settle: the bench takes its screenshots with them */

    gfx_lock();
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    lv_obj_t *bar = gfx_topbar(scr, "Theme gallery", &actions);
    gfx_label(gfx_topbar_status(bar), "List rows (v0.30.0)", GFX_F_MD, GFX_C_MUTED);
    gfx_return_button(actions, NULL, NULL);
    lv_obj_t *body = gfx_body(scr);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, GFX_GAP, 0);

    lv_obj_t *left = lv_obj_create(body);
    lv_obj_remove_style_all(left);
    lv_obj_remove_flag(left, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_height(left, lv_pct(100));
    lv_obj_set_flex_grow(left, 3);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    gfx_focus_room(left);
    standard_rows(gfx_list(left));

    lv_obj_t *card = gfx_card(body);
    lv_obj_set_height(card, lv_pct(100));
    lv_obj_set_flex_grow(card, 2);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, GFX_GAP, 0);
    compact_rows(card);
    gfx_unlock();
}
