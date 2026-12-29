/* sapp_remote_panel(): web control on an app's settings page. Host-tested with the sign (tests/host/test_remote_badge.c). */
#include <stdlib.h>
#include <string.h>
#include "gfx.h"
#include "gfx_theme.h"
#include "sapp_remote.h"

#define ENDED_MS 5000

typedef struct {
    lv_obj_t *state, *end;
    lv_timer_t *timer;
    bool ended;
    uint32_t ended_at;
} panel_t;

static void refresh(lv_timer_t *t)
{
    panel_t *p = lv_timer_get_user_data(t);
    bool on = sapp_remote_running();
    int n = on ? sapp_remote_sessions() : 0;
    if (p->ended && lv_tick_elaps(p->ended_at) > ENDED_MS) {
        p->ended = false;
    }
    char s[96];
    if (!on) {
        lv_strlcpy(s, "Off. Turn it on in the launcher: Settings, Remote control.", sizeof(s));
    } else if (p->ended && n == 0) {
        lv_strlcpy(s, "Every session was ended. Browsers and the phone app must sign in again.", sizeof(s));
    } else if (n == 0) {
        lv_strlcpy(s, "On. No browser or phone is using it now.", sizeof(s));
    } else {
        lv_snprintf(s, sizeof(s), "On. In use now by %d session%s.", n, n == 1 ? "" : "s");
    }
    if (strcmp(s, lv_label_get_text(p->state))) {
        lv_label_set_text(p->state, s);
    }
    if (on == lv_obj_has_state(p->end, LV_STATE_DISABLED)) {
        on ? lv_obj_remove_state(p->end, LV_STATE_DISABLED) : lv_obj_add_state(p->end, LV_STATE_DISABLED);
    }
}

static void on_end(lv_event_t *e)
{
    panel_t *p = lv_event_get_user_data(e);
    sapp_remote_end_sessions();
    p->ended = true;
    p->ended_at = lv_tick_get();
    refresh(p->timer);
}

static void on_delete(lv_event_t *e)
{
    panel_t *p = lv_event_get_user_data(e);
    lv_timer_delete(p->timer);
    free(p);
}

lv_obj_t *sapp_remote_panel(lv_obj_t *parent)
{
    panel_t *p = calloc(1, sizeof(*p));
    if (!p) {
        return NULL;
    }
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(box, GFX_GAP, 0);
    gfx_focus_room(box);
    p->state = gfx_label(box, "", GFX_F_SM, GFX_C_MUTED);
    lv_label_set_long_mode(p->state, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(p->state, 1);
    p->end = gfx_button(box, "End sessions", GFX_BTN_NORMAL, on_end, p);
    p->timer = lv_timer_create(refresh, 500, p);
    lv_obj_add_event_cb(box, on_delete, LV_EVENT_DELETE, p);
    refresh(p->timer);
    return box;
}
