/*
 * mirror_panel_create(): "Screen mirror" for an app's settings page. A switch, the address to
 * open, whether someone is watching, and optionally the certificate's fingerprint. Text colour
 * and font come from the parent.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sapp_mirror.h"

typedef struct {
    lv_obj_t *sw, *state, *fp;
    lv_timer_t *timer;
    int8_t fp_on;               /* the mirror's state when the fingerprint was last shown */
} panel_t;

static volatile bool s_busy;    /* a switch is being turned (making a certificate takes a second) */

static void set_task(void *arg)
{
    mirror_set_on(arg != NULL);
    s_busy = false;
    vTaskDelete(NULL);
}

static void on_switch(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    if (s_busy) {
        return;                 /* refresh() puts the switch back */
    }
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    s_busy = true;
    if (xTaskCreate(set_task, "mirror-set", 8192, on ? (void *)1 : NULL, 3, NULL) != pdPASS) {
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
    mirror_status_t st;
    mirror_status(&st);
    bool busy = s_busy;
    if (!busy && lv_obj_has_state(p->sw, LV_STATE_CHECKED) != st.on) {
        if (st.on) {
            lv_obj_add_state(p->sw, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(p->sw, LV_STATE_CHECKED);
        }
    }
    char url[48], text[160];
    mirror_url(url, sizeof(url));
    if (busy) {
        snprintf(text, sizeof(text), "Working...");
    } else if (st.error[0]) {
        snprintf(text, sizeof(text), "Not running: %s", st.error);
    } else if (!st.on) {
        snprintf(text, sizeof(text), "Off. When on, this screen can be seen and used from a browser, with the app password.");
    } else if (!url[0]) {
        snprintf(text, sizeof(text), "On. Waiting for a network address.");
    } else {
        snprintf(text, sizeof(text), "%s%s", url, st.watched ? "\nBeing watched now" : "\nOpen it in a browser; any user name");
    }
    set_text(p->state, text);
    if (p->fp && !busy && p->fp_on != (int8_t)st.on) {
        p->fp_on = (int8_t)st.on;   /* parsing the certificate is not free: only when the state changes */
        char fp[96], line[136];
        mirror_fingerprint(fp);
        if (st.on && fp[0]) {
            snprintf(line, sizeof(line), "Certificate fingerprint (SHA-256):\n%s", fp);
        } else {
            line[0] = 0;
        }
        set_text(p->fp, line);
    }
}

static void on_delete(lv_event_t *e)
{
    panel_t *p = lv_event_get_user_data(e);
    lv_timer_delete(p->timer);
    free(p);
}

lv_obj_t *mirror_panel_create(lv_obj_t *parent, bool show_fingerprint)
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
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *hd = lv_obj_create(box);
    lv_obj_remove_style_all(hd);
    lv_obj_set_size(hd, LV_PCT(100), 40);
    lv_obj_remove_flag(hd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *title = lv_label_create(hd);
    lv_label_set_text(title, "Screen mirror");
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);
    p->sw = lv_switch_create(hd);
    lv_obj_set_size(p->sw, 70, 36);
    lv_obj_align(p->sw, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(p->sw, on_switch, LV_EVENT_VALUE_CHANGED, NULL);

    p->state = lv_label_create(box);
    lv_label_set_text(p->state, "");
    lv_obj_set_width(p->state, LV_PCT(100));
    lv_label_set_long_mode(p->state, LV_LABEL_LONG_WRAP);
    if (show_fingerprint) {
        p->fp = lv_label_create(box);
        lv_label_set_text(p->fp, "");
        lv_obj_set_width(p->fp, LV_PCT(100));
        lv_label_set_long_mode(p->fp, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_opa(p->fp, LV_OPA_70, 0);
#if LV_FONT_MONTSERRAT_14
        lv_obj_set_style_text_font(p->fp, &lv_font_montserrat_14, 0);
#endif
    }
    p->fp_on = -1;
    p->timer = lv_timer_create(refresh, 500, p);
    lv_obj_add_event_cb(box, on_delete, LV_EVENT_DELETE, p);
    refresh(p->timer);
    return box;
}
