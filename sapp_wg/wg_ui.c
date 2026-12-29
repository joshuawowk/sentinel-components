/*
 * wg_panel_create(): "VPN (WireGuard)" for an app's settings page. A switch, the tunnel's state,
 * this Tab5's public key, and a button to import /sdcard/sentinel/wg0.conf when it is there.
 * Text colour and font come from the parent.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "gfx_theme.h"
#include "sapp_wg.h"

typedef struct {
    lv_obj_t *sw, *state, *key, *import;
    lv_timer_t *timer;
    uint8_t ticks;
    uint32_t key_gen;
} panel_t;

static volatile bool s_busy;            /* an import or switch is running */
static char s_note[128];                /* the last import's result, shown until the next one */

static void set_task(void *arg)
{
    wg_set_on(arg != NULL);
    s_busy = false;
    vTaskDelete(NULL);
}

static void import_task(void *arg)
{
    (void)arg;
    char err[96];
    if (wg_import(WG_DEFAULT_CONF, err, sizeof(err)) == ESP_OK) {
        if (err[0]) {
            snprintf(s_note, sizeof(s_note), "Imported wg0.conf, but %s.", err);
        } else {
            snprintf(s_note, sizeof(s_note), "Imported wg0.conf; its keys were overwritten on the card.");
        }
    } else {
        snprintf(s_note, sizeof(s_note), "Import failed: %s", err);
    }
    s_busy = false;
    vTaskDelete(NULL);
}

static void on_switch(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    if (s_busy) {
        return;                         /* refresh() puts the switch back */
    }
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    s_busy = true;
    if (xTaskCreate(set_task, "wg-set", 4096, on ? (void *)1 : NULL, 3, NULL) != pdPASS) {
        s_busy = false;
    }
}

static void on_import(lv_event_t *e)
{
    (void)e;
    if (s_busy) {
        return;
    }
    s_busy = true;
    if (xTaskCreate(import_task, "wg-import", 6144, NULL, 3, NULL) != pdPASS) {
        s_busy = false;
    }
}

static void set_text(lv_obj_t *l, const char *text)
{
    if (strcmp(lv_label_get_text(l), text)) {
        lv_label_set_text(l, text);
    }
}

static void refresh(lv_timer_t *t)
{
    panel_t *p = lv_timer_get_user_data(t);
    wg_status_t st;
    wg_status(&st);
    bool busy = s_busy;
    if (!busy && lv_obj_has_state(p->sw, LV_STATE_CHECKED) != st.on) {
        if (st.on) {
            lv_obj_add_state(p->sw, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(p->sw, LV_STATE_CHECKED);
        }
    }
    char text[240];
    switch (busy ? (wg_state_t)-1 : st.state) {
    case WG_OFF:
        snprintf(text, sizeof(text), "Off. When on, the app reaches a lab network through a WireGuard peer.");
        break;
    case WG_NOT_SET_UP:
        snprintf(text, sizeof(text), "Not set up: %s", st.error);
        break;
    case WG_WAIT_NET:
        snprintf(text, sizeof(text), "Waiting for a network.");
        break;
    case WG_WAIT_CLOCK:
        snprintf(text, sizeof(text), "Waiting for the clock to be set.");
        break;
    case WG_RESOLVING:
        snprintf(text, sizeof(text), "Looking up %s%s%s", st.endpoint[0] ? st.endpoint : "the endpoint",
                 st.error[0] ? ": " : "", st.error);
        break;
    case WG_CONNECTING:
        snprintf(text, sizeof(text), "Connecting to %s, no answer yet.", st.endpoint);
        break;
    case WG_UP:
        snprintf(text, sizeof(text), "Up: %s, %u route%s, last handshake %ld s ago.", st.addr, st.routes,
                 st.routes == 1 ? "" : "s", (long)st.handshake_s);
        break;
    default:
        snprintf(text, sizeof(text), "Working...");
        break;
    }
    if (s_note[0] && !busy) {
        size_t n = strlen(text);
        snprintf(text + n, sizeof(text) - n, "\n%s", s_note);
    }
    set_text(p->state, text);

    /* The key changes only by an import or a new key; the file is looked for every 3 s. */
    if (p->ticks == 0 || st.key_gen != p->key_gen) {
        p->key_gen = st.key_gen;
        char pub[45], line[80];
        wg_pubkey(pub);
        if (pub[0]) {
            snprintf(line, sizeof(line), "This Tab5's public key:\n%s", pub);
        } else {
            line[0] = 0;
        }
        set_text(p->key, line);
    }
    if (p->ticks++ % 6 == 0) {
        struct stat sb;
        if (stat(WG_DEFAULT_CONF, &sb) == 0) {
            lv_obj_remove_flag(p->import, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(p->import, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void on_delete(lv_event_t *e)
{
    panel_t *p = lv_event_get_user_data(e);
    lv_timer_delete(p->timer);
    free(p);
}

lv_obj_t *wg_panel_create(lv_obj_t *parent)
{
    panel_t *p = calloc(1, sizeof(*p));
    if (!p) {
        return NULL;
    }
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box, 6, 0);
    lv_obj_set_style_text_color(box, lv_color_hex(GFX_C_TEXT), 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *hd = lv_obj_create(box);
    lv_obj_remove_style_all(hd);
    lv_obj_set_size(hd, LV_PCT(100), 40);
    lv_obj_remove_flag(hd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *title = lv_label_create(hd);
    lv_label_set_text(title, "VPN (WireGuard)");
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);
    p->sw = lv_switch_create(hd);
    lv_obj_set_size(p->sw, 70, 36);
    lv_obj_align(p->sw, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(p->sw, on_switch, LV_EVENT_VALUE_CHANGED, NULL);

    p->state = lv_label_create(box);
    lv_label_set_text(p->state, "");
    lv_obj_set_width(p->state, LV_PCT(100));
    lv_label_set_long_mode(p->state, LV_LABEL_LONG_WRAP);

    p->key = lv_label_create(box);
    lv_label_set_text(p->key, "");
    lv_obj_set_width(p->key, LV_PCT(100));
    lv_label_set_long_mode(p->key, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(p->key, GFX_F_SM, 0);

    p->import = lv_button_create(box);
    gfx_style_button(p->import, GFX_BTN_NORMAL);
    lv_obj_t *bl = lv_label_create(p->import);
    lv_label_set_text(bl, "Import wg0.conf from the SD card");
    lv_obj_center(bl);
    lv_obj_add_event_cb(p->import, on_import, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(p->import, LV_OBJ_FLAG_HIDDEN);

    p->timer = lv_timer_create(refresh, 500, p);
    lv_obj_add_event_cb(box, on_delete, LV_EVENT_DELETE, p);
    refresh(p->timer);
    return box;
}
