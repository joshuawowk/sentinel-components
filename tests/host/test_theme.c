/*
 * sapp_gfx's Sentinel theme (theme.c) on LVGL 9.4.0 built for the PC.
 *
 * Applies the theme to a 1280x720 display and renders a gallery of every styled widget in
 * every state into memory. The pages are written as PNG files (gallery.png, all pages one under
 * the other, gallery-N.png and gallery-frame.png, the last page) in the working directory and, when
 * THEME_GALLERY_DIR is set, there too. The checks:
 *   - the contrast pairs of the token table (WCAG 2.x: text pairs 4.5, edges 3.0);
 *   - no shadow on a button in any state, and the colour LVGL really draws (recolor included);
 *   - a CHECKED button is amber with ACCENT_FG text, a focused text area has an amber border;
 *   - pixels of the rendered gallery: button states, the keyboard focus ring (as kbd.c styles it)
 *     around buttons in a dialog and in the header, not clipped;
 *   - the keyboard ring survives gfx_style_button/gfx_style_card on a live control (and does not without
 *     them: the same restyle done with lv_obj_remove_style_all loses it);
 *   - the header's status slot: child order, hidden and unchanged until asked for, long text ends in
 *     "...", the actions stay where they were, the title is capped; gfx_focus_room() twice adds one callback;
 *   - button matrix items are at least GFX_CHIP_H high, the keyboard keeps its own sizing;
 *   - gfx_app_color() gives the launcher's colour for a name (its ui_color_for, re-derived below);
 *   - list rows (v0.30.0): gfx_list_row() and the compact gfx_row_button() at the launcher's sizes (84, 64,
 *     10 apart), fills on the screen and on a card, the chosen row, the icon tile and the "new" tile, the row
 *     action (its own click and press), gfx_row_marker(), gfx_list_row_set(), the ring around a row in a
 *     gfx_list(), gfx_initials() (the gallery page before the last, gallery-9 of 9 is the frame);
 *   - the web pages: SN_WEB_CSS (sapp_core/include/sn_web_style.h), sapp_remote/page/app.css and the
 *     style of sapp_mirror/page.html hold the same --name:#hex tokens as the GFX_C_* macros and no
 *     other colour, carry SN_WEB_CSS unchanged, and SN_WEB_CSS is under 4 KB;
 *   - the screen frame: gfx_topbar() is 72 high with its 56 px buttons 16 px from the top, title and status
 *     centred on them; gfx_body() is (24, 88) to (1256, 704) on 1280x720 and follows a rotated (720x1280)
 *     screen and a container; two columns end on y = 704 (the last gallery page, gallery-frame.png);
 *   - gfx_chip_row(): the chips fill the row to both edges, widths within a pixel (exactly equal when the
 *     width divides), 18 px of padding at each side of every button kind; gfx_status_line() and
 *     gfx_status_set(): one line, right-aligned, the colour of each kind, contrast on BG and CARD;
 *   - gfx_theme_apply() twice leaks nothing (LeakSanitizer) and the screens and layers are right;
 *   - gfx_return_button() (return_btn.c, with gfx_kbd_mark_escape and sapp_return_to_launcher stubbed below):
 *     its label is child 0 with the house icon and "Return to Sentinel", the icon is in the font, it has the
 *     styles of a GFX_BTN_NORMAL button and is 56 high, it is marked for Esc, and its callback is the default
 *     one (which returns to the launcher) or the app's own with its user data. The gallery's headers use it.
 */
#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include "t.h"
#include "lvgl_private.h"       /* a matrix's item areas, an event descriptor's filter */
#include "gfx.h"
#include "gfx_theme.h"
#include "sapp.h"
#include "sn_web_style.h"

#define W 1280
#define H 720
#define NPAGES 10

/* ------------------------------------------------------------------ the display */

static lv_display_t *s_disp;
static uint8_t s_fb[W * H * 4] __attribute__((aligned(64)));
static uint8_t *s_img;      /* NPAGES pages, RGB, one under the other */
static int s_npage;

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    (void)a;
    (void)px;
    lv_display_flush_ready(d);
}

static void pump(void)
{
    /* The default theme's transitions (80 ms) and the press animations run on LVGL's timers. */
    for (int i = 0; i < 6; i++) {
        lv_tick_inc(200);
        lv_timer_handler();
    }
    lv_obj_update_layout(lv_screen_active());
    lv_obj_update_layout(lv_layer_top());
    lv_refr_now(s_disp);
}

static uint32_t px_at(int x, int y)
{
    const uint8_t *p = &s_fb[((size_t)y * W + (size_t)x) * 4];
    return ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static uint32_t c_of(lv_color_t c)
{
    return ((uint32_t)c.red << 16) | ((uint32_t)c.green << 8) | c.blue;
}

/* ------------------------------------------------------------------ what return_btn.c calls outside theme.c */

static lv_obj_t *s_escape;      /* the control last marked for Esc */
static jmp_buf s_left;          /* where sapp_return_to_launcher() comes back to */
static bool s_armed;            /* s_left is set */
static int s_returns;

void gfx_kbd_mark_escape(lv_obj_t *obj)
{
    s_escape = obj;
}

/* return_btn.c's weaker mark (gfx_kbd.h): the same for these checks. */
void gfx_kbd_mark_return(lv_obj_t *obj)
{
    s_escape = obj;
}

/* The real one restarts the Tab5 and never returns. This one jumps back to the check that armed it and
 * called the button's callback itself, never through LVGL's event dispatch, which would be left half done.
 * Called anywhere else, the test stops there. */
void sapp_return_to_launcher(void)
{
    s_returns++;
    if (s_armed) {
        s_armed = false;
        longjmp(s_left, 1);
    }
    printf("FAIL sapp_return_to_launcher() called where no check expects it\n");
    fflush(stdout);
    abort();
}

/* ------------------------------------------------------------------ PNG (stored deflate blocks) */

static uint32_t crc_table[256];

static void crc_init(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) {
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        crc_table[n] = c;
    }
}

static uint32_t crc_upd(uint32_t crc, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        crc = crc_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void chunk(FILE *f, const char *type, const uint8_t *data, size_t n)
{
    uint8_t h[8];
    put32(h, (uint32_t)n);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    uint32_t crc = crc_upd(0xFFFFFFFFu, (const uint8_t *)type, 4);
    if (n) {
        fwrite(data, 1, n, f);
        crc = crc_upd(crc, data, n);
    }
    uint8_t t[4];
    put32(t, ~crc);
    fwrite(t, 1, 4, f);
}

/* An RGB image as a PNG with no compression. */
static int write_png(const char *path, const uint8_t *rgb, int w, int h)
{
    size_t row = 1 + (size_t)w * 3, raw_n = row * (size_t)h;
    uint8_t *raw = malloc(raw_n);
    if (!raw) {
        return -1;
    }
    for (int y = 0; y < h; y++) {
        raw[row * (size_t)y] = 0;
        memcpy(raw + row * (size_t)y + 1, rgb + (size_t)y * (size_t)w * 3, (size_t)w * 3);
    }
    size_t nblk = (raw_n + 65534) / 65535;
    size_t z_n = 2 + raw_n + 5 * nblk + 4;
    uint8_t *z = malloc(z_n), *q = z;
    if (!z) {
        free(raw);
        return -1;
    }
    *q++ = 0x78;
    *q++ = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw_n;) {
        size_t n = raw_n - off > 65535 ? 65535 : raw_n - off;
        *q++ = off + n == raw_n;
        *q++ = (uint8_t)n;
        *q++ = (uint8_t)(n >> 8);
        *q++ = (uint8_t)~n;
        *q++ = (uint8_t)(~n >> 8);
        memcpy(q, raw + off, n);
        for (size_t i = 0; i < n; i++) {
            a = (a + raw[off + i]) % 65521;
            b = (b + a) % 65521;
        }
        q += n;
        off += n;
    }
    put32(q, (b << 16) | a);
    q += 4;
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(raw);
        free(z);
        return -1;
    }
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13] = {0};
    put32(ihdr, (uint32_t)w);
    put32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;
    ihdr[9] = 2;                /* 8 bit RGB */
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, (size_t)(q - z));
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
    return 0;
}

/* The page just rendered goes under the earlier ones. */
static void save_page(void)
{
    uint8_t *dst = s_img + (size_t)s_npage * W * H * 3;
    for (int i = 0; i < W * H; i++) {
        dst[i * 3] = s_fb[i * 4 + 2];
        dst[i * 3 + 1] = s_fb[i * 4 + 1];
        dst[i * 3 + 2] = s_fb[i * 4];
    }
    s_npage++;
}

static void write_gallery(const char *dir)
{
    char path[512];
    snprintf(path, sizeof(path), "%s%sgallery.png", dir, dir[0] ? "/" : "");
    CHECK(write_png(path, s_img, W, H * s_npage) == 0);
    for (int i = 0; i < s_npage; i++) {
        snprintf(path, sizeof(path), "%s%sgallery-%d.png", dir, dir[0] ? "/" : "", i + 1);
        CHECK(write_png(path, s_img + (size_t)i * W * H * 3, W, H) == 0);
    }
    /* the last page is the full screen frame */
    snprintf(path, sizeof(path), "%s%sgallery-frame.png", dir, dir[0] ? "/" : "");
    CHECK(write_png(path, s_img + (size_t)(s_npage - 1) * W * H * 3, W, H) == 0);
}

/* ------------------------------------------------------------------ contrast (WCAG 2.x) */

