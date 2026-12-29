/*
 * The Return to Sentinel button, every app's way out (gfx_return_button, see gfx_theme.h).
 *
 * Not in theme.c: it calls sapp_core's sapp_return_to_launcher(), and the launcher compiles theme.c
 * directly. The launcher has no use for it either: it is where this button goes.
 */
#include "gfx.h"
#include "gfx_theme.h"
#include "gfx_kbd.h"
#include "sapp.h"

static void return_cb(lv_event_t *e)
{
    (void)e;
    sapp_return_to_launcher();
}

lv_obj_t *gfx_return_button(lv_obj_t *actions, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = gfx_button(actions, LV_SYMBOL_HOME "  Return to Sentinel", GFX_BTN_NORMAL, cb ? cb : return_cb,
                             cb ? user : NULL);
    gfx_kbd_mark_return(b);         /* an app's own Back or Close in the same scope wins (gfx.h, "Esc") */
    return b;
}
