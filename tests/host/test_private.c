/*
 * sapp_gfx/private.c over LVGL on the PC: the places that screenshots show grey. What counts is what the frame buffer still shows, so the
 * old place stays grey after a move and after the object is gone, until the screen was drawn again.
 */
#include <string.h>
#include "gfx.h"
#include "t.h"

#define W 1280
#define H 720
static uint16_t px[W * H];
static uint8_t band[W * 40 * 2];
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) { (void)a; (void)p; lv_display_flush_ready(d); }
static lv_display_t *D;
static uint16_t grey;

static void shot(bool native) { memset(px, 0xff, sizeof(px)); gfx_private_blank(px, native ? H : W, native ? W : H, native); }
static int count(void) { int n = 0; for (int i = 0; i < W * H; i++) { n += px[i] == grey; } return n; }
static bool at(int x, int y) { return px[y * W + x] == grey; }
static void draw(void) { lv_obj_invalidate(lv_screen_active()); lv_refr_now(D); }

static lv_obj_t *box(int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

int main(void)
{
    lv_init();
    D = lv_display_create(W, H);
    lv_display_set_color_format(D, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(D, band, NULL, sizeof(band), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(D, flush);
    grey = lv_color_to_u16(lv_color_hex(0x808080));
    shot(false);
    CHECK(count() == 0);

    lv_obj_t *o = box(100, 50, 64, 36);
    gfx_private_area(o);
    gfx_private_area(o);                                        /* twice is once */
    shot(false);
    CHECK(count() == 64 * 36 && at(100, 50) && at(163, 85) && !at(99, 50) && !at(164, 85));
    draw();
    /* moved, not drawn yet: both places; drawn once: still both, as the other frame buffer may be on the panel */
    lv_obj_set_pos(o, 400, 300);
    lv_obj_update_layout(o);
    shot(false);
    CHECK(count() == 2 * 64 * 36 && at(100, 50) && at(400, 300));
    draw();
    shot(false);
    CHECK(at(100, 50) && at(400, 300));
    draw();
    shot(false);
    CHECK(count() == 64 * 36 && at(400, 300));
    /* partly off the screen */
    lv_obj_set_pos(o, W - 10, H - 10);
    draw();
    draw();
    shot(false);
    CHECK(count() == 100);
    /* gone: grey until two refreshes are over */
    lv_obj_delete(o);
    shot(false);
    CHECK(count() == 100);
    draw();
    shot(false);
    CHECK(count() == 100);
    draw();
    shot(false);
    CHECK(count() == 0);

    /* the panel's own orientation: the same pixels, turned */
    for (int r = 0; r < 4; r++) {
        lv_display_set_rotation(D, (lv_display_rotation_t)r);
        o = box(20, 30, 50, 40);
        gfx_private_area(o);
        draw();
        memset(px, 0xff, sizeof(px));
        gfx_private_blank(px, W, H, true);
        lv_area_t a = {20, 30, 69, 69};
        lv_display_rotate_area(D, &a);
        CHECK(count() == 50 * 40 && px[a.y1 * W + a.x1] == grey && px[a.y2 * W + a.x2] == grey);
        lv_obj_delete(o);
        draw();
        draw();
    }
    lv_display_set_rotation(D, LV_DISPLAY_ROTATION_0);

    /* four at a time; one more: nothing at all can be seen, rather than one place by mistake */
    lv_obj_t *b[5];
    for (int i = 0; i < 5; i++) {
        b[i] = box(i * 100, 0, 10, 10);
        gfx_private_area(b[i]);
        shot(false);
        CHECK(i < 4 ? count() == (i + 1) * 100 : px[0] == 0 && px[W * H - 1] == 0);
    }
    return DONE();
}