static double lin(double v)
{
    v /= 255.0;
    return v <= 0.03928 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

static double lum(uint32_t c)
{
    return 0.2126 * lin((c >> 16) & 255) + 0.7152 * lin((c >> 8) & 255) + 0.0722 * lin(c & 255);
}

static double contrast(uint32_t a, uint32_t b)
{
    double x = lum(a), y = lum(b);
    if (x < y) {
        double t = x;
        x = y;
        y = t;
    }
    return (x + 0.05) / (y + 0.05);
}

static void check_contrast(void)
{
    static const struct { uint32_t fg, bg; double min; const char *what; } pairs[] = {
        /* text */
        {GFX_C_TEXT, GFX_C_BG, 4.5, "TEXT on BG"},
        {GFX_C_TEXT, GFX_C_RAIL, 4.5, "TEXT on RAIL"},
        {GFX_C_TEXT, GFX_C_CARD, 4.5, "TEXT on CARD"},
        {GFX_C_TEXT, GFX_C_CARD_HI, 4.5, "TEXT on CARD_HI"},
        {GFX_C_TEXT, GFX_C_LINE, 4.5, "TEXT on LINE (pressed button)"},
        {GFX_C_MUTED, GFX_C_BG, 4.5, "MUTED on BG"},
        {GFX_C_MUTED, GFX_C_CARD, 4.5, "MUTED on CARD"},
        {GFX_C_MUTED, GFX_C_CARD_HI, 4.5, "MUTED on CARD_HI"},
        {GFX_C_ACCENT_FG, GFX_C_ACCENT, 4.5, "ACCENT_FG on ACCENT"},
        {GFX_C_ACCENT_FG, GFX_C_ACCENT_PR, 4.5, "ACCENT_FG on ACCENT_PR"},
        {GFX_C_ACCENT_FG, GFX_C_BAD, 4.5, "ACCENT_FG on BAD"},
        {GFX_C_ACCENT_FG, 0xE24A50, 4.5, "ACCENT_FG on the pressed danger button"},
        {GFX_C_ACCENT, GFX_C_CARD, 4.5, "ACCENT on CARD"},
        {GFX_C_OK, GFX_C_CARD, 4.5, "OK on CARD"},
        {GFX_C_BAD, GFX_C_CARD, 4.5, "BAD on CARD"},
        {GFX_C_BAD, GFX_C_BG, 4.5, "BAD on BG"},
        {GFX_C_WARN, GFX_C_CARD, 4.5, "WARN on CARD"},
        {GFX_C_INFO, GFX_C_CARD, 4.5, "INFO on CARD"},
        /* the edges that identify a control */
        {GFX_C_EDGE, GFX_C_BG, 3.0, "EDGE on BG"},
        {GFX_C_EDGE, GFX_C_CARD, 3.0, "EDGE on CARD"},
        {GFX_C_EDGE, GFX_C_CARD_HI, 3.0, "EDGE on CARD_HI"},
        /* the focus ring is drawn on the background around a control */
        {GFX_C_TEXT, GFX_C_BG, 3.0, "focus ring on BG"},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
        double c = contrast(pairs[i].fg, pairs[i].bg);
        if (c < pairs[i].min) {
            printf("contrast %s: %.2f < %.1f\n", pairs[i].what, c, pairs[i].min);
        }
        CHECK(c >= pairs[i].min);
    }
    /* What the token comments promise. */
    CHECK(contrast(GFX_C_BAD, GFX_C_CARD_HI) < 4.5);        /* why red text is not for CARD_HI */
    CHECK(contrast(GFX_C_LINE, GFX_C_BG) < 3.0);            /* why an off icon is MUTED */
    CHECK(contrast(0xFFFFFF, GFX_C_BAD) < 4.5);             /* why danger buttons have no white text */
}

/* ------------------------------------------------------------------ gallery building blocks */

typedef struct { const char *name; lv_state_t st; } state_t;
static const state_t STATES[] = {
    {"normal", 0},
    {"pressed", LV_STATE_PRESSED},
    {"checked", LV_STATE_CHECKED},
    {"checked + pressed", LV_STATE_CHECKED | LV_STATE_PRESSED},
    {"disabled", LV_STATE_DISABLED},
    {"focused", LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY},
};
#define NSTATES ((int)(sizeof(STATES) / sizeof(STATES[0])))
#define ST_FOCUSED (NSTATES - 1)

static lv_style_t s_ring;       /* kbd.c's s_focus_style: outline 3 px TEXT, 2 px outside the control */

static void ring_init(void)
{
    lv_style_init(&s_ring);
    lv_style_set_outline_width(&s_ring, 3);
    lv_style_set_outline_pad(&s_ring, 2);
    lv_style_set_outline_color(&s_ring, lv_color_hex(GFX_C_TEXT));
    lv_style_set_outline_opa(&s_ring, LV_OPA_COVER);
}

static void set_state(lv_obj_t *o, lv_state_t st)
{
    lv_obj_remove_state(o, LV_STATE_ANY);
    if (st) {
        lv_obj_add_state(o, st);
    }
    if (st & LV_STATE_FOCUSED) {
        lv_obj_add_style(o, &s_ring, LV_STATE_FOCUSED);
    }
}

static lv_obj_t *clear(lv_obj_t *o)
{
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

/* A transparent column cell with a caption, in a wrapping row. */
static lv_obj_t *cell(lv_obj_t *parent, const char *caption)
{
    lv_obj_t *c = clear(lv_obj_create(parent));
    lv_obj_set_size(c, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(c, 8, 0);
    lv_obj_set_style_pad_row(c, 6, 0);
    gfx_label(c, caption, GFX_F_SM, GFX_C_MUTED);
    return c;
}

static lv_obj_t *row(lv_obj_t *parent)
{
    lv_obj_t *r = clear(lv_obj_create(parent));
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(r, 4, 0);
    return r;
}

/* A fresh page: the screen emptied, a title, a wrapping column to build in. */
static lv_obj_t *page(const char *title)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_t *root = clear(lv_obj_create(scr));
    lv_obj_set_size(root, W, H);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, 0);
    gfx_label(root, title, GFX_F_LG, GFX_C_TEXT);
    return root;
}

static void page_done(void)
{
    pump();
    save_page();
}

/* The colour a button really has now: the style's colour with the recolor LVGL applies. */
static uint32_t bg_now(lv_obj_t *o)
{
    return c_of(lv_obj_get_style_bg_color_filtered(o, LV_PART_MAIN));
}

static uint32_t text_now(lv_obj_t *o)
{
    return c_of(lv_obj_get_style_text_color_filtered(o, LV_PART_MAIN));
}

/* Shadow, border and recolor of a widget's main part in a state. */
static void check_flat(lv_obj_t *o, int state)
{
    CHECK(lv_obj_get_style_shadow_width(o, LV_PART_MAIN) == 0);
    CHECK(lv_obj_get_style_recolor_opa(o, LV_PART_MAIN) == 0);
    (void)state;
}

/* ------------------------------------------------------------------ pages */

static lv_obj_t *s_btn[6][NSTATES];     /* rows: lv_button, then the five gfx_button kinds */
static lv_obj_t *s_btn_lab[6][NSTATES];

static void page_buttons(void)
{
    lv_obj_t *root = page("Buttons: lv_button (theme), then NORMAL, PRIMARY, DANGER, GHOST, CHIP");
    static const char *kinds[] = {"lv_button", "NORMAL", "PRIMARY", "DANGER", "GHOST", "CHIP"};
    for (int k = 0; k < 6; k++) {
        lv_obj_t *r = row(root);
        for (int s = 0; s < NSTATES; s++) {
            char cap[64];
            snprintf(cap, sizeof(cap), "%s, %s", kinds[k], STATES[s].name);
            lv_obj_t *c = cell(r, cap);
            lv_obj_t *b;
            if (k == 0) {
                b = lv_button_create(c);
                lv_obj_t *l = lv_label_create(b);
                lv_label_set_text(l, "Button");
                lv_obj_center(l);
            } else {
                b = gfx_button(c, "Button", (gfx_btn_kind_t)(k - 1), NULL, NULL);
            }
            set_state(b, STATES[s].st);
            s_btn[k][s] = b;
            s_btn_lab[k][s] = lv_obj_get_child(b, 0);
        }
    }
    /* A plain container, a card and a label for the rest of the page. */
    lv_obj_t *r = row(root);
    lv_obj_t *plain = lv_obj_create(r);
    lv_obj_set_size(plain, 300, 80);
    gfx_label(plain, "lv_obj container", GFX_F_MD, GFX_C_TEXT);
    lv_obj_t *card = gfx_card(r);
    lv_obj_set_size(card, 300, 80);
    gfx_label(card, "gfx_card", GFX_F_MD, GFX_C_TEXT);
    pump();

    /* Assertions on the live objects, before the page is saved. */
    static const uint32_t want_bg[6][NSTATES] = {
        /* normal, pressed, checked, checked+pressed, disabled, focused */
        {GFX_C_CARD_HI, GFX_C_LINE, GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_CARD_HI, GFX_C_CARD_HI},
        {GFX_C_CARD_HI, GFX_C_LINE, GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_CARD_HI, GFX_C_CARD_HI},
        {GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_CARD_HI, GFX_C_ACCENT},
        {GFX_C_BAD, 0xE24A50, GFX_C_BAD, 0xE24A50, GFX_C_CARD_HI, GFX_C_BAD},
        {0, GFX_C_CARD_HI, GFX_C_ACCENT, GFX_C_ACCENT_PR, 0, 0},      /* 0: transparent, checked below */
        {GFX_C_CARD_HI, GFX_C_LINE, GFX_C_ACCENT, GFX_C_ACCENT_PR, 0, GFX_C_CARD_HI},      /* disabled: an outline */
    };
    for (int k = 0; k < 6; k++) {
        for (int s = 0; s < NSTATES; s++) {
            lv_obj_t *b = s_btn[k][s];
            check_flat(b, s);
            CHECK(lv_obj_get_style_shadow_opa(b, LV_PART_MAIN) == 0 || lv_obj_get_style_shadow_width(b, 0) == 0);
            CHECK(lv_obj_get_style_border_width(b, LV_PART_MAIN) == (k == 5 && s == 4 ? 1 : 0));
            if (want_bg[k][s]) {
                uint32_t got = bg_now(b);
                if (got != want_bg[k][s]) {
                    printf("button kind %d state %s: bg %06X, want %06X\n", k, STATES[s].name, (unsigned)got,
                           (unsigned)want_bg[k][s]);
                }
                CHECK(got == want_bg[k][s]);
                CHECK(lv_obj_get_style_bg_opa(b, LV_PART_MAIN) == LV_OPA_COVER);
            } else {
                CHECK(lv_obj_get_style_bg_opa(b, LV_PART_MAIN) == LV_OPA_TRANSP);
            }
        }
        /* A CHECKED button: amber, ACCENT_FG text (the label has no colour of its own). */
        if (k != 2 && k != 3) {
            CHECK(bg_now(s_btn[k][2]) == GFX_C_ACCENT);
            CHECK(text_now(s_btn_lab[k][2]) == GFX_C_ACCENT_FG);
        }
    }
    CHECK(text_now(s_btn_lab[1][0]) == GFX_C_TEXT);
    CHECK(text_now(s_btn_lab[1][4]) == GFX_C_MUTED);
    CHECK(text_now(s_btn_lab[0][4]) == GFX_C_MUTED);
    CHECK(text_now(s_btn_lab[2][0]) == GFX_C_ACCENT_FG);
    CHECK(text_now(s_btn_lab[3][0]) == GFX_C_ACCENT_FG);
    CHECK(text_now(s_btn_lab[4][0]) == GFX_C_TEXT);
    CHECK(text_now(s_btn_lab[5][2]) == GFX_C_ACCENT_FG);
    CHECK(lv_obj_get_style_text_font(s_btn_lab[5][0], LV_PART_MAIN) == GFX_F_SM);
    CHECK(lv_obj_get_style_text_font(s_btn_lab[1][0], LV_PART_MAIN) == GFX_F_MD);
    CHECK(lv_obj_get_height(s_btn[1][0]) >= GFX_BTN_H);
    CHECK(lv_obj_get_height(s_btn[5][0]) >= GFX_CHIP_H && lv_obj_get_height(s_btn[5][0]) < GFX_BTN_H);
    CHECK(lv_obj_get_style_radius(s_btn[1][0], LV_PART_MAIN) == GFX_RADIUS);
    CHECK(lv_obj_get_style_radius(s_btn[5][0], LV_PART_MAIN) == GFX_RADIUS_CHIP);
    /* The theme's own buttons keep LVGL's padding: no min height of ours. */
    CHECK(lv_obj_get_style_min_height(s_btn[0][0], LV_PART_MAIN) == 0);
    CHECK(lv_obj_get_style_radius(s_btn[0][0], LV_PART_MAIN) == GFX_RADIUS);
    /* Containers and cards. */
    CHECK(c_of(lv_obj_get_style_bg_color(plain, LV_PART_MAIN)) == GFX_C_CARD);
    CHECK(lv_obj_get_style_radius(plain, LV_PART_MAIN) == GFX_RADIUS_CARD);
    CHECK(lv_obj_get_style_shadow_width(plain, LV_PART_MAIN) == 0);
    CHECK(c_of(lv_obj_get_style_border_color(plain, LV_PART_MAIN)) == GFX_C_LINE);
    CHECK(lv_obj_get_style_border_width(plain, LV_PART_MAIN) == 1);
    CHECK(lv_obj_get_style_pad_left(card, LV_PART_MAIN) == GFX_PAD);

    /* Pixels: a spot inside the button, left of its label. */
    static const uint32_t pix[6][NSTATES] = {
        {GFX_C_CARD_HI, GFX_C_LINE, GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_CARD_HI, GFX_C_CARD_HI},
        {GFX_C_CARD_HI, GFX_C_LINE, GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_CARD_HI, GFX_C_CARD_HI},
        {GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_CARD_HI, GFX_C_ACCENT},
        {GFX_C_BAD, 0xE24A50, GFX_C_BAD, 0xE24A50, GFX_C_CARD_HI, GFX_C_BAD},
        {0, 0, 0, 0, 0, 0},
        {GFX_C_CARD_HI, GFX_C_LINE, GFX_C_ACCENT, GFX_C_ACCENT_PR, GFX_C_BG, GFX_C_CARD_HI},
    };
    for (int k = 0; k < 6; k++) {
        for (int s = 0; s < NSTATES; s++) {
            if (!pix[k][s]) {
                continue;
            }
            lv_area_t a;
            lv_obj_get_coords(s_btn[k][s], &a);
            uint32_t got = px_at(a.x1 + 14, (a.y1 + a.y2) / 2);
            if (got != pix[k][s]) {
                printf("pixel kind %d state %s: %06X, want %06X\n", k, STATES[s].name, (unsigned)got,
                       (unsigned)pix[k][s]);
            }
            CHECK(got == pix[k][s]);
        }
    }
    /* The focus ring: 2..4 px outside the button, TEXT, on every side of a PRIMARY and a normal button. */
    for (int k = 1; k <= 2; k++) {
        lv_area_t a;
        lv_obj_get_coords(s_btn[k][ST_FOCUSED], &a);
        int mx = (a.x1 + a.x2) / 2, my = (a.y1 + a.y2) / 2;
        CHECK(px_at(a.x1 - 3, my) == GFX_C_TEXT);
        CHECK(px_at(a.x2 + 3, my) == GFX_C_TEXT);
        CHECK(px_at(mx, a.y1 - 3) == GFX_C_TEXT);
        CHECK(px_at(mx, a.y2 + 3) == GFX_C_TEXT);
        CHECK(px_at(a.x1 - 6, my) != GFX_C_TEXT);       /* and it stops there */
    }
    save_page();
}

static lv_obj_t *s_ta[4];
static lv_obj_t *s_dd_open;

static void page_inputs(void)
{
    lv_obj_t *root = page("Text areas, dropdowns, checkboxes, switches");
    lv_obj_t *r = row(root);
    static const char *ta_cap[] = {"textarea", "textarea focused", "textarea disabled", "placeholder"};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *c = cell(r, ta_cap[i]);
        lv_obj_t *ta = lv_textarea_create(c);
        lv_obj_set_size(ta, 250, 64);
        lv_textarea_set_one_line(ta, true);
        if (i == 3) {
            lv_textarea_set_placeholder_text(ta, "Network name");
        } else {
            lv_textarea_set_text(ta, "Hello");
        }
        if (i == 1) {
            set_state(ta, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
        } else if (i == 2) {
            set_state(ta, LV_STATE_DISABLED);
        }
        s_ta[i] = ta;
    }
    r = row(root);
    static const char *dd_cap[] = {"dropdown", "pressed", "disabled", "focused", "open"};
    for (int i = 0; i < 5; i++) {
        lv_obj_t *c = cell(r, dd_cap[i]);
        lv_obj_t *dd = lv_dropdown_create(c);
        lv_dropdown_set_options(dd, "Alpha\nBeta\nGamma");
        lv_obj_set_width(dd, 200);
        lv_dropdown_set_selected(dd, 1);
        if (i == 1) {
            set_state(dd, LV_STATE_PRESSED);
        } else if (i == 2) {
            set_state(dd, LV_STATE_DISABLED);
        } else if (i == 3) {
            set_state(dd, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
        } else if (i == 4) {
            lv_dropdown_open(dd);
            s_dd_open = dd;
        }
    }
    r = row(root);
    static const char *cb_cap[] = {"checkbox off", "on", "pressed", "on + pressed", "disabled", "on + disabled",
                                   "focused"};
    static const lv_state_t cb_st[] = {0, LV_STATE_CHECKED, LV_STATE_PRESSED, LV_STATE_CHECKED | LV_STATE_PRESSED,
                                       LV_STATE_DISABLED, LV_STATE_CHECKED | LV_STATE_DISABLED,
                                       LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY};
    lv_obj_t *cbs[7];
    for (int i = 0; i < 7; i++) {
        lv_obj_t *c = cell(r, cb_cap[i]);
        cbs[i] = lv_checkbox_create(c);
        lv_checkbox_set_text(cbs[i], "Option");
        set_state(cbs[i], cb_st[i]);
    }
    r = row(root);
    static const char *sw_cap[] = {"switch off", "on", "off disabled", "on disabled", "focused", "on + pressed"};
    static const lv_state_t sw_st[] = {0, LV_STATE_CHECKED, LV_STATE_DISABLED, LV_STATE_CHECKED | LV_STATE_DISABLED,
                                       LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY, LV_STATE_CHECKED | LV_STATE_PRESSED};
    lv_obj_t *sws[6];
    for (int i = 0; i < 6; i++) {
        lv_obj_t *c = cell(r, sw_cap[i]);
        sws[i] = lv_switch_create(c);
        set_state(sws[i], sw_st[i]);
    }
    /* A multi-line text area and a dropdown list closed, for the look of the text. */
    pump();

    /* text areas */
    CHECK(c_of(lv_obj_get_style_bg_color(s_ta[0], LV_PART_MAIN)) == GFX_C_CARD);
    CHECK(c_of(lv_obj_get_style_border_color(s_ta[0], LV_PART_MAIN)) == GFX_C_EDGE);
    CHECK(lv_obj_get_style_border_width(s_ta[0], LV_PART_MAIN) == 2);
    CHECK(c_of(lv_obj_get_style_text_color(s_ta[0], LV_PART_MAIN)) == GFX_C_TEXT);
    CHECK(c_of(lv_obj_get_style_border_color(s_ta[1], LV_PART_MAIN)) == GFX_C_ACCENT);
    CHECK(c_of(lv_obj_get_style_text_color_filtered(s_ta[2], LV_PART_MAIN)) == GFX_C_MUTED);
    CHECK(c_of(lv_obj_get_style_text_color(s_ta[3], LV_PART_TEXTAREA_PLACEHOLDER)) == GFX_C_MUTED);
    CHECK(lv_obj_get_style_radius(s_ta[0], LV_PART_MAIN) == GFX_RADIUS);
    CHECK(lv_obj_get_style_shadow_width(s_ta[0], LV_PART_MAIN) == 0);
    {
        /* the cursor of a focused field is amber */
        CHECK(c_of(lv_obj_get_style_border_color(s_ta[1], LV_PART_CURSOR)) == GFX_C_ACCENT);
        lv_area_t a;
        lv_obj_get_coords(s_ta[1], &a);
        CHECK(px_at(a.x1 + 1, (a.y1 + a.y2) / 2) == GFX_C_ACCENT);      /* the border */
        CHECK(px_at((a.x1 + a.x2) / 2, a.y1 - 3) == GFX_C_TEXT);        /* the ring outside */
        lv_obj_get_coords(s_ta[0], &a);
        CHECK(px_at(a.x1 + 1, (a.y1 + a.y2) / 2) == GFX_C_EDGE);
    }
    /* dropdown */
    CHECK(c_of(lv_obj_get_style_border_color(lv_obj_get_child(lv_obj_get_child(lv_obj_get_child(root, 2), 0), 1),
                                              LV_PART_MAIN)) == GFX_C_EDGE);
    lv_obj_t *list = lv_dropdown_get_list(s_dd_open);
    CHECK(list != NULL);
    if (list) {
        CHECK(c_of(lv_obj_get_style_bg_color(list, LV_PART_MAIN)) == GFX_C_CARD_HI);
        CHECK(c_of(lv_obj_get_style_border_color(list, LV_PART_MAIN)) == GFX_C_LINE);
        CHECK(c_of(lv_obj_get_style_bg_color(list, LV_PART_SELECTED | LV_STATE_CHECKED)) == GFX_C_ACCENT);
        CHECK(c_of(lv_obj_get_style_text_color(list, LV_PART_SELECTED | LV_STATE_CHECKED)) == GFX_C_ACCENT_FG);
        CHECK(c_of(lv_obj_get_style_bg_color(list, LV_PART_SELECTED | LV_STATE_PRESSED)) == GFX_C_LINE);
    }
    /* checkbox: the box is the indicator */
    CHECK(c_of(lv_obj_get_style_border_color(cbs[0], LV_PART_INDICATOR)) == GFX_C_EDGE);
    CHECK(lv_obj_get_style_border_width(cbs[0], LV_PART_INDICATOR) == 2);
    CHECK(c_of(lv_obj_get_style_bg_color(cbs[0], LV_PART_INDICATOR)) == GFX_C_CARD);
    CHECK(c_of(lv_obj_get_style_bg_color(cbs[1], LV_PART_INDICATOR)) == GFX_C_ACCENT);
    CHECK(c_of(lv_obj_get_style_text_color(cbs[1], LV_PART_INDICATOR)) == GFX_C_ACCENT_FG);
    CHECK(lv_obj_get_style_recolor_opa(cbs[2], LV_PART_INDICATOR) == 0);
    CHECK(c_of(lv_obj_get_style_text_color(cbs[0], LV_PART_MAIN)) == GFX_C_TEXT);
    /* switch */
    CHECK(c_of(lv_obj_get_style_bg_color(sws[0], LV_PART_MAIN)) == GFX_C_LINE);
    CHECK(c_of(lv_obj_get_style_border_color(sws[0], LV_PART_MAIN)) == GFX_C_EDGE);
    CHECK(c_of(lv_obj_get_style_bg_color(sws[1], LV_PART_MAIN)) == GFX_C_ACCENT);
    CHECK(lv_obj_get_style_border_width(sws[1], LV_PART_MAIN) == 0);
    CHECK(c_of(lv_obj_get_style_bg_color(sws[1], LV_PART_INDICATOR)) == GFX_C_ACCENT);
    CHECK(c_of(lv_obj_get_style_bg_color(sws[0], LV_PART_KNOB)) == GFX_C_TEXT);
    CHECK(lv_obj_get_style_recolor_opa(sws[2], LV_PART_MAIN) == 0);
    save_page();
}

static void page_bars(void)
{
    lv_obj_t *root = page("Slider, bar, arc, spinner, roller, list, table, chart");
    lv_obj_t *r = row(root);

    lv_obj_t *c = cell(r, "slider");
    lv_obj_t *sl = lv_slider_create(c);
    lv_obj_set_width(sl, 220);
    lv_slider_set_value(sl, 60, LV_ANIM_OFF);
    c = cell(r, "bar");
    lv_obj_t *bar = lv_bar_create(c);
    lv_obj_set_size(bar, 220, 14);
    lv_bar_set_value(bar, 65, LV_ANIM_OFF);
    c = cell(r, "arc");
    lv_obj_t *arc = lv_arc_create(c);
    lv_obj_set_size(arc, 90, 90);
    lv_arc_set_value(arc, 40);
    c = cell(r, "spinner");
    lv_obj_t *sp = lv_spinner_create(c);
    lv_obj_set_size(sp, 70, 70);
    c = cell(r, "slider focused");
    lv_obj_t *sl2 = lv_slider_create(c);
    lv_obj_set_width(sl2, 220);
    lv_slider_set_value(sl2, 30, LV_ANIM_OFF);
    set_state(sl2, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);

    r = row(root);
    c = cell(r, "roller");
    lv_obj_t *ro = lv_roller_create(c);
    lv_roller_set_options(ro, "January\nFebruary\nMarch\nApril\nMay", LV_ROLLER_MODE_NORMAL);
    lv_roller_set_selected(ro, 2, LV_ANIM_OFF);
    lv_roller_set_visible_row_count(ro, 3);
    c = cell(r, "list");
    lv_obj_t *ls = lv_list_create(c);
    lv_obj_set_size(ls, 280, 200);
    lv_list_add_text(ls, "Section");
    lv_obj_t *lb1 = lv_list_add_button(ls, LV_SYMBOL_FILE, "First entry");
    lv_obj_t *lb2 = lv_list_add_button(ls, LV_SYMBOL_DIRECTORY, "Pressed entry");
    lv_list_add_button(ls, LV_SYMBOL_FILE, "Third entry");
    lv_obj_add_state(lb2, LV_STATE_PRESSED);
    c = cell(r, "table");
    lv_obj_t *tb = lv_table_create(c);
    lv_table_set_column_count(tb, 2);
    lv_table_set_row_count(tb, 3);
    lv_obj_set_size(tb, 300, 140);
    lv_table_set_cell_value(tb, 0, 0, "Name");
    lv_table_set_cell_value(tb, 0, 1, "Value");
    lv_table_set_cell_value(tb, 1, 0, "SSID");
    lv_table_set_cell_value(tb, 1, 1, "Lab");
    lv_table_set_cell_value(tb, 2, 0, "Channel");
    lv_table_set_cell_value(tb, 2, 1, "6");
    c = cell(r, "chart");
    lv_obj_t *ch = lv_chart_create(c);
    lv_obj_set_size(ch, 300, 200);
    lv_chart_series_t *se = lv_chart_add_series(ch, lv_color_hex(gfx_app_color("GNSS Time")), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < 10; i++) {
        lv_chart_set_next_value(ch, se, 20 + (i * 37) % 60);
    }
    pump();

    CHECK(c_of(lv_obj_get_style_bg_color(sl, LV_PART_MAIN)) == GFX_C_LINE);
    CHECK(c_of(lv_obj_get_style_bg_color(sl, LV_PART_INDICATOR)) == GFX_C_ACCENT);
    CHECK(c_of(lv_obj_get_style_bg_color(sl, LV_PART_KNOB)) == GFX_C_TEXT);
    CHECK(c_of(lv_obj_get_style_bg_color(bar, LV_PART_MAIN)) == GFX_C_LINE);
    CHECK(c_of(lv_obj_get_style_bg_color(bar, LV_PART_INDICATOR)) == GFX_C_ACCENT);
    CHECK(c_of(lv_obj_get_style_arc_color(arc, LV_PART_MAIN)) == GFX_C_LINE);
    CHECK(c_of(lv_obj_get_style_arc_color(arc, LV_PART_INDICATOR)) == GFX_C_ACCENT);
    CHECK(lv_obj_get_style_arc_width(arc, LV_PART_INDICATOR) == 10);
    CHECK(c_of(lv_obj_get_style_arc_color(sp, LV_PART_MAIN)) == GFX_C_LINE);
    CHECK(c_of(lv_obj_get_style_arc_color(sp, LV_PART_INDICATOR)) == GFX_C_ACCENT);
    CHECK(c_of(lv_obj_get_style_bg_color(ro, LV_PART_MAIN)) == GFX_C_CARD);
    CHECK(c_of(lv_obj_get_style_border_color(ro, LV_PART_MAIN)) == GFX_C_EDGE);
    CHECK(c_of(lv_obj_get_style_text_color(ro, LV_PART_MAIN)) == GFX_C_MUTED);
    CHECK(c_of(lv_obj_get_style_bg_color(ro, LV_PART_SELECTED)) == GFX_C_ACCENT);
    CHECK(c_of(lv_obj_get_style_text_color(ro, LV_PART_SELECTED)) == GFX_C_ACCENT_FG);
    /* lv_list since v0.30.0: transparent, separate compact rows (CARD on the screen, pressed CARD_HI). */
    CHECK(lv_obj_get_style_bg_opa(ls, LV_PART_MAIN) == LV_OPA_TRANSP);
    CHECK(lv_obj_get_style_border_width(ls, LV_PART_MAIN) == 0);
    CHECK(lv_obj_get_style_pad_row(ls, LV_PART_MAIN) == GFX_ROW_GAP_COMPACT);
    CHECK(lv_obj_get_style_bg_opa(lb1, LV_PART_MAIN) == LV_OPA_COVER);
    CHECK(c_of(lv_obj_get_style_bg_color(lb1, LV_PART_MAIN)) == GFX_C_CARD);
    CHECK(lv_obj_get_style_min_height(lb1, LV_PART_MAIN) == GFX_ROW_H_COMPACT);
    CHECK(lv_obj_get_style_radius(lb1, LV_PART_MAIN) == GFX_RADIUS_ROW);
    CHECK(c_of(lv_obj_get_style_text_color(lb1, LV_PART_MAIN)) == GFX_C_TEXT);
    CHECK(c_of(lv_obj_get_style_bg_color_filtered(lb2, LV_PART_MAIN)) == GFX_C_CARD_HI);
    CHECK(c_of(lv_obj_get_style_bg_color(tb, LV_PART_ITEMS)) == GFX_C_CARD);
    CHECK(c_of(lv_obj_get_style_border_color(tb, LV_PART_ITEMS)) == GFX_C_LINE);
    CHECK(c_of(lv_obj_get_style_text_color(tb, LV_PART_ITEMS)) == GFX_C_TEXT);
    CHECK(c_of(lv_obj_get_style_bg_color(ch, LV_PART_MAIN)) == GFX_C_CARD);
    CHECK(c_of(lv_obj_get_style_line_color(ch, LV_PART_MAIN)) == GFX_C_LINE);
    save_page();
}

static void page_containers(void)
{
    lv_obj_t *root = page("Message box, tab view, header with buttons, keyboard states");
    lv_obj_t *r = row(root);

    lv_obj_t *c = cell(r, "msgbox");
    lv_obj_t *mb = lv_msgbox_create(c);
    lv_msgbox_add_title(mb, "Delete file?");
    lv_msgbox_add_text(mb, "This cannot be undone.");
    lv_obj_t *mb_cancel = lv_msgbox_add_footer_button(mb, "Cancel");
    lv_obj_t *mb_ok = lv_msgbox_add_footer_button(mb, "Delete");
    lv_obj_add_state(mb_ok, LV_STATE_CHECKED);
    lv_obj_set_width(mb, 420);

    c = cell(r, "tabview");
    lv_obj_t *tv = lv_tabview_create(c);
    lv_obj_set_size(tv, 460, 220);
    lv_obj_t *t1 = lv_tabview_add_tab(tv, "Status");
    lv_tabview_add_tab(tv, "Settings");
    lv_tabview_add_tab(tv, "Log");
    gfx_label(t1, "First tab", GFX_F_MD, GFX_C_TEXT);
    lv_tabview_set_active(tv, 1, LV_ANIM_OFF);

    /* The header: title left, buttons right, Return to Sentinel last and focused (its ring must not be clipped). */
    lv_obj_t *actions = NULL;
    lv_obj_t *bar = gfx_topbar(root, "Files", &actions);
    CHECK(actions != NULL);
    gfx_button(actions, "Refresh", GFX_BTN_NORMAL, NULL, NULL);
    lv_obj_t *ret = gfx_return_button(actions, NULL, NULL);
    set_state(ret, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);

    /* A keyboard under a text area. */
    r = row(root);
    lv_obj_t *ta = lv_textarea_create(r);
    lv_obj_set_size(ta, 600, 64);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, "Typing");
    set_state(ta, LV_STATE_FOCUSED);
    lv_obj_t *kb = lv_keyboard_create(root);
    lv_obj_set_size(kb, W - 32, 250);
    lv_keyboard_set_textarea(kb, ta);
    pump();

    CHECK(c_of(lv_obj_get_style_bg_color(mb, LV_PART_MAIN)) == GFX_C_CARD);
    CHECK(lv_obj_get_style_radius(mb, LV_PART_MAIN) == GFX_RADIUS_DIALOG);
    CHECK(c_of(lv_obj_get_style_border_color(mb, LV_PART_MAIN)) == GFX_C_LINE);
    CHECK(bg_now(mb_cancel) == GFX_C_CARD_HI);
    CHECK(bg_now(mb_ok) == GFX_C_ACCENT);
    CHECK(lv_obj_get_style_shadow_width(mb_cancel, LV_PART_MAIN) == 0);
    CHECK(c_of(lv_obj_get_style_bg_color(tv, LV_PART_MAIN)) == GFX_C_BG);
    lv_obj_t *tabbar = lv_obj_get_child(tv, 0);
    CHECK(c_of(lv_obj_get_style_bg_color(tabbar, LV_PART_MAIN)) == GFX_C_RAIL);
    lv_obj_t *tab1 = lv_obj_get_child(tabbar, 0), *tab2 = lv_obj_get_child(tabbar, 1);
    CHECK(tab1 && tab2);
    if (tab1 && tab2) {
        CHECK(bg_now(tab2) == GFX_C_ACCENT);                 /* the active tab */
        CHECK(text_now(lv_obj_get_child(tab2, 0)) == GFX_C_ACCENT_FG);
        CHECK(bg_now(tab1) == GFX_C_CARD_HI);
        CHECK(lv_obj_get_style_shadow_width(tab1, LV_PART_MAIN) == 0);
    }
    CHECK(lv_obj_get_height(bar) == GFX_TOP_H);
    CHECK(lv_obj_get_width(bar) == W - 32);
    CHECK(c_of(lv_obj_get_style_bg_color(bar, LV_PART_MAIN)) == GFX_C_BG);

    /* The header's Return to Sentinel button is the right-most of the row, and its ring is drawn, not clipped. */
    lv_area_t a, b;
    lv_obj_get_coords(ret, &a);
    lv_obj_get_coords(lv_obj_get_child(actions, 0), &b);
    CHECK(a.x1 > b.x2);
    CHECK(a.x2 == lv_obj_get_width(lv_screen_active()) - 16 - GFX_PAD - 1);   /* it ends at the header's padding */
    CHECK(px_at((a.x1 + a.x2) / 2, a.y1 - 3) == GFX_C_TEXT);
    CHECK(px_at((a.x1 + a.x2) / 2, a.y2 + 3) == GFX_C_TEXT);
    CHECK(px_at(a.x1 - 3, (a.y1 + a.y2) / 2) == GFX_C_TEXT);
    /* 56 high as the header's other buttons, on CARD_HI, and the house is drawn: TEXT pixels in the icon's
     * box at the start of the label (a font without the glyph would draw nothing there) */
    CHECK(lv_obj_get_height(ret) == GFX_BTN_H && lv_obj_get_height(ret) == lv_obj_get_height(lv_obj_get_child(actions, 0)));
    CHECK(px_at(a.x1 + 14, (a.y1 + a.y2) / 2) == GFX_C_CARD_HI);
    lv_area_t la;
    lv_obj_get_coords(lv_obj_get_child(ret, 0), &la);
    lv_font_glyph_dsc_t g;
    CHECK(lv_font_get_glyph_dsc(GFX_F_MD, &g, 0xF015, ' '));
    int house = 0;
    for (int y = la.y1; y <= la.y2; y++) {
        for (int x = la.x1; x < la.x1 + (int)g.adv_w; x++) {
            house += px_at(x, y) == GFX_C_TEXT;
        }
    }
    CHECK(house > 20);

    /* keyboard: the bar, the keys, the control keys, a pressed key */
    CHECK(c_of(lv_obj_get_style_bg_color(kb, LV_PART_MAIN)) == GFX_C_RAIL);
    CHECK(lv_obj_get_style_pad_left(kb, LV_PART_MAIN) == 8);
    CHECK(lv_obj_get_style_pad_column(kb, LV_PART_MAIN) == 8);
    CHECK(lv_obj_get_style_pad_row(kb, LV_PART_MAIN) == 8);
    CHECK(c_of(lv_obj_get_style_bg_color(kb, LV_PART_ITEMS)) == GFX_C_CARD_HI);
    CHECK(c_of(lv_obj_get_style_text_color(kb, LV_PART_ITEMS)) == GFX_C_TEXT);
    CHECK(lv_obj_get_style_radius(kb, LV_PART_ITEMS) == GFX_RADIUS_CHIP);
    CHECK(lv_obj_get_style_shadow_width(kb, LV_PART_ITEMS) == 0);
    CHECK(c_of(lv_obj_get_style_bg_color(kb, LV_PART_ITEMS | LV_STATE_CHECKED)) == GFX_C_LINE);
    CHECK(c_of(lv_obj_get_style_bg_color(kb, LV_PART_ITEMS | LV_STATE_PRESSED)) == GFX_C_ACCENT);
    CHECK(c_of(lv_obj_get_style_text_color(kb, LV_PART_ITEMS | LV_STATE_PRESSED)) == GFX_C_ACCENT_FG);
    CHECK(lv_obj_get_style_recolor_opa(kb, LV_PART_ITEMS | LV_STATE_PRESSED) == 0);
    save_page();
}

static void page_dialog(void)
{
    lv_obj_t *root = page("A dialog with buttons over the screen (60 % shade)");
    lv_obj_t *r = row(root);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *c = gfx_card(r);
        lv_obj_set_size(c, 380, 200);
        gfx_label(c, "Card behind the dialog", GFX_F_MD, GFX_C_TEXT);
    }
    lv_obj_t *card = gfx_dialog("Delete 3 files?", 640);
    lv_obj_t *body = gfx_label(card, "The files are removed from the SD card. This cannot be undone.", GFX_F_MD,
                               GFX_C_MUTED);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(body, lv_pct(100));
    lv_obj_t *bar = gfx_dialog_buttons(card);
    lv_obj_t *cancel = gfx_button(bar, "Cancel", GFX_BTN_NORMAL, NULL, NULL);
    lv_obj_t *del = gfx_button(bar, "Delete", GFX_BTN_DANGER, NULL, NULL);
    lv_obj_t *ok = gfx_button(bar, "Keep", GFX_BTN_PRIMARY, NULL, NULL);
    set_state(ok, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
    pump();

    lv_obj_t *shade = lv_obj_get_parent(card);
    CHECK(lv_obj_get_parent(shade) == lv_layer_top());
    CHECK(lv_obj_has_flag(shade, LV_OBJ_FLAG_CLICKABLE));
    CHECK(lv_obj_get_style_bg_opa(shade, LV_PART_MAIN) == LV_OPA_60);
    CHECK(c_of(lv_obj_get_style_bg_color(shade, LV_PART_MAIN)) == 0);
    CHECK(lv_obj_get_width(shade) == W && lv_obj_get_height(shade) == H);
    CHECK(c_of(lv_obj_get_style_bg_color(card, LV_PART_MAIN)) == GFX_C_CARD);
    CHECK(lv_obj_get_style_radius(card, LV_PART_MAIN) == GFX_RADIUS_DIALOG);
    CHECK(lv_obj_get_style_pad_left(card, LV_PART_MAIN) == 32);
    CHECK(lv_obj_get_style_pad_row(card, LV_PART_MAIN) == 20);
    CHECK(lv_obj_get_width(card) == 640);
    lv_area_t ca, sa;
    lv_obj_get_coords(card, &ca);
    lv_obj_get_coords(shade, &sa);
    CHECK(((ca.x1 + ca.x2) / 2 - (sa.x1 + sa.x2) / 2) <= 1 && ((sa.x1 + sa.x2) / 2 - (ca.x1 + ca.x2) / 2) <= 1);
    CHECK(((ca.y1 + ca.y2) / 2 - (sa.y1 + sa.y2) / 2) <= 1 && ((sa.y1 + sa.y2) / 2 - (ca.y1 + ca.y2) / 2) <= 1);
    CHECK(lv_obj_get_width(bar) == 640 - 64 - 2);     /* minus the card's 1 px borders */
    /* the buttons: Cancel, then the danger one, then the main one, right-aligned */
    lv_area_t a1, a2, a3;
    lv_obj_get_coords(cancel, &a1);
    lv_obj_get_coords(del, &a2);
    lv_obj_get_coords(ok, &a3);
    CHECK(a1.x2 < a2.x1 && a2.x2 < a3.x1);
    CHECK(a2.x1 - a1.x2 - 1 == GFX_GAP);
    CHECK(ca.x2 - 32 - a3.x2 <= 2);                    /* right edge at the card's padding */
    CHECK(px_at((a3.x1 + a3.x2) / 2, a3.y1 - 3) == GFX_C_TEXT);        /* the ring around the button in the bar */
    CHECK(px_at((a3.x1 + a3.x2) / 2, a3.y2 + 3) == GFX_C_TEXT);
    CHECK(px_at(a3.x2 + 3, (a3.y1 + a3.y2) / 2) == GFX_C_TEXT);
    /* the shade dims the page: a card behind is darker than CARD */
    lv_area_t bc;
    lv_obj_get_coords(lv_obj_get_child(lv_obj_get_child(root, 1), 0), &bc);
    CHECK(px_at(bc.x1 + 3, bc.y1 + 40) != GFX_C_CARD);
    save_page();
    lv_obj_delete(shade);
}

static void page_misc(void)
{
    lv_obj_t *root = page("Text on each surface");
    static const uint32_t surf[] = {GFX_C_BG, GFX_C_RAIL, GFX_C_CARD, GFX_C_CARD_HI, GFX_C_LINE};
    static const char *name[] = {"BG", "RAIL", "CARD", "CARD_HI", "LINE"};
    lv_obj_t *r = row(root);
    for (int i = 0; i < 5; i++) {
        lv_obj_t *p = clear(lv_obj_create(r));
        lv_obj_set_size(p, 240, 250);
        lv_obj_set_style_bg_color(p, lv_color_hex(surf[i]), 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        lv_obj_set_style_pad_all(p, 12, 0);
        lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
        gfx_label(p, name[i], GFX_F_MD, GFX_C_TEXT);
        gfx_label(p, "Muted text", GFX_F_MD, GFX_C_MUTED);
        gfx_label(p, "Accent", GFX_F_MD, GFX_C_ACCENT);
        gfx_label(p, "OK status", GFX_F_MD, GFX_C_OK);
        gfx_label(p, "Error status", GFX_F_MD, GFX_C_BAD);
        gfx_label(p, "Warning", GFX_F_MD, GFX_C_WARN);
        gfx_label(p, "Information", GFX_F_MD, GFX_C_INFO);
    }
    r = row(root);
    /* Banners: red with ACCENT_FG text. */
    lv_obj_t *ban = gfx_label(r, "Licensed Laboratory mode", GFX_F_SM, GFX_C_ACCENT_FG);
    lv_obj_set_style_bg_color(ban, lv_color_hex(GFX_C_BAD), 0);
    lv_obj_set_style_bg_opa(ban, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(ban, 10, 0);
    lv_obj_set_style_pad_ver(ban, 5, 0);
    lv_obj_set_style_radius(ban, 6, 0);
    /* App colours as header icons on BG. */
    static const char *apps[] = {"GNSS Time", "Files", "Camera", "Radio", "Mirror", "VPN", "Notes", "Clock"};
    for (int i = 0; i < 8; i++) {
        lv_obj_t *d = clear(lv_obj_create(r));
        lv_obj_set_size(d, 40, 40);
        lv_obj_set_style_radius(d, 10, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(gfx_app_color(apps[i])), 0);
        lv_obj_set_style_margin_all(d, 6, 0);
    }
    page_done();
}

/* ------------------------------------------------------------------ follow-up: ring, status slot, matrix */

/* The label's text now: LVGL overwrites the end with "..." in DOT mode, so a cut text differs. */
static bool cut(lv_obj_t *label, const char *full)
{
    return strcmp(lv_label_get_text(label), full) != 0 && strstr(lv_label_get_text(label), "...") != NULL;
}

static void page_followup(void)
{
    lv_obj_t *root = page("Header status slot, restyled focus ring, button matrix");
    lv_obj_set_style_pad_row(root, 4, 0);
    static const char *LONG_PATH = "/sdcard/Documents/Reports/2026/December/North Ridge field survey/raw/transects/final-v3/field-survey-north-ridge-all-stations.csv";
    static const char *LONG_TITLE = "Serial monitor on the second USB port";
    static const char *LONG_TITLE_C = "Serial monitor on the second USB port, connected to the field unit's debug console";

    /* A: status in the slot (a path and a date with a status). */
    gfx_label(root, "status slot: path, then date and status", GFX_F_SM, GFX_C_MUTED);
    lv_obj_t *act_a = NULL;
    lv_obj_t *bar_a = gfx_topbar(root, "Files", &act_a);
    lv_obj_set_style_bg_color(bar_a, lv_color_hex(GFX_C_RAIL), 0);
    lv_obj_t *refresh = gfx_button(act_a, "Refresh", GFX_BTN_NORMAL, NULL, NULL);
    lv_obj_t *ret_a = gfx_return_button(act_a, NULL, NULL);
    lv_obj_t *slot_a = gfx_topbar_status(bar_a);
    CHECK(slot_a != NULL && gfx_topbar_status(bar_a) == slot_a);        /* asking again is the same slot */
    lv_obj_t *path_a = gfx_label(slot_a, "/sdcard/Documents/Reports", GFX_F_MD, GFX_C_TEXT);
    lv_obj_t *info_a = gfx_label(slot_a, "2026-12-07 14:05  Synced", GFX_F_SM, GFX_C_MUTED);

    /* B: the same, with a path far too long for the room. */
    gfx_label(root, "long status: ends in ..., the actions stay put", GFX_F_SM, GFX_C_MUTED);
    lv_obj_t *act_b = NULL;
    lv_obj_t *bar_b = gfx_topbar(root, "Files", &act_b);
    lv_obj_set_style_bg_color(bar_b, lv_color_hex(GFX_C_RAIL), 0);
    gfx_button(act_b, "Refresh", GFX_BTN_NORMAL, NULL, NULL);
    lv_obj_t *ret_b = gfx_return_button(act_b, NULL, NULL);
    lv_obj_t *slot_b = gfx_topbar_status(bar_b);
    lv_obj_t *path_b = gfx_label(slot_b, LONG_PATH, GFX_F_MD, GFX_C_TEXT);

    /* C: a long title and a long status: the title stops at what the actions leave. */
    gfx_label(root, "long title and long status", GFX_F_SM, GFX_C_MUTED);
    lv_obj_t *act_c = NULL;
    lv_obj_t *bar_c = gfx_topbar(root, LONG_TITLE_C, &act_c);
    lv_obj_set_style_bg_color(bar_c, lv_color_hex(GFX_C_RAIL), 0);
    for (int i = 0; i < 3; i++) {
        gfx_button(act_c, "Action", GFX_BTN_NORMAL, NULL, NULL);
    }
    gfx_return_button(act_c, NULL, NULL);
    lv_obj_t *slot_c = gfx_topbar_status(bar_c);
    lv_obj_t *msg_c = gfx_label(slot_c, "Port busy: another program has /dev/ttyACM0 open", GFX_F_MD, GFX_C_WARN);

    /* D: no status asked for: the title grows to the actions as it did before the slot existed. */
    gfx_label(root, "no status asked for: unchanged", GFX_F_SM, GFX_C_MUTED);
    lv_obj_t *act_d = NULL;
    lv_obj_t *bar_d = gfx_topbar(root, LONG_TITLE, &act_d);
    lv_obj_set_style_bg_color(bar_d, lv_color_hex(GFX_C_RAIL), 0);
    for (int i = 0; i < 3; i++) {
        gfx_button(act_d, "Action", GFX_BTN_NORMAL, NULL, NULL);
    }
    gfx_return_button(act_d, NULL, NULL);

    /* Matrices, and a live button restyled with its ring. */
    lv_obj_t *r = row(root);
    lv_obj_t *c = cell(r, "matrix, height set to 30");
    static const char *map1[] = {"All", "Open", "Closed", ""};
    lv_obj_t *m1 = lv_buttonmatrix_create(c);
    lv_buttonmatrix_set_map(m1, map1);
    lv_obj_set_size(m1, 250, 30);
    lv_buttonmatrix_set_button_ctrl_all(m1, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_button_ctrl(m1, 0, LV_BUTTONMATRIX_CTRL_CHECKED);

    c = cell(r, "matrix, height 120, 2 rows");
    static const char *map2[] = {"1", "2", "3", "\n", "4", "5", "6", ""};
    lv_obj_t *m2 = lv_buttonmatrix_create(c);
    lv_buttonmatrix_set_map(m2, map2);
    lv_obj_set_size(m2, 200, 120);

    c = cell(r, "matrix, content height");
    lv_obj_t *m3 = lv_buttonmatrix_create(c);
    lv_buttonmatrix_set_map(m3, map1);
    lv_obj_set_size(m3, 250, LV_SIZE_CONTENT);

    c = cell(r, "Run -> Stop, still ringed");
    lv_obj_t *run = gfx_button(c, "Run", GFX_BTN_PRIMARY, NULL, NULL);
    lv_obj_add_style(run, &s_ring, LV_STATE_FOCUSED);       /* what kbd.c does, once */
    lv_obj_add_state(run, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
    lv_obj_t *run_label = lv_obj_get_child(run, 0);
    lv_label_set_text(run_label, "Stop");
    gfx_style_button(run, GFX_BTN_DANGER);                  /* the restyle that used to lose the ring */

    c = cell(r, "card restyled, ringed");
    lv_obj_t *card = lv_obj_create(c);
    lv_obj_add_style(card, &s_ring, LV_STATE_FOCUSED);
    gfx_style_card(card);
    lv_obj_set_size(card, 120, 60);                         /* after: the restyle drops a local size */
    lv_obj_add_state(card, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
    pump();

    /* ---- the focus ring through gfx_style_button / gfx_style_card / gfx_style_field */
    CHECK(bg_now(run) == GFX_C_BAD);
    CHECK(lv_obj_get_style_outline_width(run, LV_PART_MAIN) == 3);
    CHECK(lv_obj_get_style_outline_pad(run, LV_PART_MAIN) == 2);
    CHECK(c_of(lv_obj_get_style_outline_color(run, LV_PART_MAIN)) == GFX_C_TEXT);
    CHECK(lv_obj_get_style_outline_width(card, LV_PART_MAIN) == 3);
    lv_area_t ra;
    lv_obj_get_coords(run, &ra);
    CHECK(px_at((ra.x1 + ra.x2) / 2, ra.y1 - 3) == GFX_C_TEXT);
    CHECK(px_at((ra.x1 + ra.x2) / 2, ra.y2 + 3) == GFX_C_TEXT);
    /* restyled twice more and as other kinds: still exactly one ring style on it, not stacked */
    gfx_style_button(run, GFX_BTN_GHOST);
    gfx_style_button(run, GFX_BTN_CHIP);
    gfx_style_button(run, GFX_BTN_DANGER);
    int rings = 0;
    for (uint32_t i = 0; i < run->style_cnt; i++) {
        rings += run->styles[i].style == &s_ring;
    }
    CHECK(rings == 1);
    CHECK(bg_now(run) == GFX_C_BAD);
    CHECK(lv_obj_get_style_outline_width(run, LV_PART_MAIN) == 3);
    /* a control that never had a ring gets none from the helpers */
    lv_obj_t *fresh = lv_button_create(c);
    gfx_style_button(fresh, GFX_BTN_DANGER);
    lv_obj_add_state(fresh, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
    CHECK(lv_obj_get_style_outline_width(fresh, LV_PART_MAIN) == 0);
    lv_obj_delete(fresh);
    /* the cause this fixes: stripping with lv_obj_remove_style_all loses the ring (the control of the test) */
    lv_obj_t *plain_btn = lv_button_create(c);
    lv_obj_add_style(plain_btn, &s_ring, LV_STATE_FOCUSED);
    lv_obj_add_state(plain_btn, LV_STATE_FOCUSED);
    CHECK(lv_obj_get_style_outline_width(plain_btn, LV_PART_MAIN) == 3);
    lv_obj_remove_style_all(plain_btn);
    CHECK(lv_obj_get_style_outline_width(plain_btn, LV_PART_MAIN) == 0);
    lv_obj_delete(plain_btn);
    /* a text area keeps its ring through gfx_style_field, and still gets the amber border */
    lv_obj_t *ta = lv_textarea_create(c);
    lv_obj_add_style(ta, &s_ring, LV_STATE_FOCUSED);
    gfx_style_field(ta);
    lv_obj_add_state(ta, LV_STATE_FOCUSED);
    CHECK(lv_obj_get_style_outline_width(ta, LV_PART_MAIN) == 3);
    CHECK(c_of(lv_obj_get_style_border_color(ta, LV_PART_MAIN)) == GFX_C_ACCENT);
    lv_obj_delete(ta);

    /* ---- the header: order, geometry */
    CHECK(lv_obj_get_child_count(bar_a) == 3);
    CHECK(lv_obj_get_child(bar_a, 1) == slot_a);
    CHECK(lv_obj_get_child(bar_a, 2) == act_a);
    CHECK(lv_obj_check_type(lv_obj_get_child(bar_a, 0), &lv_label_class));
    CHECK(lv_obj_get_style_bg_opa(slot_a, LV_PART_MAIN) == LV_OPA_TRANSP);
    CHECK(!lv_obj_has_flag(slot_a, LV_OBJ_FLAG_SCROLLABLE));
    CHECK(!lv_obj_has_flag(slot_a, LV_OBJ_FLAG_OVERFLOW_VISIBLE));                  /* clips */
    CHECK(lv_obj_get_style_flex_flow(slot_a, LV_PART_MAIN) == LV_FLEX_FLOW_COLUMN);
    CHECK(gfx_topbar_status(NULL) == NULL);
    CHECK(gfx_topbar_status(root) == NULL);                                         /* not a topbar */

    struct { lv_obj_t *bar, *act, *slot; } bars[] = {{bar_a, act_a, slot_a}, {bar_b, act_b, slot_b},
                                                    {bar_c, act_c, slot_c}};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *title = lv_obj_get_child(bars[i].bar, 0);
        lv_area_t bar_ar, t_ar, s_ar, a_ar;
        lv_obj_get_coords(bars[i].bar, &bar_ar);
        lv_obj_get_coords(title, &t_ar);
        lv_obj_get_coords(bars[i].slot, &s_ar);
        lv_obj_get_coords(bars[i].act, &a_ar);
        CHECK(a_ar.x2 == bar_ar.x2 - GFX_PAD);                  /* the actions did not move */
        CHECK(t_ar.x1 == bar_ar.x1 + GFX_PAD);
        CHECK(t_ar.x2 < s_ar.x1);                               /* title, then slot, then actions */
        CHECK(s_ar.x2 < a_ar.x1);
        CHECK(s_ar.x2 + 1 - s_ar.x1 > 0 && a_ar.x1 - (s_ar.x2 + 1) <= 1);   /* the slot takes all that is left */
        CHECK(s_ar.y1 == bar_ar.y1 + GFX_MARGIN && s_ar.y2 == bar_ar.y2);   /* the row of buttons: below the top margin */
        CHECK(lv_obj_get_height(bars[i].bar) == GFX_TOP_H);
    }
    /* the labels: one line of their font, inside the slot, centred as a block, left-aligned */
    lv_area_t pa, ia, sa, ba;
    lv_obj_get_coords(path_a, &pa);
    lv_obj_get_coords(info_a, &ia);
    lv_obj_get_coords(slot_a, &sa);
    lv_obj_get_coords(bar_a, &ba);
    CHECK(lv_obj_get_height(path_a) == lv_font_get_line_height(GFX_F_MD));
    CHECK(lv_obj_get_height(info_a) == lv_font_get_line_height(GFX_F_SM));
    CHECK(pa.x1 == sa.x1 + GFX_GAP && ia.x1 == pa.x1);
    CHECK(lv_obj_get_width(path_a) == lv_obj_get_width(slot_a) - 2 * GFX_GAP);
    CHECK(pa.y1 >= ba.y1 && ia.y2 <= ba.y2 && ia.y1 >= pa.y2);
    CHECK(abs((pa.y1 - (ba.y1 + GFX_MARGIN)) - (ba.y2 - ia.y2)) <= 1);   /* vertically centred on the buttons */
    CHECK(!cut(path_a, "/sdcard/Documents/Reports"));
    CHECK(!cut(info_a, "2026-12-07 14:05  Synced"));
    /* long text ends in "..." and stays inside the slot, which stays clear of the actions */
    lv_area_t pb, sb, xb;
    lv_obj_get_coords(path_b, &pb);
    lv_obj_get_coords(slot_b, &sb);
    lv_obj_get_coords(ret_b, &xb);
    CHECK(cut(path_b, LONG_PATH));
    CHECK(pb.x2 + GFX_GAP <= sb.x2 && pb.x2 < xb.x1);
    CHECK(xb.x2 == lv_obj_get_width(lv_screen_active()) - 16 - GFX_PAD - 1);
    CHECK(lv_obj_get_height(path_b) == lv_font_get_line_height(GFX_F_MD));
    CHECK(px_at(pb.x2 + 4, (pb.y1 + pb.y2) / 2) == GFX_C_RAIL);     /* nothing drawn past the slot */
    /* a long title and a long status: the title ends in "...", stays clear of the actions */
    lv_obj_t *title_c = lv_obj_get_child(bar_c, 0);
    lv_area_t tc, ac, mc;
    lv_obj_get_coords(title_c, &tc);
    lv_obj_get_coords(act_c, &ac);
    lv_obj_get_coords(msg_c, &mc);
    CHECK(tc.x2 + 2 * GFX_GAP <= ac.x1);
    CHECK(cut(title_c, LONG_TITLE_C));                           /* the cap binds: the title ends in "..." */
    CHECK(ac.x2 == lv_obj_get_width(lv_screen_active()) - 16 - GFX_PAD - 1);   /* the actions did not move */
    CHECK(mc.x2 + GFX_GAP < ac.x1);
    CHECK(lv_obj_get_height(title_c) == lv_font_get_line_height(GFX_F_XL));
    /* the app can set a different font later and the line follows */
    lv_obj_set_style_text_font(info_a, GFX_F_LG, 0);
    pump();
    CHECK(lv_obj_get_height(info_a) == lv_font_get_line_height(GFX_F_LG));

    /* without a request: slot hidden, the title grows to the actions exactly as before */
    lv_obj_t *title_d = lv_obj_get_child(bar_d, 0);
    lv_area_t td, ad;
    lv_obj_get_coords(title_d, &td);
    lv_obj_get_coords(act_d, &ad);
    CHECK(lv_obj_has_flag(lv_obj_get_child(bar_d, 1), LV_OBJ_FLAG_HIDDEN));
    CHECK(lv_obj_get_style_flex_grow(title_d, LV_PART_MAIN) == 1);
    CHECK(td.x2 + 1 == ad.x1);                                   /* no gap, no slot: as it was */
    CHECK(ad.x2 == lv_obj_get_width(lv_screen_active()) - 16 - GFX_PAD - 1);
    CHECK(cut(title_d, LONG_TITLE) == (lv_obj_get_width(title_d) < 700));
    CHECK(lv_obj_get_style_max_width(title_d, LV_PART_MAIN) == LV_COORD_MAX);

    /* ---- gfx_focus_room */
    lv_obj_t *box = lv_obj_create(root);
    gfx_focus_room(box);
    gfx_focus_room(box);
    gfx_focus_room(NULL);
    CHECK(lv_obj_has_flag(box, LV_OBJ_FLAG_OVERFLOW_VISIBLE));
    CHECK(lv_obj_get_event_count(box) == 1);
    CHECK(lv_obj_get_ext_draw_size(box) >= 8);
    CHECK(lv_obj_has_flag(bar_a, LV_OBJ_FLAG_OVERFLOW_VISIBLE) && lv_obj_has_flag(act_a, LV_OBJ_FLAG_OVERFLOW_VISIBLE));
    CHECK(!lv_obj_has_flag(slot_a, LV_OBJ_FLAG_OVERFLOW_VISIBLE));
    lv_obj_delete(box);
    (void)refresh;
    (void)ret_a;

    /* ---- button matrix items */
    lv_obj_update_layout(root);
    CHECK(lv_obj_get_style_min_height(m1, LV_PART_MAIN) == GFX_CHIP_H);
    CHECK(lv_obj_get_height(m1) == GFX_CHIP_H);                  /* set to 30, raised to 48 */
    lv_buttonmatrix_t *bm1 = (lv_buttonmatrix_t *)m1, *bm2 = (lv_buttonmatrix_t *)m2;
    CHECK(bm1->btn_cnt == 3 && lv_area_get_height(&bm1->button_areas[0]) == GFX_CHIP_H);
    CHECK(lv_obj_get_height(m2) == 120);                         /* tall enough: left alone */
    CHECK(lv_area_get_height(&bm2->button_areas[0]) == (120 - 8) / 2);
    CHECK(lv_obj_get_height(m3) == GFX_CHIP_H);                  /* content height: the minimum */
    CHECK(lv_obj_get_style_min_height(m2, LV_PART_ITEMS) != GFX_CHIP_H);    /* LVGL reads none from the items */
    /* the keyboard is a matrix too and keeps its own sizing */
    lv_obj_t *kb = lv_keyboard_create(root);
    lv_obj_set_size(kb, W - 32, 250);
    lv_obj_update_layout(root);
    CHECK(lv_obj_get_style_min_height(kb, LV_PART_MAIN) != GFX_CHIP_H);
    CHECK(lv_obj_get_height(kb) == 250);
    lv_buttonmatrix_t *bk = (lv_buttonmatrix_t *)kb;
    CHECK(lv_area_get_height(&bk->button_areas[0]) > 40 && lv_area_get_height(&bk->button_areas[0]) < 60);
    CHECK(lv_obj_get_style_pad_row(kb, LV_PART_MAIN) == 8);
    lv_obj_delete(kb);
    pump();
    save_page();
}

/* ---- issue 128 (point 4): a disabled chip or matrix item is an outline, on the screen and on a card */

/* The middle of the left end of an area, clear of its text and its border. */
static uint32_t fill_at(int x1, int y1, int y2)
{
    return px_at(x1 + 10, (y1 + y2) / 2);
}

static uint32_t item_fill(lv_obj_t *m, int i)
{
    lv_area_t a, *b = &((lv_buttonmatrix_t *)m)->button_areas[i];
    lv_obj_get_coords(m, &a);
    return fill_at(a.x1 + b->x1, a.y1 + b->y1, a.y1 + b->y2);
}

static uint32_t item_edge(lv_obj_t *m, int i)
{
    lv_area_t a, *b = &((lv_buttonmatrix_t *)m)->button_areas[i];
    lv_obj_get_coords(m, &a);
    return px_at(a.x1 + (b->x1 + b->x2) / 2, a.y1 + b->y1);
}

static void page_disabled(void)
{
    lv_obj_t *root = page("Disabled chips and button matrices");
    static const char *map[] = {"Auto", "2.4 GHz", "5 GHz", ""};
    static const char *cap[] = {"chips: on, off, disabled, on + disabled", "matrix: item 2 disabled", "matrix disabled",
                                "matrix disabled, then enabled"};
    for (int s = 0; s < 2; s++) {
        uint32_t under = s ? GFX_C_CARD : GFX_C_BG;
        lv_obj_t *box = row(root);
        if (s) {
            gfx_style_card(box);
            lv_obj_set_size(box, lv_pct(100), LV_SIZE_CONTENT);
            lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW_WRAP);
        }
        lv_obj_t *c = cell(box, cap[0]);
        lv_obj_t *chips = clear(lv_obj_create(c));
        lv_obj_set_size(chips, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(chips, 8, 0);
        lv_obj_t *chip[4];
        for (int i = 0; i < 4; i++) {
            chip[i] = gfx_button(chips, "Channel", GFX_BTN_CHIP, NULL, NULL);
        }
        set_state(chip[0], LV_STATE_CHECKED);
        lv_obj_update_layout(root);
        int32_t was = lv_obj_get_width(chip[2]), high = lv_obj_get_height(chip[2]);
        set_state(chip[2], LV_STATE_DISABLED);
        set_state(chip[3], LV_STATE_CHECKED | LV_STATE_DISABLED);
        lv_obj_t *m[3];
        for (int i = 0; i < 3; i++) {
            m[i] = lv_buttonmatrix_create(cell(box, cap[i + 1]));
            lv_buttonmatrix_set_map(m[i], map);
            lv_obj_set_size(m[i], 330, GFX_CHIP_H);
            lv_buttonmatrix_set_button_ctrl(m[i], 0, LV_BUTTONMATRIX_CTRL_CHECKED);
        }
        lv_buttonmatrix_set_button_ctrl(m[0], 1, LV_BUTTONMATRIX_CTRL_DISABLED);
        lv_obj_add_state(m[1], LV_STATE_DISABLED);
        lv_obj_add_state(m[2], LV_STATE_DISABLED);
        lv_obj_remove_state(m[2], LV_STATE_DISABLED);
        pump();

        lv_area_t a[4];
        for (int i = 0; i < 4; i++) {
            lv_obj_get_coords(chip[i], &a[i]);
        }
        CHECK(fill_at(a[0].x1, a[0].y1, a[0].y2) == GFX_C_ACCENT);
        CHECK(fill_at(a[1].x1, a[1].y1, a[1].y2) == GFX_C_CARD_HI);
        for (int i = 2; i < 4; i++) {
            CHECK(fill_at(a[i].x1, a[i].y1, a[i].y2) == under);
            CHECK(px_at((a[i].x1 + a[i].x2) / 2, a[i].y1) == (i == 3 ? GFX_C_EDGE : GFX_C_LINE));
            CHECK(text_now(lv_obj_get_child(chip[i], 0)) == GFX_C_MUTED);
        }
        CHECK(lv_obj_get_width(chip[2]) == was && lv_obj_get_height(chip[2]) == high);     /* nothing moves */
        CHECK(item_fill(m[0], 0) == GFX_C_ACCENT && item_fill(m[0], 1) == under && item_fill(m[0], 2) == GFX_C_CARD_HI);
        CHECK(item_edge(m[0], 1) == GFX_C_LINE);
        for (int i = 0; i < 3; i++) {
            CHECK(item_fill(m[1], i) == under && item_edge(m[1], i) == (i ? GFX_C_LINE : GFX_C_EDGE));
            CHECK(item_fill(m[2], i) == (i ? GFX_C_CARD_HI : GFX_C_ACCENT));
        }
        /* An app that took the theme's styles off keeps its own look. */
        lv_obj_t *own = lv_buttonmatrix_create(root);
        lv_obj_remove_style_all(own);
        uint32_t styles = own->style_cnt;
        lv_obj_add_state(own, LV_STATE_DISABLED);
        lv_obj_set_style_pad_all(own, 0, 0);
        CHECK(own->style_cnt == styles + 1);
        lv_obj_delete(own);
    }
    CHECK(contrast(GFX_C_MUTED, GFX_C_BG) >= 4.5 && contrast(GFX_C_MUTED, GFX_C_CARD) >= 4.5);
    save_page();
}

/* ------------------------------------------------------------------ the screen frame, chip rows, status lines */

static void area(lv_obj_t *o, lv_area_t *a)
{
    lv_obj_get_coords(o, a);
}

/* The screen as an app builds it: header, then the body with two columns that end on the same line. */
/* ------------------------------------------------------------------ list rows (v0.30.0) */

static void check_initials(void)
{
    static const struct {
        const char *name, *want;
    } T[] = {{"Field Reference", "FR"}, {"MeshCore", "MC"}, {"files", "F"}, {"Retro Plus", "RP"},
             {"802.15.4 Tools", "81"}, {"--", "?"}, {"", "?"}, {NULL, "?"}, {"a-b-c", "AB"}};
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        char out[3];
        gfx_initials(T[i].name, out);
        if (strcmp(out, T[i].want) != 0) {
            printf("initials of %s: %s, want %s\n", T[i].name ? T[i].name : "NULL", out, T[i].want);
        }
        CHECK(strcmp(out, T[i].want) == 0);
    }
}

static int s_lr_clicks, s_act_clicks;
static void lr_click(lv_event_t *e)
{
    (void)e;
    s_lr_clicks++;
}
static void act_click(lv_event_t *e)
{
    (void)e;
    s_act_clicks++;
}

/* The page: a screen as an app shows a list, the Library's rows on the left (on the screen), the Storage
 * page's compact rows and an lv_list on a card on the right. */
static void page_lists(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_t *actions = NULL;
    gfx_topbar(scr, "Lists", &actions);
    gfx_return_button(actions, NULL, NULL);
    lv_obj_t *body = gfx_body(scr);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, GFX_GAP, 0);

    lv_obj_t *left = clear(lv_obj_create(body));
    lv_obj_set_height(left, lv_pct(100));
    lv_obj_set_flex_grow(left, 3);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    gfx_focus_room(left);                       /* exactly the list's width: gfx_list() asks for it */
    lv_obj_t *list = gfx_list(left);
    lv_obj_t *r_app = gfx_list_row(list, "", "Retro Plus", "v0.1.0  " LV_SYMBOL_BULLET "  1.4 MB  " LV_SYMBOL_BULLET
                                   "  started 3 days ago", "On the Tab5", lr_click, NULL);
    lv_obj_t *act = gfx_row_action(r_app, NULL, act_click, NULL);
    lv_obj_t *r_new = gfx_list_row(list, "", "Room Sentry", "6f53cba  " LV_SYMBOL_BULLET "  3.0 MB", "In the library",
                                   lr_click, NULL);
    gfx_row_icon(r_new, NULL, gfx_app_color("Room Sentry"), true);
    gfx_row_action(r_new, NULL, act_click, NULL);
    gfx_row_value_color(r_app, GFX_C_OK);                       /* the Library's green "On the Tab5" */
    lv_obj_t *r_dir = gfx_list_row(list, LV_SYMBOL_DIRECTORY, "audio", "2026-12-04 16:36", "12 items", lr_click, NULL);
    gfx_row_icon(r_dir, NULL, GFX_C_INFO, false);
    gfx_row_action(r_dir, NULL, act_click, NULL);
    lv_obj_t *r_chk = gfx_list_row(list, LV_SYMBOL_FILE, "field-survey-north-ridge-all-stations-final-v3.csv",
                                   "2026-12-07 14:05", "48 KB", lr_click, NULL);
    gfx_row_icon(r_chk, NULL, GFX_C_OK, false);
    lv_obj_add_state(r_chk, LV_STATE_CHECKED);
    lv_obj_t *r_one = gfx_list_row(list, NULL, "A row with no icon and no second line", NULL, LV_SYMBOL_RIGHT,
                                   lr_click, NULL);
    lv_obj_t *r_set = gfx_list_row(list, "", "Placeholder", "will go", "x", NULL, NULL);
    gfx_list_row_set(r_set, "Camera Bench", "", NULL);          /* new title, no second line, value kept */
    gfx_row_icon(r_set, "", gfx_app_color("Camera Bench"), false);

    lv_obj_t *right = gfx_card(body);
    lv_obj_set_height(right, lv_pct(100));
    lv_obj_set_flex_grow(right, 2);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(right, GFX_GAP, 0);
    gfx_label(right, "Compact rows on a card", GFX_F_LG, GFX_C_ACCENT);
    lv_obj_t *clist = gfx_list(right);
    lv_obj_t *c_mark = gfx_row_button(clist, "Retro Plus", "1.4 MB in 2 parts  " LV_SYMBOL_RIGHT, lr_click, NULL);
    gfx_row_marker(c_mark, gfx_app_color("Retro Plus"));
    lv_obj_t *c_plain = gfx_row_button(clist, "Sentinel Bootloader and settings", "1.0 MB reserved", NULL, NULL);
    gfx_row_marker(c_plain, GFX_C_MUTED);
    lv_obj_t *c_chk = gfx_row_button(clist, "Chosen row", "Saved", lr_click, NULL);
    lv_obj_add_state(c_chk, LV_STATE_CHECKED);
    gfx_row_value_color(c_chk, GFX_C_OK);                       /* a chosen row keeps ACCENT_FG */
    gfx_row_value_color(c_plain, GFX_C_WARN);
    lv_obj_t *ls = lv_list_create(right);
    lv_obj_set_width(ls, lv_pct(100));
    lv_obj_set_height(ls, 160);
    lv_obj_t *lb = lv_list_add_button(ls, LV_SYMBOL_FILE, "lv_list on a card");
    lv_list_add_button(ls, LV_SYMBOL_FILE, "Second entry");

    /* the keyboard ring on the first row, as kbd.c puts it */
    lv_obj_add_style(r_app, &s_ring, LV_STATE_FOCUSED);
    lv_obj_add_state(r_app, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY);
    pump();

    /* sizes: the Library's 84 and the Storage page's 64, 10 apart; full width of the list */
    lv_area_t a1, a2, an, ai, aa, ac, am;
    lv_obj_get_coords(r_app, &a1);
    lv_obj_get_coords(r_new, &a2);
    CHECK(lv_obj_get_height(r_app) == GFX_ROW_H);
    CHECK(lv_obj_get_height(r_one) == GFX_ROW_H);
    CHECK(a2.y1 - a1.y2 - 1 == GFX_ROW_GAP);
    CHECK(lv_obj_get_width(r_app) == lv_obj_get_content_width(list));
    CHECK(lv_obj_get_height(c_mark) == GFX_ROW_H_COMPACT);
    {   /* compact rows 16 apart (the Storage page's), standard rows 10 */
        lv_area_t m1, m2;
        lv_obj_get_coords(c_mark, &m1);
        lv_obj_get_coords(c_plain, &m2);
        CHECK(m2.y1 - m1.y2 - 1 == GFX_ROW_GAP_COMPACT);
    }
    {   /* value colours: green on a row, ACCENT_FG still wins on a chosen row, TEXT on a pressed compact row */
        lv_obj_t *v_app = NULL;
        for (uint32_t i = 0; i < lv_obj_get_child_count(r_app); i++) {
            lv_obj_t *c = lv_obj_get_child(r_app, (int32_t)i);
            if (lv_obj_check_type(c, &lv_label_class) && strcmp(lv_label_get_text(c), "On the Tab5") == 0) v_app = c;
        }
        CHECK(v_app && c_of(lv_obj_get_style_text_color(v_app, LV_PART_MAIN)) == GFX_C_OK);
        CHECK(c_of(lv_obj_get_style_text_color(lv_obj_get_child(c_plain, 1), LV_PART_MAIN)) == GFX_C_WARN);
        CHECK(c_of(lv_obj_get_style_text_color(lv_obj_get_child(c_chk, 1), LV_PART_MAIN)) == GFX_C_ACCENT_FG);
        lv_obj_add_state(c_plain, LV_STATE_PRESSED);
        CHECK(c_of(lv_obj_get_style_text_color(lv_obj_get_child(c_plain, 1), LV_PART_MAIN)) == GFX_C_TEXT);
        lv_obj_remove_state(c_plain, LV_STATE_PRESSED);
        gfx_row_value_color(c_plain, GFX_C_MUTED);
        CHECK(c_of(lv_obj_get_style_text_color(lv_obj_get_child(c_plain, 1), LV_PART_MAIN)) == GFX_C_MUTED);
    }
    CHECK(lv_obj_get_height(lb) == GFX_ROW_H_COMPACT);
    CHECK(lv_obj_get_style_radius(r_app, LV_PART_MAIN) == GFX_RADIUS_ROW);
    CHECK(lv_obj_get_style_radius(c_mark, LV_PART_MAIN) == GFX_RADIUS_ROW);

    /* fills: CARD on the screen, CARD_HI on the card; the chosen row amber */
    CHECK(bg_now(r_app) == GFX_C_CARD);
    CHECK(bg_now(c_mark) == GFX_C_CARD_HI);
    CHECK(bg_now(lb) == GFX_C_CARD_HI);
    CHECK(bg_now(r_chk) == GFX_C_ACCENT);
    CHECK(bg_now(c_chk) == GFX_C_ACCENT);
    CHECK(px_at((a1.x1 + a1.x2) / 2, a1.y1 + 4) == GFX_C_CARD);
    lv_obj_get_coords(c_mark, &ac);
    CHECK(px_at(ac.x2 - 4, (ac.y1 + ac.y2) / 2) == GFX_C_CARD_HI);
    /* a chosen row's second line and value turn ACCENT_FG; an unchosen one's are MUTED */
    lv_obj_t *chk_text = NULL, *app_text = NULL;
    for (uint32_t i = 0; i < lv_obj_get_child_count(r_chk); i++) {
        lv_obj_t *c = lv_obj_get_child(r_chk, i);
        if (lv_obj_get_child_count(c) == 2 && lv_obj_check_type(lv_obj_get_child(c, 1), &lv_label_class)) {
            chk_text = c;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(r_app); i++) {
        lv_obj_t *c = lv_obj_get_child(r_app, i);
        if (lv_obj_get_child_count(c) == 2 && lv_obj_check_type(lv_obj_get_child(c, 1), &lv_label_class)) {
            app_text = c;
        }
    }
    CHECK(chk_text != NULL && app_text != NULL);
    CHECK(text_now(lv_obj_get_child(chk_text, 1)) == GFX_C_ACCENT_FG);
    CHECK(text_now(lv_obj_get_child(chk_text, 0)) == GFX_C_ACCENT_FG);
    CHECK(text_now(lv_obj_get_child(app_text, 1)) == GFX_C_MUTED);
    CHECK(text_now(lv_obj_get_child(app_text, 0)) == GFX_C_TEXT);
    lv_obj_remove_state(r_chk, LV_STATE_CHECKED);
    CHECK(text_now(lv_obj_get_child(chk_text, 1)) == GFX_C_MUTED);
    lv_obj_add_state(r_chk, LV_STATE_CHECKED);

    /* the icon tile: 52 square at the left, the app's colour; the "new" tile CARD_HI with a 3 px edge */
    lv_obj_t *tile = lv_obj_get_child(r_app, 0);
    lv_obj_get_coords(tile, &ai);
    CHECK(lv_obj_get_width(tile) == GFX_ROW_ICON && lv_obj_get_height(tile) == GFX_ROW_ICON);
    CHECK(ai.x1 - a1.x1 == 16);
    CHECK(px_at(ai.x1 + 4, ai.y1 + 26) == gfx_app_color("Retro Plus"));
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(tile, 0)), "RP") == 0);
    lv_obj_t *ntile = lv_obj_get_child(r_new, 0);
    lv_obj_get_coords(ntile, &an);
    CHECK(px_at(an.x1 + 1, an.y1 + 26) == gfx_app_color("Room Sentry"));
    CHECK(px_at(an.x1 + 8, an.y1 + 26) == GFX_C_CARD_HI);
    CHECK(text_now(lv_obj_get_child(ntile, 0)) == GFX_C_TEXT);
    CHECK(text_now(lv_obj_get_child(tile, 0)) == GFX_C_ACCENT_FG);
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(lv_obj_get_child(r_set, 0), 0)), "CB") == 0);
    /* gfx_list_row_set: "" hid the second line, NULL kept the value */
    lv_obj_t *set_text = lv_obj_get_child(r_set, 1);
    CHECK(strncmp(lv_label_get_text(lv_obj_get_child(set_text, 0)), "Camera Bench", 12) == 0);
    CHECK(lv_obj_has_flag(lv_obj_get_child(set_text, 1), LV_OBJ_FLAG_HIDDEN));
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(r_set, 2)), "x") == 0);
    gfx_list_row_set(scr, "not a row", NULL, NULL);             /* ignored */
    CHECK(gfx_row_action(scr, NULL, NULL, NULL) == NULL);

    /* the row action: 52 square at the right end, CARD_HI on a CARD row; its click is its own */
    lv_obj_get_coords(act, &aa);
    CHECK(lv_obj_get_width(act) == GFX_ROW_ICON && lv_obj_get_height(act) == GFX_ROW_ICON);
    CHECK(a1.x2 - aa.x2 == 16);
    CHECK(bg_now(act) == GFX_C_CARD_HI);
    s_lr_clicks = s_act_clicks = 0;
    lv_obj_send_event(act, LV_EVENT_CLICKED, NULL);
    CHECK(s_act_clicks == 1 && s_lr_clicks == 0);
    lv_obj_send_event(r_app, LV_EVENT_CLICKED, NULL);
    CHECK(s_lr_clicks == 1 && s_act_clicks == 1);
    lv_obj_add_state(r_app, LV_STATE_PRESSED);
    CHECK(!lv_obj_has_state(act, LV_STATE_PRESSED));            /* the row does not press its action */
    CHECK(bg_now(r_app) == GFX_C_CARD_HI);
    lv_obj_remove_state(r_app, LV_STATE_PRESSED);

    /* the compact row: the marker 20 px in, the text 58 px in, the children as before (label, value) */
    lv_obj_get_coords(c_mark, &ac);
    lv_obj_get_coords(lv_obj_get_child(c_mark, 0), &am);
    CHECK(am.x1 - ac.x1 == 20 + 22 + GFX_GAP);
    CHECK(px_at(ac.x1 + 20 + 11, (ac.y1 + ac.y2) / 2) == gfx_app_color("Retro Plus"));
    CHECK(px_at(ac.x1 + 10, (ac.y1 + ac.y2) / 2) == GFX_C_CARD_HI);
    CHECK(lv_obj_get_child_count(c_mark) == 2);
    gfx_row_marker(c_mark, gfx_app_color("Retro Plus"));        /* twice: one marker, padding unchanged */
    CHECK(lv_obj_get_style_pad_left(c_mark, LV_PART_MAIN) == 20 + 22 + GFX_GAP);

    /* the ring around the first row is drawn whole: TEXT 3 px above the row, inside the list's room */
    CHECK(px_at((a1.x1 + a1.x2) / 2, a1.y1 - 3) == GFX_C_TEXT);
    CHECK(px_at(a1.x1 - 3, (a1.y1 + a1.y2) / 2) == GFX_C_TEXT);
    save_page();
}

