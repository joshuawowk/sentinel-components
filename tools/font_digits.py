#!/usr/bin/env python3
# sapp_gfx/font_digits_48.c: the digits and the space out of LVGL's lv_font_montserrat_48.c, pixel for pixel, with the kerning.
#   python3 tools/font_digits.py <LVGL>/src/font/lv_font_montserrat_48.c > sapp_gfx/font_digits_48.c
import re,sys
s=open(sys.argv[1]).read()
want=' 0123456789'
def arr(name,cast=int):
    b=re.search(name+r'\[\]\s*=\s*\{(.*?)\n\};',s,re.S).group(1); return re.sub(r'/\*.*?\*/','',b,flags=re.S)
bm=[int(x,0) for x in re.findall(r'0x[0-9a-f]+',arr('glyph_bitmap'))]
gl=[tuple(int(v) for v in re.findall(r'=\s*(-?\d+)',g)) for g in re.findall(r'\{(.*?)\}',arr('glyph_dsc'))]
L=[int(x) for x in re.findall(r'-?\d+',arr('kern_left_class_mapping'))]; R=[int(x) for x in re.findall(r'-?\d+',arr('kern_right_class_mapping'))]
K=[int(x) for x in re.findall(r'-?\d+',arr('kern_class_values'))]; rc=int(re.search(r'right_class_cnt\s*=\s*(\d+)',s).group(1)); scale=int(re.search(r'kern_scale = (\d+)',s).group(1))
start=int(re.search(r'range_start = (\d+)',s).group(1)); assert start==32
out=[];dsc=[];pos=0;ids=[]
for c in want:
    g=ord(c)-32+1; ids.append(g); bi,aw,w,h,ox,oy=gl[g]; n=(w*h*4+7)//8; b=bm[bi:bi+n]; assert len(b)==n
    dsc.append((pos,aw,w,h,ox,oy,c)); out.append((c,b)); pos+=n
def k(a,b): return K[(L[a]-1)*rc+R[b]-1] if L[a] and R[b] else 0
pairs=[(i+1,j+1,k(a,b)) for i,a in enumerate(ids) for j,b in enumerate(ids) if k(a,b)]
p=print
p('''/*
 * The digits and the space of Montserrat Medium, 48 px, 4 bits a pixel: for a large one-time code or clock (GFX_F_CODE, gfx_theme.h)
 * without the 97 KB of the whole font. Taken pixel for pixel, with the kerning, from lv_font_montserrat_48.c of LVGL 9.4
 * by tools/font_digits.py. Montserrat: SIL Open Font License 1.1, The Montserrat Project Authors.
 * Anything but 0-9 and the space shows LVGL's placeholder box.
 */
#include "lvgl.h"

static LV_ATTRIBUTE_LARGE_CONST const uint8_t bitmap[] = {''')
for c,b in out:
    p(f'    /* "{c}" */')
    for i in range(0,len(b),20): p('    '+', '.join(f'0x{x:02x}' for x in b[i:i+20])+',')
p('};\n\nstatic const lv_font_fmt_txt_glyph_dsc_t glyphs[] = {\n    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},')
for d in dsc: p('    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, .ofs_x = %d, .ofs_y = %d},    /* "%s" */'%d)
p('''};

static const lv_font_fmt_txt_cmap_t cmaps[] = {
    {.range_start = ' ', .range_length = 1, .glyph_id_start = 1, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},
    {.range_start = '0', .range_length = 10, .glyph_id_start = 2, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},
};
''')
if pairs:
    p('static const uint8_t kern_ids[] = {'); 
    for i in range(0,len(pairs),10): p('    '+' '.join(f'{a}, {b},' for a,b,_ in pairs[i:i+10]))
    p('};\nstatic const int8_t kern_values[] = {')
    for i in range(0,len(pairs),16): p('    '+' '.join(f'{v},' for _,_,v in pairs[i:i+16]))
    p('};\nstatic const lv_font_fmt_txt_kern_pair_t kern = {.glyph_ids = kern_ids, .values = kern_values, .pair_cnt = %d, .glyph_ids_size = 0};\n'%len(pairs))
p('''static const lv_font_fmt_txt_dsc_t dsc = {
    .glyph_bitmap = bitmap, .glyph_dsc = glyphs, .cmaps = cmaps,%s .cmap_num = 2, .bpp = 4,
    .kern_scale = %d, .kern_classes = 0, .bitmap_format = LV_FONT_FMT_TXT_PLAIN,
};

const lv_font_t gfx_font_digits_48 = {
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = %s, .base_line = %s, .subpx = LV_FONT_SUBPX_NONE, .underline_position = -4, .underline_thickness = 2, .dsc = &dsc,
};'''%(' .kern_dsc = &kern,' if pairs else '',scale,re.search(r'line_height = (\d+)',s).group(1),re.search(r'base_line = (\d+)',s).group(1)))
sys.stderr.write(f'{pos} bytes of pixels, {len(pairs)} kerning pairs\n')
