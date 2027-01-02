/*
 * Places of the screen that screenshots show blank (gfx_private_area(), gfx.h). Everything here runs with gfx_lock held.
 *
 * What counts is not where the object is but where the frame buffer still shows it: after it moved or was deleted, the old
 * picture stays until the next refresh. So each slot remembers what the last two refreshes drew, and lives on after its
 * object until two refreshes are over.
 */
#include <string.h>
#include "gfx.h"
#include "gfx_priv.h"

#define SLOTS 4
#define DRAWN 2

typedef struct {
    lv_obj_t *obj;              /* NULL: deleted */
    lv_display_t *disp;
    lv_area_t drawn[DRAWN];     /* where the last refreshes put it, in logical coordinates */
    int left;                   /* refreshes until the slot is free, once obj is NULL */
    bool used;
} priv_t;

static priv_t s_priv[SLOTS];
static lv_display_t *s_hooked;
static bool s_all;              /* no slot was free: everything is blank, rather than something shown by mistake */

static void on_refreshed(lv_event_t *e)
{
    (void)e;
    for (int i = 0; i < SLOTS; i++) {
        priv_t *p = &s_priv[i];
        if (!p->used) {
            continue;
        }
        if (!p->obj) {
            if (--p->left <= 0) {
                memset(p, 0, sizeof(*p));
            }
            continue;
        }
        p->drawn[1] = p->drawn[0];
        lv_obj_get_coords(p->obj, &p->drawn[0]);
    }
}

static void on_deleted(lv_event_t *e)
{
    priv_t *p = lv_event_get_user_data(e);
    if (p->obj == lv_event_get_target_obj(e)) {
        p->obj = NULL;
        p->left = DRAWN;
    }
}

void gfx_private_area(lv_obj_t *obj)
{
    lv_display_t *d = lv_obj_get_display(obj);
    if (s_hooked != d) {
        s_hooked = d;
        lv_display_add_event_cb(d, on_refreshed, LV_EVENT_REFR_READY, NULL);
    }
    for (int i = 0; i < SLOTS; i++) {
        if (s_priv[i].used && s_priv[i].obj == obj) {
            return;
        }
    }
    for (int i = 0; i < SLOTS; i++) {
        priv_t *p = &s_priv[i];
        if (!p->used) {
            lv_obj_update_layout(obj);
            *p = (priv_t){.obj = obj, .disp = d, .used = true};
            lv_obj_get_coords(obj, &p->drawn[0]);
            p->drawn[1] = p->drawn[0];
            lv_obj_add_event_cb(obj, on_deleted, LV_EVENT_DELETE, p);
            return;
        }
    }
    s_all = true;
}

static void blank(uint16_t *px, int w, int h, lv_area_t a, lv_display_t *rotate)
{
    if (rotate) {
        lv_display_rotate_area(rotate, &a);
    }
    lv_area_t all = {0, 0, w - 1, h - 1}, r;
    if (!lv_area_intersect(&r, &a, &all)) {
        return;
    }
    uint16_t c = lv_color_to_u16(lv_color_hex(0x808080));
    for (int y = r.y1; y <= r.y2; y++) {
        for (int x = r.x1; x <= r.x2; x++) {
            px[y * w + x] = c;
        }
    }
}

void gfx_private_blank(uint16_t *px, int w, int h, bool native)
{
    if (s_all) {
        memset(px, 0, (size_t)w * (size_t)h * 2);
        return;
    }
    for (int i = 0; i < SLOTS; i++) {
        priv_t *p = &s_priv[i];
        if (!p->used) {
            continue;
        }
        for (int k = 0; k < DRAWN; k++) {
            blank(px, w, h, p->drawn[k], native ? p->disp : NULL);
        }
        if (p->obj) {
            lv_area_t now;
            lv_obj_get_coords(p->obj, &now);
            blank(px, w, h, now, native ? p->disp : NULL);
        }
    }
}