static void page_frame(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);

    /* the header: a status text and three buttons */
    lv_obj_t *actions = NULL;
    lv_obj_t *bar = gfx_topbar(scr, "Network", &actions);
    lv_obj_t *b_scan = gfx_button(actions, "Scan", GFX_BTN_PRIMARY, NULL, NULL);
    lv_obj_t *b_set = gfx_button(actions, "Settings", GFX_BTN_NORMAL, NULL, NULL);
    lv_obj_t *b_ret = gfx_return_button(actions, NULL, NULL);
    lv_obj_t *slot = gfx_topbar_status(bar);
    lv_obj_t *status_txt = gfx_label(slot, "wlan0  192.168.1.20  Connected", GFX_F_MD, GFX_C_MUTED);

    /* the body: columns side by side */
    lv_obj_t *body = gfx_body(scr);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, GFX_GAP, 0);

    lv_obj_t *left = clear(lv_obj_create(body));
    lv_obj_set_height(left, lv_pct(100));
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(left, GFX_GAP, 0);
    lv_obj_t *chips = gfx_chip_row(left);
    static const char *const HOSTS[] = {"Gateway", "DNS", "Printer", "Camera"};
    lv_obj_t *chip[4];
    for (int i = 0; i < 4; i++) {
        chip[i] = gfx_button(chips, HOSTS[i], GFX_BTN_CHIP, NULL, NULL);
    }
    lv_obj_add_state(chip[0], LV_STATE_CHECKED);
    lv_obj_t *list = lv_list_create(left);
    lv_obj_set_width(list, lv_pct(100));
    lv_obj_set_flex_grow(list, 1);
    static const char *const ROWS[] = {"192.168.1.1   router.lan", "192.168.1.20   this device",
                                       "192.168.1.31   printer.lan", "192.168.1.44   camera-porch",
                                       "192.168.1.52   tv-livingroom", "192.168.1.60   nas"};
    for (int i = 0; i < 6; i++) {
        lv_list_add_button(list, NULL, ROWS[i]);
    }
    lv_obj_t *st = gfx_status_line(left);
    gfx_status_set(st, GFX_ST_OK, "Ping finished: 6 hosts up.");

    lv_obj_t *right = clear(lv_obj_create(body));
    lv_obj_set_size(right, 480, lv_pct(100));
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(right, GFX_GAP, 0);
    lv_obj_t *cards[2];
    static const char *const TITLE[] = {"Link", "Traffic"};
    static const char *const TEXT[] = {"1000 Mbit/s, full duplex", "12.4 kB/s down, 1.1 kB/s up"};
    for (int i = 0; i < 2; i++) {
        cards[i] = gfx_card(right);
        lv_obj_set_width(cards[i], lv_pct(100));
        lv_obj_set_flex_grow(cards[i], 1);
        lv_obj_set_flex_flow(cards[i], LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(cards[i], 8, 0);
        gfx_label(cards[i], TITLE[i], GFX_F_LG, GFX_C_TEXT);
        gfx_label(cards[i], TEXT[i], GFX_F_MD, GFX_C_MUTED);
    }
    pump();

    /* the frame, on 1280x720: header 0..72, buttons 16..72, body (24, 88) to (1256, 704) */
    lv_area_t bar_a, body_a, ba;
    area(bar, &bar_a);
    CHECK(bar_a.x1 == 0 && bar_a.y1 == 0 && bar_a.x2 == W - 1 && bar_a.y2 == 71);
    CHECK(GFX_TOP_H == 72 && GFX_MARGIN == 16);
    lv_obj_t *btns[3] = {b_scan, b_set, b_ret};
    for (int i = 0; i < 3; i++) {
        area(btns[i], &ba);
        CHECK(ba.y1 == 16 && ba.y2 == 71);                  /* 16 px from the top, 56 high */
    }
    area(b_ret, &ba);
    CHECK(ba.x2 == W - 1 - GFX_PAD);                        /* the way out ends 24 px from the right */
    lv_area_t ta, sa;
    area(lv_obj_get_child(bar, 0), &ta);
    CHECK(abs((ta.y1 + ta.y2) - (16 + 71)) <= 1);           /* the title is centred on the buttons */
    area(status_txt, &sa);
    CHECK(abs((sa.y1 + sa.y2) - (16 + 71)) <= 1);           /* and so is the status text */

    area(body, &body_a);
    CHECK(body_a.x1 == 24 && body_a.y1 == 88 && body_a.x2 == 1255 && body_a.y2 == 703);
    CHECK(lv_obj_get_width(body) == W - 48 && lv_obj_get_height(body) == H - 88 - 16);
    CHECK(body_a.y1 - (bar_a.y2 + 1) == GFX_MARGIN);        /* header to body: 16 */
    CHECK(H - (body_a.y2 + 1) == GFX_MARGIN);               /* bottom margin: 16, as the top */
    CHECK(!lv_obj_has_flag(body, LV_OBJ_FLAG_SCROLLABLE));
    CHECK(lv_obj_get_style_bg_opa(body, LV_PART_MAIN) == LV_OPA_TRANSP);
    CHECK(lv_obj_get_style_border_width(body, LV_PART_MAIN) == 0);
    CHECK(lv_obj_get_style_pad_left(body, LV_PART_MAIN) == 0 && lv_obj_get_style_pad_top(body, LV_PART_MAIN) == 0 &&
          lv_obj_get_style_pad_right(body, LV_PART_MAIN) == 0 && lv_obj_get_style_pad_bottom(body, LV_PART_MAIN) == 0);
    CHECK(lv_obj_get_parent(body) == scr);

    /* both columns span the body; the last thing in each ends on the bottom line */
    lv_area_t la, ra, ca0, ca1, stl, lst;
    area(left, &la);
    area(right, &ra);
    CHECK(la.x1 == body_a.x1 && ra.x2 == body_a.x2 && ra.x1 == la.x2 + 1 + GFX_GAP);
    CHECK(la.y1 == 88 && la.y2 == 703 && ra.y1 == 88 && ra.y2 == 703);
    area(st, &stl);
    area(cards[0], &ca0);
    area(cards[1], &ca1);
    CHECK(stl.y2 == 703 && ca1.y2 == 703);                  /* status line and last card end together */
    CHECK(ca0.y1 == 88 && ca1.y1 == ca0.y2 + 1 + GFX_GAP);
    CHECK(abs((ca0.y2 - ca0.y1) - (ca1.y2 - ca1.y1)) <= 1); /* stretched equally */
    area(list, &lst);
    CHECK(lst.y2 + 1 + GFX_GAP == stl.y1);                  /* the list fills down to the status line */
    /* since v0.30.0 the list reaches 6 px past the column each side (room for the ring) and its rows end on
     * the column's edges, as gfx_list()'s */
    CHECK(lst.x1 == la.x1 - 6 && lst.x2 == la.x2 + 6 && stl.x1 == la.x1 && stl.x2 == la.x2);
    lv_area_t row0;
    area(lv_obj_get_child(list, 0), &row0);
    CHECK(row0.x1 == la.x1 && row0.x2 == la.x2);

    /* the chip row fills the left column: first chip at its left edge, last at its right, equal widths */
    lv_area_t rowa, c0, c3;
    area(chips, &rowa);
    area(chip[0], &c0);
    area(chip[3], &c3);
    CHECK(rowa.x1 == la.x1 && rowa.x2 == la.x2 && rowa.y1 == la.y1);
    CHECK(c0.x1 == rowa.x1 && c3.x2 == rowa.x2);
    int wmin = 1 << 30, wmax = 0;
    for (int i = 0; i < 4; i++) {
        int w = lv_obj_get_width(chip[i]);
        wmin = w < wmin ? w : wmin;
        wmax = w > wmax ? w : wmax;
        CHECK(lv_obj_get_style_pad_left(chip[i], LV_PART_MAIN) >= 18 && lv_obj_get_style_pad_right(chip[i], LV_PART_MAIN) >= 18);
    }
    CHECK(wmax - wmin <= 1);        /* the odd pixel of an uneven share goes to one chip */
    CHECK(lv_obj_get_height(chips) == GFX_CHIP_H);
    /* the status line: right-aligned text, its right edge is the column's */
    CHECK(lv_obj_get_style_text_align(st, LV_PART_MAIN) == LV_TEXT_ALIGN_RIGHT);

    /* the frame is the same size at the screen's edge margins: 24 left and right, 16 top and bottom */
    CHECK(body_a.x1 == W - 1 - body_a.x2);
    save_page();
}

