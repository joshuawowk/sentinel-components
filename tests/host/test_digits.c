/* sapp_gfx/font_digits_48.c shows the digits and the space exactly as LVGL's whole 48 px font, each beside each. */
#include <stdlib.h>
#include <string.h>
#include "lvgl.h"
#include "t.h"
extern const lv_font_t gfx_font_digits_48, lv_font_montserrat_48;

int main(void)
{
    lv_init();
    const lv_font_t *a = &lv_font_montserrat_48, *b = &gfx_font_digits_48;
    CHECK(a->line_height == b->line_height && a->base_line == b->base_line);
    static const char C[] = " 0123456789";
    for (const char *c = C; *c; c++) {
        for (const char *n = C; *n; n++) {
            lv_font_glyph_dsc_t x, y;
            CHECK(lv_font_get_glyph_dsc(a, &x, (uint32_t)*c, (uint32_t)*n) && lv_font_get_glyph_dsc(b, &y, (uint32_t)*c, (uint32_t)*n));
            CHECK(x.adv_w == y.adv_w && x.box_w == y.box_w && x.box_h == y.box_h && x.ofs_x == y.ofs_x && x.ofs_y == y.ofs_y);
            if (n == C && x.box_w) {
                const lv_font_fmt_txt_dsc_t *p = a->dsc, *q = b->dsc;
                CHECK(!memcmp(p->glyph_bitmap + p->glyph_dsc[x.gid.index].bitmap_index, q->glyph_bitmap + q->glyph_dsc[y.gid.index].bitmap_index,
                              (size_t)(x.box_w * x.box_h + 1) / 2));
            }
        }
    }
    return DONE();
}