/* gfx_body follows the size of the screen it gets (a rotated Tab5 is 720x1280). */
static void check_body_rotated(void)
{
    static uint8_t buf[720 * 40 * 4] __attribute__((aligned(64)));
    lv_display_t *d2 = lv_display_create(720, 1280);
    lv_display_set_color_format(d2, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(d2, buf, NULL, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d2, flush_cb);
    lv_display_set_default(d2);
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_t *bar = gfx_topbar(scr, "Rotated", NULL);
    lv_obj_t *body = gfx_body(scr);
    lv_obj_update_layout(scr);
    lv_area_t a, b;
    lv_obj_get_coords(body, &a);
    lv_obj_get_coords(bar, &b);
    CHECK(a.x1 == 24 && a.y1 == 88 && a.x2 == 720 - 24 - 1 && a.y2 == 1280 - 16 - 1);
    CHECK(b.x2 == 719 && b.y2 == 71);
    /* a container that is not the screen: the body fits it */
    lv_obj_t *box = lv_obj_create(scr);
    lv_obj_set_size(box, lv_pct(50), lv_pct(50));
    lv_obj_update_layout(box);
    lv_obj_t *inner = gfx_body(box);
    lv_obj_update_layout(scr);
    CHECK(lv_obj_get_width(inner) == 360 - 48 && lv_obj_get_height(inner) == 640 - 88 - 16);
    lv_obj_delete(scr);
    lv_display_set_default(s_disp);
    lv_display_delete(d2);
}

static void check_chip_row(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *col = lv_obj_create(scr);                     /* a column of known width: 4 chips, 3 gaps of 8 */
    lv_obj_set_size(col, 4 * 100 + 3 * 8, 200);
    lv_obj_set_style_pad_all(col, 0, 0);
    lv_obj_set_style_border_width(col, 0, 0);
    lv_obj_t *row = gfx_chip_row(col);
    lv_obj_t *c[4];
    static const char *const T[] = {"1 min", "5 min", "15 min", "1 hour"};
    for (int i = 0; i < 4; i++) {
        c[i] = gfx_button(row, T[i], GFX_BTN_CHIP, NULL, NULL);
    }
    lv_obj_t *own = lv_button_create(row);                  /* an app's own button, restyled later: keeps the grow */
    lv_obj_t *own_label = lv_label_create(own);
    lv_label_set_text(own_label, "Own");
    gfx_style_button(own, GFX_BTN_CHIP);
    lv_obj_t *plain_chip = lv_obj_create(row);              /* any child shares the row */
    lv_obj_update_layout(scr);
    CHECK(lv_obj_get_style_flex_grow(own, LV_PART_MAIN) == 1);
    CHECK(lv_obj_get_style_flex_grow(lv_obj_get_child(c[0], 0), LV_PART_MAIN) == 0);    /* a chip's own label: not a child of the row */
    CHECK(lv_obj_get_style_flex_grow(plain_chip, LV_PART_MAIN) == 1);
    CHECK(lv_obj_get_width(row) == lv_obj_get_width(col));
    CHECK(lv_obj_get_style_pad_column(row, LV_PART_MAIN) == 8);
    CHECK(lv_obj_get_style_bg_opa(row, LV_PART_MAIN) == LV_OPA_TRANSP);
    CHECK(lv_obj_get_style_flex_flow(row, LV_PART_MAIN) == LV_FLEX_FLOW_ROW);
    for (int i = 0; i < 4; i++) {
        CHECK(lv_obj_get_style_flex_grow(c[i], LV_PART_MAIN) == 1);
        CHECK(lv_obj_get_style_pad_left(c[i], LV_PART_MAIN) >= 18);
        CHECK(lv_obj_get_style_pad_right(c[i], LV_PART_MAIN) >= 18);
    }
    /* six children share 432 px: (432 - 5 * 8) / 6 = 65.33; every chip within a pixel of the others */
    int wmin = 1 << 30, wmax = 0;
    lv_obj_t *kids[6] = {c[0], c[1], c[2], c[3], own, plain_chip};
    for (int i = 0; i < 6; i++) {
        int w = lv_obj_get_width(kids[i]);
        wmin = w < wmin ? w : wmin;
        wmax = w > wmax ? w : wmax;
    }
    CHECK(wmax - wmin <= 1);
    CHECK(wmin >= 64);
    lv_area_t first_a, last_a, row_a;
    lv_obj_get_coords(c[0], &first_a);
    lv_obj_get_coords(plain_chip, &last_a);
    lv_obj_get_coords(row, &row_a);
    CHECK(first_a.x1 == row_a.x1 && last_a.x2 == row_a.x2);     /* the row is filled to its edges */
    lv_obj_delete(col);

    /* any width, any count: the chips fill the row to both edges and differ by at most a pixel */
    for (int n = 2; n <= 6; n++) {
        for (int cw = 400; cw < 413; cw++) {
            lv_obj_t *cl = lv_obj_create(scr);
            lv_obj_set_size(cl, cw, 100);
            lv_obj_set_style_pad_all(cl, 0, 0);
            lv_obj_set_style_border_width(cl, 0, 0);
            lv_obj_t *rw = gfx_chip_row(cl);
            lv_obj_t *k[6];
            for (int i = 0; i < n; i++) {
                k[i] = gfx_button(rw, T[i % 4], GFX_BTN_CHIP, NULL, NULL);
            }
            lv_obj_update_layout(scr);
            lv_area_t r0, k0, kn;
            lv_obj_get_coords(rw, &r0);
            lv_obj_get_coords(k[0], &k0);
            lv_obj_get_coords(k[n - 1], &kn);
            int lo = 1 << 30, hi = 0;
            for (int i = 0; i < n; i++) {
                int w = lv_obj_get_width(k[i]);
                lo = w < lo ? w : lo;
                hi = w > hi ? w : hi;
            }
            CHECK(k0.x1 == r0.x1 && kn.x2 == r0.x2 && hi - lo <= 1);
            lv_obj_delete(cl);
        }
    }

    /* four chips in 4 * 100 + 3 * 8: exactly 100 each */
    col = lv_obj_create(scr);
    lv_obj_set_size(col, 4 * 100 + 3 * 8, 200);
    lv_obj_set_style_pad_all(col, 0, 0);
    lv_obj_set_style_border_width(col, 0, 0);
    row = gfx_chip_row(col);
    for (int i = 0; i < 4; i++) {
        c[i] = gfx_button(row, T[i], GFX_BTN_CHIP, NULL, NULL);
    }
    lv_obj_update_layout(scr);
    for (int i = 0; i < 4; i++) {
        CHECK(lv_obj_get_width(c[i]) == 100);
    }
    lv_obj_delete(col);
}

static void check_button_padding(void)
{
    lv_obj_t *scr = lv_screen_active();
    static const gfx_btn_kind_t KINDS[] = {GFX_BTN_NORMAL, GFX_BTN_PRIMARY, GFX_BTN_DANGER, GFX_BTN_GHOST, GFX_BTN_CHIP};
    for (int i = 0; i < 5; i++) {
        lv_obj_t *b = gfx_button(scr, "Text", KINDS[i], NULL, NULL);
        lv_obj_t *own = lv_button_create(scr);
        gfx_style_button(own, KINDS[i]);
        CHECK(lv_obj_get_style_pad_left(b, LV_PART_MAIN) >= 18 && lv_obj_get_style_pad_right(b, LV_PART_MAIN) >= 18);
        CHECK(lv_obj_get_style_pad_left(own, LV_PART_MAIN) >= 18 && lv_obj_get_style_pad_right(own, LV_PART_MAIN) >= 18);
        lv_obj_delete(b);
        lv_obj_delete(own);
    }
}

static void check_status_line(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *card = gfx_card(scr);
    lv_obj_set_width(card, 400);
    lv_obj_t *l = gfx_status_line(card);
    CHECK(lv_obj_check_type(l, &lv_label_class));
    CHECK(lv_label_get_long_mode(l) == LV_LABEL_LONG_DOT);
    CHECK(lv_obj_get_style_text_font(l, LV_PART_MAIN) == GFX_F_SM);
    CHECK(lv_obj_get_style_text_align(l, LV_PART_MAIN) == LV_TEXT_ALIGN_RIGHT);
    CHECK(c_of(lv_obj_get_style_text_color(l, LV_PART_MAIN)) == GFX_C_MUTED);
    CHECK(strcmp(lv_label_get_text(l), "") == 0);
    static const struct { gfx_status_kind_t k; uint32_t c; } K[] = {
        {GFX_ST_MUTED, GFX_C_MUTED}, {GFX_ST_OK, GFX_C_OK}, {GFX_ST_WARN, GFX_C_WARN},
        {GFX_ST_INFO, GFX_C_INFO}, {GFX_ST_BAD, GFX_C_BAD},
    };
    lv_obj_update_layout(scr);
    for (int i = 0; i < 5; i++) {
        gfx_status_set(l, K[i].k, "24 items");
        lv_obj_update_layout(scr);
        CHECK(c_of(lv_obj_get_style_text_color(l, LV_PART_MAIN)) == K[i].c);
        CHECK(strcmp(lv_label_get_text(l), "24 items") == 0);
    }
    /* on CARD and on BG every kind passes 4.5:1 (BAD on CARD_HI would not: it is never used there) */
    for (int i = 0; i < 5; i++) {
        CHECK(contrast(K[i].c, GFX_C_CARD) >= 4.5);
        CHECK(contrast(K[i].c, GFX_C_BG) >= 4.5);
    }
    gfx_status_set(l, GFX_ST_MUTED, NULL);
    CHECK(strcmp(lv_label_get_text(l), "") == 0);
    gfx_status_set(NULL, GFX_ST_OK, "ignored");             /* no crash */

    /* one line, right-aligned in the card's width, "..." when too long */
    gfx_status_set(l, GFX_ST_OK, "Ping finished.");
    lv_obj_update_layout(scr);
    CHECK(lv_obj_get_height(l) == lv_font_get_line_height(GFX_F_SM));
    CHECK(lv_obj_get_width(l) == lv_obj_get_content_width(card));
    gfx_status_set(l, GFX_ST_WARN,
                   "A message far too long for a card four hundred pixels wide, so it must end in dots, not wrap");
    lv_obj_update_layout(scr);
    CHECK(lv_obj_get_height(l) == lv_font_get_line_height(GFX_F_SM));
    CHECK(lv_obj_get_width(l) == lv_obj_get_content_width(card));
    /* an app that changes the font keeps one line of it */
    lv_obj_set_style_text_font(l, GFX_F_MD, 0);
    lv_obj_update_layout(scr);
    CHECK(lv_obj_get_height(l) == lv_font_get_line_height(GFX_F_MD));
    lv_obj_delete(card);
}

/* ------------------------------------------------------------------ gfx_return_button() */

static void on_mine(lv_event_t *e)
{
    (*(int *)lv_event_get_user_data(e))++;
}

/* The LV_EVENT_CLICKED callbacks of `o`: how many, and the first one's function and user data. */
static int clicked_cbs(lv_obj_t *o, lv_event_cb_t *cb, void **user)
{
    int n = 0;
    for (uint32_t i = 0; i < lv_obj_get_event_count(o); i++) {
        lv_event_dsc_t *d = lv_obj_get_event_dsc(o, i);
        if ((d->filter & ~(uint32_t)LV_EVENT_PREPROCESS) == LV_EVENT_CLICKED && n++ == 0) {
            *cb = lv_event_dsc_get_cb(d);
            *user = lv_event_dsc_get_user_data(d);
        }
    }
    return n;
}

static void check_return_button(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_t *actions = NULL;
    lv_obj_t *bar = gfx_topbar(scr, "Files", &actions);
    lv_obj_t *normal = gfx_button(actions, "Refresh", GFX_BTN_NORMAL, NULL, NULL);

    /* no callback given: label child 0, a NORMAL button, marked for Esc, last in the row */
    s_escape = NULL;
    lv_obj_t *b = gfx_return_button(actions, NULL, NULL);
    lv_obj_update_layout(scr);
    CHECK(lv_obj_check_type(b, &lv_button_class) && lv_obj_get_parent(b) == actions);
    CHECK(lv_obj_get_index(b) == (int32_t)lv_obj_get_child_count(actions) - 1);
    CHECK(lv_obj_get_child_count(b) == 1);
    lv_obj_t *l = lv_obj_get_child(b, 0);
    CHECK(lv_obj_check_type(l, &lv_label_class));
    CHECK(strcmp(lv_label_get_text(l), LV_SYMBOL_HOME "  Return to Sentinel") == 0);
    CHECK(strcmp(lv_label_get_text(l), "\xEF\x80\x95  Return to Sentinel") == 0);  /* U+F015, the house */
    CHECK(s_escape == b);
    /* the styles of a gfx_button() of kind NORMAL, in the same order: it looks like the header's other buttons */
    CHECK(b->style_cnt == normal->style_cnt);
    for (uint32_t i = 0; i < b->style_cnt && i < normal->style_cnt; i++) {
        CHECK(b->styles[i].style == normal->styles[i].style && b->styles[i].selector == normal->styles[i].selector);
    }
    CHECK(bg_now(b) == GFX_C_CARD_HI && text_now(l) == GFX_C_TEXT);
    lv_obj_add_state(b, LV_STATE_PRESSED);
    CHECK(bg_now(b) == GFX_C_LINE);
    lv_obj_remove_state(b, LV_STATE_PRESSED);
    CHECK(lv_obj_get_height(b) >= GFX_BTN_H);
    CHECK(lv_obj_get_style_radius(b, LV_PART_MAIN) == GFX_RADIUS);
    CHECK(lv_obj_get_style_pad_left(b, LV_PART_MAIN) == GFX_BTN_PAD_X && lv_obj_get_style_pad_right(b, LV_PART_MAIN) == GFX_BTN_PAD_X);
    CHECK(lv_obj_get_style_text_font(l, LV_PART_MAIN) == GFX_F_MD);
    CHECK(lv_obj_get_height(l) == lv_font_get_line_height(GFX_F_MD));     /* one line, whole */
    lv_font_glyph_dsc_t g;
    CHECK(lv_font_get_glyph_dsc(GFX_F_MD, &g, 0xF015, ' ') && g.box_w > 0 && g.box_h > 0);
    /* its one CLICKED callback is the default, with no user data, and it returns to the launcher */
    int mine = 0;
    lv_event_cb_t def = NULL;
    void *user = &mine;
    CHECK(clicked_cbs(b, &def, &user) == 1);
    CHECK(def != NULL && def != on_mine && user == NULL);
    s_returns = 0;
    if (def != NULL) {
        s_armed = true;
        if (setjmp(s_left) == 0) {
            lv_event_t e = {0};
            def(&e);
            s_armed = false;
            CHECK(0);               /* not reached: sapp_return_to_launcher() does not return */
        }
    }
    CHECK(s_returns == 1 && !s_armed);

    /* the app's own callback: in place of the default, with the app's user data */
    s_escape = NULL;
    lv_obj_t *b2 = gfx_return_button(actions, on_mine, &mine);
    lv_event_cb_t cb = NULL;
    CHECK(clicked_cbs(b2, &cb, &user) == 1);
    CHECK(cb == on_mine && user == &mine);
    CHECK(s_escape == b2);
    s_returns = 0;
    lv_obj_send_event(b2, LV_EVENT_CLICKED, NULL);
    CHECK(mine == 1 && s_returns == 0);
    CHECK(strcmp(lv_label_get_text(lv_obj_get_child(b2, 0)), LV_SYMBOL_HOME "  Return to Sentinel") == 0);
    /* user data without a callback goes nowhere: the default gets none */
    lv_obj_t *b3 = gfx_return_button(actions, NULL, &mine);
    CHECK(clicked_cbs(b3, &cb, &user) == 1 && cb == def && user == NULL);
    lv_obj_delete(bar);
}

/* ------------------------------------------------------------------ the launcher's colour for a name */

/* The launcher's ui_color_for() (sentinel-bootloader firmware/main/ui.c), written out again here. */
static uint32_t launcher_color_for(const char *name)
{
    static const uint32_t pal[] = {0x4C9AFF, 0x3FCF8E, 0xF5A524, 0xE5679B, 0x9D7BFF, 0x38C6D9, 0xF2765A, 0x8BC34A};
    uint32_t h = 2166136261u;
    for (const char *p = name; p && *p; p++) {
        h = (h ^ (uint8_t)*p) * 16777619u;
    }
    return pal[h % 8];
}

static void check_app_color(void)
{
    static const char *names[] = {"GNSS Time", "Files", "Camera", "Radio", "Screen mirror", "", "a", "Sentinel KVM"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        CHECK(gfx_app_color(names[i]) == launcher_color_for(names[i]));
    }
    /* FNV-1a 32 of "a" is 0xE40C292C; its low three bits pick the palette entry. */
    CHECK(gfx_app_color("a") == 0xF5A524 || (0xE40C292Cu % 8) != 2);
    CHECK(gfx_app_color("a") == launcher_color_for("a"));
    CHECK(gfx_app_color(NULL) == launcher_color_for(NULL));
}

/* ------------------------------------------------------------------ main */

/* ------------------------------------------------------------------ the web pages' tokens */

static const struct { const char *name; uint32_t gfx; } web_tokens[] = {
    {"bg", GFX_C_BG}, {"rail", GFX_C_RAIL}, {"card", GFX_C_CARD}, {"card-hi", GFX_C_CARD_HI},
    {"line", GFX_C_LINE}, {"edge", GFX_C_EDGE}, {"text", GFX_C_TEXT}, {"muted", GFX_C_MUTED},
    {"accent", GFX_C_ACCENT}, {"accent-pr", GFX_C_ACCENT_PR}, {"accent-fg", GFX_C_ACCENT_FG},
    {"ok", GFX_C_OK}, {"bad", GFX_C_BAD}, {"warn", GFX_C_WARN}, {"info", GFX_C_INFO},
};
#define NWEB (sizeof web_tokens / sizeof web_tokens[0])

/* Read every "--name:#RRGGBB" of `css`: how many there are, the value of each in `got` (one slot a
 * token of the table, -1 while not seen, -2 when seen twice), and the number of hex colours in all. */
static void web_parse(const char *css, long got[NWEB], int *pairs, int *hashes)
{
    *pairs = 0;
    *hashes = 0;
    for (size_t i = 0; i < NWEB; i++) {
        got[i] = -1;
    }
    for (const char *p = css; *p; p++) {
        if (*p == '#') {                /* a colour: # and 3 to 8 hex digits (an id like #pages is not) */
            const char *h = p + 1;
            while (isxdigit((unsigned char)*h)) {
                h++;
            }
            if (h - p - 1 >= 3 && h - p - 1 <= 8 && !isalnum((unsigned char)*h)) {
                (*hashes)++;
            }
        }
        if (p[0] != '-' || p[1] != '-') {
            continue;
        }
        const char *n = p + 2, *e = n;
        while ((*e >= 'a' && *e <= 'z') || *e == '-') {
            e++;
        }
        if (e == n || e[0] != ':' || e[1] != '#') {
            continue;
        }
        char hex[8] = {0};
        memcpy(hex, e + 2, 6);
        char *end;
        long v = strtol(hex, &end, 16);
        if (*end) {
            continue;
        }
        (*pairs)++;
        for (size_t i = 0; i < NWEB; i++) {
            if (strlen(web_tokens[i].name) == (size_t)(e - n) && !strncmp(web_tokens[i].name, n, (size_t)(e - n))) {
                got[i] = got[i] == -1 ? v : -2;     /* -2: twice */
            }
        }
    }
}

static void web_check_tokens(const char *what, const char *css)
{
    long got[NWEB];
    int pairs, hashes;
    web_parse(css, got, &pairs, &hashes);
    for (size_t i = 0; i < NWEB; i++) {
        if (got[i] != (long)web_tokens[i].gfx) {
            printf("%s: --%s is %ld, GFX is %u\n", what, web_tokens[i].name, got[i], (unsigned)web_tokens[i].gfx);
        }
        CHECK(got[i] == (long)web_tokens[i].gfx);
    }
    CHECK(pairs == (int)NWEB);          /* no token the table does not know */
    CHECK(hashes == (int)NWEB);         /* and no colour written outside the tokens */
}

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("cannot open %s\n", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        b = NULL;
    }
    if (b) {
        b[n] = 0;
    }
    fclose(f);
    return b;
}

static void check_web(void)
{
    CHECK(sizeof(SN_WEB_CSS) < 4096);
    CHECK(strstr(SN_WEB_CSS, ":root{color-scheme:dark;") != NULL);
    CHECK(strchr(SN_WEB_CSS, '"') == NULL && strchr(SN_WEB_CSS, '\\') == NULL);    /* pasteable into a C string */
    web_check_tokens("SN_WEB_CSS", SN_WEB_CSS);

    char *app = slurp(WEB_REMOTE_CSS);
    CHECK(app != NULL);
    if (app) {
        web_check_tokens("sapp_remote/page/app.css", app);
        CHECK(strstr(app, SN_WEB_CSS) != NULL);         /* the shared rules, unchanged */
        free(app);
    }

    char *page = slurp(WEB_MIRROR_HTML);
    CHECK(page != NULL);
    if (page) {
        char *a = strstr(page, "<style>");
        char *b = strstr(page, "</style>");
        CHECK(a != NULL && b != NULL && a < b);
        if (a && b && a < b) {
            *b = 0;
            web_check_tokens("sapp_mirror/page.html", a + 7);
            CHECK(strstr(a + 7, SN_WEB_CSS) != NULL);
        }
        free(page);
    }
}

int main(void)
{
    crc_init();
    ring_init();
    s_img = malloc((size_t)NPAGES * W * H * 3);
    if (!s_img) {
        return 2;
    }

    lv_init();
    s_disp = lv_display_create(W, H);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(s_disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(s_disp, flush_cb);

    /* Before the theme: LVGL's light default, which the Sentinel theme replaces. */
    CHECK(lum(c_of(lv_obj_get_style_bg_color(lv_screen_active(), LV_PART_MAIN))) > 0.5);

    gfx_theme_apply(s_disp);
    gfx_theme_apply(s_disp);            /* again: no second style init, nothing leaked */
    gfx_theme_apply(NULL);              /* the default display is this one */

    /* The screen that existed before the theme, and the layers. */
    lv_obj_t *scr = lv_screen_active();
    CHECK(c_of(lv_obj_get_style_bg_color(scr, LV_PART_MAIN)) == GFX_C_BG);
    CHECK(lv_obj_get_style_bg_opa(scr, LV_PART_MAIN) == LV_OPA_COVER);
    CHECK(c_of(lv_obj_get_style_text_color(scr, LV_PART_MAIN)) == GFX_C_TEXT);
    CHECK(lv_obj_get_style_bg_opa(lv_layer_top(), LV_PART_MAIN) == LV_OPA_TRANSP);
    CHECK(lv_obj_get_style_bg_opa(lv_layer_sys(), LV_PART_MAIN) == LV_OPA_TRANSP);
    CHECK(lv_obj_get_style_bg_opa(lv_layer_bottom(), LV_PART_MAIN) == LV_OPA_TRANSP);
    /* A screen made later is themed too. */
    lv_obj_t *scr2 = lv_obj_create(NULL);
    CHECK(c_of(lv_obj_get_style_bg_color(scr2, LV_PART_MAIN)) == GFX_C_BG);
    lv_obj_delete(scr2);

    check_contrast();
    check_app_color();
    check_web();

    page_buttons();
    page_inputs();
    page_bars();
    page_containers();
    page_dialog();
    page_misc();
    page_followup();
    page_disabled();
    check_chip_row();
    check_button_padding();
    check_status_line();
    check_return_button();
    check_body_rotated();
    check_initials();
    page_lists();
    page_frame();
    CHECK(s_npage == NPAGES);

    write_gallery("");
    const char *dir = getenv("THEME_GALLERY_DIR");
    if (dir && dir[0]) {
        write_gallery(dir);
    }

    lv_deinit();
    free(s_img);
    return DONE();
}
