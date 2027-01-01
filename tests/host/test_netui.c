/*
 * The shared Wi-Fi screen (sapp_netui, netui_wifi.c) with the keyboard, on LVGL 9.4.0 built for the PC.
 *
 * netui_wifi.c and kbd.c are both included, to reach their static state. sapp_net is faked, and the screen's
 * worker task runs when the test calls run_worker(). Keys go through kbd.c's own read_cb, taps through a
 * pointer input device, on a 1280x720 screen and on a 720x1280 one.
 */
#include <stdarg.h>
#include <unistd.h>
#include "t.h"
#include "sapp.h"
#include "../../sapp_gfx/kbd.c"
#include "../../sapp_netui/netui_wifi.c"

/* ---- what kbd.c calls outside LVGL and theme.c (as test_kbd_sync.c) ---- */
int64_t esp_timer_get_time(void) { return 0; }
static bool s_t_present;
bool board_kbd_present(void) { return s_t_present; }
esp_err_t board_kbd_start(void) { return ESP_OK; }
static board_kbd_event_t s_q[64], s_hist[8];
static unsigned s_qh, s_qt;
static int s_nhist;
bool board_kbd_get(board_kbd_event_t *ev)
{
    if (s_qh == s_qt) {
        return false;
    }
    *ev = s_q[s_qh++ % 64];
    return true;
}
void board_kbd_inject(const board_kbd_event_t *ev) { (void)ev; }
int board_kbd_scan(uint8_t *found, int max) { (void)found; (void)max; return 0; }
int board_kbd_regs(uint8_t sys[4], uint8_t mode[2], uint8_t hid[2])
{
    memset(sys, 0, 4);
    memset(mode, 0, 2);
    hid[0] = 0;
    hid[1] = 0x17;                          /* a 't' held down */
    return 0;
}
uint8_t board_kbd_version(void) { return 0; }
uint8_t board_kbd_mode_found(void) { return 0; }
uint32_t board_kbd_connects(void) { return 0; }
uint32_t board_kbd_events(void) { return 0; }
int board_kbd_history(board_kbd_event_t *out, uint32_t *age_ms, int max)
{
    int n = s_nhist < max ? s_nhist : max;
    for (int i = 0; i < n; i++) {
        out[i] = s_hist[i];
        age_ms[i] = 0;
    }
    return n;
}
void console_register(const char *name, const char *help, console_fn_t fn) { (void)name; (void)help; (void)fn; }
static char s_console[2048];
static void say(const char *fmt, va_list ap)
{
    size_t n = strlen(s_console);
    vsnprintf(s_console + n, sizeof(s_console) - n, fmt, ap);
    n = strlen(s_console);
    snprintf(s_console + n, sizeof(s_console) - n, "\n");
}
void console_ok(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say(fmt, ap); va_end(ap); }
void console_err(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say(fmt, ap); va_end(ap); }
void console_line(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say(fmt, ap); va_end(ap); }
void gfx_lock(void) {}
void gfx_unlock(void) {}
void gfx_set_rotation(int quarter_turns) { (void)quarter_turns; }
int gfx_rotation(void) { return 0; }
void sapp_return_to_launcher(void) { _exit(3); }

/* ---- sapp_net ---- */
static net_ap_t s_air[8];
static int s_nair;
int net_scan(net_ap_t *out, int max)
{
    int n = s_nair < max ? s_nair : max;
    if (n > 0) {
        memcpy(out, s_air, (size_t)n * sizeof(*out));
    }
    return n;
}
static char s_joined_pass[65];
/* A network whose password is known: the dialog did not ask for it. */
static char s_saved_join[33];
esp_err_t net_connect_saved(const char *ssid, int timeout_ms)
{
    (void)timeout_ms;
    snprintf(s_saved_join, sizeof(s_saved_join), "%s", ssid);
    return ESP_OK;
}

esp_err_t net_connect(const char *ssid, const char *pass, int timeout_ms)
{
    (void)ssid;
    (void)timeout_ms;
    strlcpy(s_joined_pass, pass, sizeof(s_joined_pass));
    return ESP_FAIL;
}
void net_forget(void) {}
net_state_t net_state(void) { return (net_state_t)1; }
static const char *s_ssid = "";
const char *net_ssid(void) { return s_ssid; }
void net_ip(char out[16]) { out[0] = 0; }
void net_wifi_ip(char out[16]) { out[0] = 0; }
static const char *s_addr_note = "";
void net_wifi_addr_note(char *out, size_t len) { snprintf(out, len, "%s", s_addr_note); }
static const char *s_time_note = "";
void net_time_note(char *out, size_t len) { snprintf(out, len, "%s", s_time_note); }
bool net_wifi_link(net_wifi_link_t *out) { (void)out; return false; }
const char *net_wifi_band(uint8_t channel) { return channel > 14 ? "5 GHz" : "2.4 GHz"; }
const char *net_wifi_phy_name(uint8_t wifi_gen) { (void)wifi_gen; return "802.11ax"; }
net_c5_state_t net_c5_state(void) { return NET_C5_READY; }
const char *net_c5_state_text(net_c5_state_t s) { (void)s; return "The C5 is ready."; }
static net_pick_t s_saved_pick;             /* what the settings hold for s_ssid */
static esp_err_t s_pick_err;
net_pick_t net_wifi_pick(const char *ssid) { (void)ssid; return s_saved_pick; }
esp_err_t net_wifi_set_pick(const char *ssid, net_pick_t pick)
{
    (void)ssid;
    if (s_pick_err == ESP_OK) {
        s_saved_pick = pick;
    }
    return s_pick_err;
}

/* ---- the worker task ---- */
static TaskFunction_t s_task;
static void *s_task_arg;
BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, unsigned stack, void *arg, unsigned prio, void *handle)
{
    (void)name;
    (void)stack;
    (void)prio;
    (void)handle;
    s_task = fn;
    s_task_arg = arg;
    return pdPASS;
}
static void run_worker(void)
{
    TaskFunction_t fn = s_task;
    s_task = NULL;
    CHECK(fn != NULL);
    if (fn) {
        fn(s_task_arg);
    }
}

/* ---- the display and input ---- */
static uint8_t s_fb[1280 * 1280 * 4] __attribute__((aligned(64)));
static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    (void)a;
    (void)px;
    lv_display_flush_ready(d);
}
static struct {
    int32_t x, y;
    bool down;
} s_ptr;
static lv_indev_t *s_ptr_indev;
static void ptr_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point.x = s_ptr.x;
    data->point.y = s_ptr.y;
    data->state = s_ptr.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
static void tap(lv_obj_t *o)
{
    lv_obj_update_layout(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    s_ptr.x = (a.x1 + a.x2) / 2;
    s_ptr.y = (a.y1 + a.y2) / 2;
    s_ptr.down = true;
    lv_indev_read(s_ptr_indev);
    s_ptr.down = false;
    lv_indev_read(s_ptr_indev);
}
static void key_mod(uint8_t code, uint8_t mod)
{
    s_q[s_qt++ % 64] = (board_kbd_event_t){.modifier = mod, .keycode = code};
    s_q[s_qt++ % 64] = (board_kbd_event_t){.modifier = 0, .keycode = 0};
    if (s_nhist < 8) {
        s_hist[s_nhist++] = (board_kbd_event_t){.modifier = mod, .keycode = code};
    }
    for (int i = 0; i < 4; i++) {
        lv_indev_read(s_indev);
    }
    tick(NULL);
}
static void key(uint8_t code) { key_mod(code, 0); }
static lv_obj_t *focused(void) { return lv_group_get_focused(s_group); }

/* ---- the screen ---- */
static const net_ap_t AP_A = {.ssid = "alpha", .rssi = -40, .channel = 1, .secure = true};
static const net_ap_t AP_B = {.ssid = "beta", .rssi = -50, .channel = 6, .secure = true};
static const net_ap_t AP_C = {.ssid = "gamma", .rssi = -60, .channel = 36, .secure = true};

static void air(const net_ap_t *a, const net_ap_t *b, const net_ap_t *c)
{
    const net_ap_t *in[] = {a, b, c};
    s_nair = 0;
    for (int i = 0; i < 3; i++) {
        if (in[i]) {
            s_air[s_nair++] = *in[i];
        }
    }
}

/* The screen open with the first scan done and the keyboard attached. */
static void open_screen(void)
{
    air(&AP_A, &AP_B, &AP_C);
    netui_wifi_open(NULL);
    run_worker();
    s_t_present = true;
    tick(NULL);
}

static lv_obj_t *row(int i) { return lv_obj_get_child(s_list, i); }

static const char *row_ssid(lv_obj_t *o)
{
    return o && lv_obj_get_parent(o) == s_list ? lv_label_get_text(lv_obj_get_child(o, 0)) : "";
}

/* Scan, the answer, and kbd.c's next tick. The focus may be anywhere when the answer comes. */
static void rescan(void)
{
    on_scan(NULL);
    run_worker();
    tick(NULL);
}

static bool is_scan_button(lv_obj_t *o)
{
    return o && lv_obj_check_type(o, &lv_button_class) &&
           strstr(lv_label_get_text(lv_obj_get_child(o, 0)), "Scan") != NULL;
}

static void check_rows_in_group(int n)
{
    CHECK((int)lv_obj_get_child_count(s_list) == n + 1);     /* and "Other network..." */
    for (int i = 0; i < n; i++) {
        CHECK(lv_obj_get_group(row(i)) == s_group);
    }
}

/* Issue 128 (point 2): the focus stays on the same network over a scan, else on Scan. */
static void test_scan_keeps_network(void)
{
    open_screen();
    lv_group_focus_obj(row(1));
    CHECK(!strcmp(row_ssid(focused()), "beta"));
    air(&AP_C, &AP_A, &AP_B);
    rescan();
    CHECK(!strcmp(row_ssid(focused()), "beta"));
    check_rows_in_group(3);
    air(&AP_A, &AP_C, NULL);
    rescan();
    CHECK(is_scan_button(focused()));
    check_rows_in_group(2);
    lv_group_focus_obj(row(0));
    air(NULL, NULL, NULL);
    rescan();
    CHECK(is_scan_button(focused()));
}

/* The focus elsewhere stays there, and the rows made anew are still Tab stops. */
static void test_scan_leaves_other_focus(void)
{
    open_screen();
    lv_group_focus_obj(s_radio[0] ? s_radio[0] : focused());
    lv_obj_t *was = focused();
    rescan();
    rescan();
    CHECK(focused() == was);
    check_rows_in_group(3);
}

/* ---- issue 132: the join dialog's password */

static lv_obj_t *find_button(lv_obj_t *o, const char *text)
{
    if (lv_obj_check_type(o, &lv_button_class) && lv_obj_get_child_count(o) > 0 &&
        lv_obj_check_type(lv_obj_get_child(o, 0), &lv_label_class) &&
        !strcmp(lv_label_get_text(lv_obj_get_child(o, 0)), text)) {
        return o;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *b = find_button(lv_obj_get_child(o, (int32_t)i), text);
        if (b) {
            return b;
        }
    }
    return NULL;
}

static const char *kbd_cmd(const char *sub)
{
    char cmd[] = "kbd", arg[8];
    snprintf(arg, sizeof(arg), "%s", sub);
    char *argv[] = {cmd, arg};
    s_console[0] = 0;
    cmd_kbd(sub[0] ? 2 : 1, argv);
    return s_console;
}

/* The dialog for "beta" open, "secretpw" in its field. */
static lv_obj_t *open_join(void)
{
    open_screen();
    lv_group_focus_obj(row(1));
    key(K_ENTER);
    tick(NULL);
    CHECK(s_dlg && s_pw && focused() == s_pw);
    lv_textarea_set_text(s_pw, "secretpw");
    return s_dlg ? find_button(s_dlg, "Show password") : NULL;
}

static void check_status_hides_it(void)
{
    const char *out = kbd_cmd("");
    CHECK(strstr(out, "secretpw") == NULL);
    CHECK(strstr(out, "(password, 8 chars)") != NULL);
    CHECK(strstr(out, "key (hidden") != NULL && strstr(out, "key enter") == NULL);
    CHECK(strstr(kbd_cmd("regs"), "hid 00 17") == NULL);
}

static void test_password_masked_and_shown(void)
{
    lv_obj_t *show = open_join();
    CHECK(lv_textarea_get_password_mode(s_pw));
    check_status_hides_it();
    CHECK(show != NULL);
    if (!show) {
        return;
    }
    key(K_TAB);
    CHECK(focused() == show);
    key(K_ENTER);
    CHECK(!lv_textarea_get_password_mode(s_pw));
    CHECK(focused() == show);
    key_mod(K_TAB, 0x02);                       /* Shift+Tab: back to the field, shown */
    CHECK(focused() == s_pw);
    check_status_hides_it();
    key(K_TAB);
    key(K_ENTER);
    CHECK(lv_textarea_get_password_mode(s_pw));
    key(K_ENTER);                               /* shown again, then closed and opened: masked */
    CHECK(!lv_textarea_get_password_mode(s_pw));
    key(K_ESC);
    CHECK(s_dlg == NULL);
    lv_timer_handler();
    tick(NULL);
    lv_group_focus_obj(row(1));
    key(K_ENTER);
    tick(NULL);
    CHECK(s_pw && lv_textarea_get_password_mode(s_pw));
    lv_obj_t *again = s_dlg ? find_button(s_dlg, "Show password") : NULL;
    CHECK(again && !lv_obj_has_state(again, LV_STATE_CHECKED));
}

/* Arrows: up from the radio choice into the field's row, left and back down; Enter in the field joins. */
static void test_password_arrows_and_join(void)
{
    lv_obj_t *show = open_join();
    if (!show) {
        CHECK(show != NULL);
        return;
    }
    key(K_DOWN);                                /* from the field to what is under it */
    CHECK(focused() != s_pw && focused() != show);
    lv_group_focus_obj(s_dradio[2]);
    key(K_UP);
    CHECK(focused() == show || focused() == s_pw);
    lv_group_focus_obj(show);
    key(K_LEFT);
    CHECK(focused() == s_pw);
    key(K_ENTER);
    CHECK(s_dlg == NULL);
    run_worker();
    CHECK(!strcmp(s_joined_pass, "secretpw"));
}

/* Issue 140: the dialog closed with Esc, Cancel or Join puts the focus back on the network it was opened from (with a
 * key or a tap), or on Scan when that is no longer listed. kbd.c's tick may run before the dialog is deleted. */
static void test_join_closed_focus(void)
{
    open_screen();
    for (int how = 0; how < 4; how++) {
        lv_group_focus_obj(row(1));
        if (how == 3) {
            lv_group_focus_obj(s_forget);       /* a tap does not move the focus */
            tap(row(1));
        } else {
            if (how == 2) {
                key(K_ENTER);                   /* after the tap on Cancel: only shows the ring (issue 151) */
                CHECK(!s_dlg && !strcmp(row_ssid(focused()), "beta"));
            }
            key(K_ENTER);
        }
        tick(NULL);
        CHECK(s_pw && focused() == s_pw);
        if (!s_pw) {
            return;
        }
        if (how == 1) {
            tap(find_button(s_dlg, "Cancel"));
        } else if (how == 2) {
            lv_textarea_set_text(s_pw, "secretpw");
            key(K_ENTER);
        } else {
            key(K_ESC);
        }
        CHECK(s_dlg == NULL);
        tick(NULL);
        CHECK(!strcmp(row_ssid(focused()), "beta"));
        lv_timer_handler();                     /* the dialog is deleted here */
        tick(NULL);
        CHECK(!strcmp(row_ssid(focused()), "beta"));
        if (how == 2) {
            run_worker();
            tick(NULL);
            CHECK(!strcmp(row_ssid(focused()), "beta"));
        }
    }
    key(K_ENTER);
    tick(NULL);
    if (!s_dlg) {
        CHECK(s_dlg != NULL);
        return;
    }
    show_list(s_air, 1);                        /* only "alpha" is left behind the dialog */
    key(K_ESC);
    lv_timer_handler();
    tick(NULL);
    CHECK(is_scan_button(focused()));
}

/* Touch only: closing the dialog focuses nothing. */
static void test_join_closed_touch(void)
{
    air(&AP_A, &AP_B, &AP_C);
    netui_wifi_open(NULL);
    run_worker();
    tap(row(1));
    CHECK(s_dlg != NULL);
    tap(find_button(s_dlg, "Cancel"));
    lv_timer_handler();
    tick(NULL);
    CHECK(s_dlg == NULL && !lv_obj_has_state(row(1), LV_STATE_FOCUSED) && !lv_obj_has_state(s_scan, LV_STATE_FOCUSED));
}

/* Touch only, no keyboard: the field opens the on-screen keyboard, the button toggles and it stays. */
static void test_password_touch(void)
{
    air(&AP_A, &AP_B, &AP_C);
    netui_wifi_open(NULL);
    run_worker();
    lv_obj_update_layout(s_list);
    tap(row(1));
    CHECK(s_pw && lv_textarea_get_password_mode(s_pw));
    lv_obj_t *show = s_dlg ? find_button(s_dlg, "Show password") : NULL;
    CHECK(show != NULL);
    if (!show) {
        return;
    }
    lv_refr_now(NULL);
    tap(s_pw);
    lv_refr_now(NULL);
    CHECK(!lv_obj_has_flag(s_kb, LV_OBJ_FLAG_HIDDEN));
    tap(show);
    CHECK(!lv_textarea_get_password_mode(s_pw));
    CHECK(!lv_obj_has_flag(s_kb, LV_OBJ_FLAG_HIDDEN));
    tap(show);
    CHECK(lv_textarea_get_password_mode(s_pw));
}

/* ui.md: 56 px controls in one row, nothing clipped, above the on-screen keyboard; both orientations. */
static void layout(int32_t w, int32_t h)
{
    lv_display_set_resolution(lv_display_get_default(), w, h);
    lv_obj_set_size(lv_screen_active(), w, h);
    air(&AP_A, &AP_B, &AP_C);
    netui_wifi_open(NULL);
    run_worker();
    dlg_open(&s_aps[1]);
    lv_obj_t *show = find_button(s_dlg, "Show password");
    CHECK(show != NULL);
    if (!show) {
        return;
    }
    lv_obj_remove_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) {
        lv_refr_now(NULL);
    }
    lv_area_t f, b, k, body, label;
    lv_obj_get_coords(s_pw, &f);
    lv_obj_get_coords(show, &b);
    lv_obj_get_coords(s_kb, &k);
    lv_obj_get_coords(gfx_dialog_body(s_dlg), &body);
    lv_obj_get_coords(lv_obj_get_child(show, 0), &label);
    CHECK(lv_area_get_height(&f) >= GFX_BTN_H && lv_area_get_height(&b) >= GFX_BTN_H);
    CHECK(f.y1 == b.y1 && f.y2 == b.y2);                        /* one row, one size */
    CHECK(f.x2 < b.x1 && lv_area_get_width(&f) >= 240);
    CHECK(label.x1 >= b.x1 && label.x2 <= b.x2 && lv_area_get_height(&label) < 40);      /* one line */
    CHECK(f.x1 >= body.x1 + 5 && b.x2 <= body.x2 - 5);          /* room for the focus ring */
    CHECK(f.y1 >= body.y1 + 5 && b.y2 <= body.y2 - 5);
    CHECK(b.y2 < k.y1 && f.x1 >= 0 && b.x2 < w);
}

static void test_password_layout(void)
{
    layout(1280, 720);
    netui_wifi_close();
    lv_timer_handler();
    layout(720, 1280);
    netui_wifi_close();
    lv_timer_handler();
    lv_display_set_resolution(lv_display_get_default(), 1280, 720);
    lv_obj_set_size(lv_screen_active(), 1280, 720);
}

/* Issue 140: the page itself. On its side the card is beside the list, upright above it; both inside the screen, the
 * card's last button whole, and room for at least four rows. */
static void page_layout(int32_t w, int32_t h)
{
    lv_display_set_resolution(lv_display_get_default(), w, h);
    lv_obj_set_size(lv_screen_active(), w, h);
    air(&AP_A, &AP_B, &AP_C);
    netui_wifi_open(NULL);
    run_worker();
    for (int i = 0; i < 3; i++) {
        lv_refr_now(NULL);
    }
    lv_area_t card, forget, list, r, note, status;
    lv_obj_get_coords(lv_obj_get_parent(s_forget), &card);
    lv_obj_get_coords(s_forget, &forget);
    lv_obj_get_coords(s_list, &list);
    lv_obj_get_coords(row(0), &r);
    lv_obj_get_coords(s_note, &note);
    lv_obj_get_coords(s_status, &status);
    CHECK(w > h ? card.x2 < list.x1 : card.y2 < list.y1);
    CHECK(card.x1 >= 0 && card.x2 < w && list.x1 >= 0 && list.x2 < w && status.y2 < h);
    CHECK(forget.y2 < card.y2 && note.y2 < forget.y1 && lv_area_get_height(&forget) >= GFX_BTN_H);
    CHECK(w > h || lv_area_get_height(&card) < 420);            /* no higher than what is in it */
    CHECK(lv_area_get_height(&list) >= 4 * GFX_ROW_H_COMPACT + 3 * GFX_ROW_GAP_COMPACT);
    CHECK(lv_area_get_width(&r) >= 400 && (w > h || lv_area_get_width(&card) > w - 100));
    netui_wifi_close();
    lv_timer_handler();
}

static void test_page_layout(void)
{
    page_layout(1280, 720);
    page_layout(720, 1280);
    lv_display_set_resolution(lv_display_get_default(), 1280, 720);
    lv_obj_set_size(lv_screen_active(), 1280, 720);
}

/* The card's status line after a choice of radio ("Wi-Fi radio: C5.") goes when the choice is changed elsewhere (the
 * console's `wifi radio`), and the chips follow; any other line stays. */
static bool line_is(const char *t) { return !strcmp(lv_label_get_text(s_link_status), t); }
static bool chosen(net_pick_t p)
{
    int n = 0;
    for (int i = 0; i < 3; i++) {
        n += lv_obj_has_state(s_radio[i], LV_STATE_CHECKED);
    }
    return n == 1 && lv_obj_has_state(s_radio[p], LV_STATE_CHECKED);
}
static void test_radio_line(void)
{
    s_ssid = "alpha";
    open_screen();
    CHECK(line_is("") && chosen(NET_PICK_AUTO));
    tap(s_radio[NET_PICK_EXTRA]);
    on_timer(NULL);
    CHECK(line_is("Wi-Fi radio: C5.") && chosen(NET_PICK_EXTRA));
    s_saved_pick = NET_PICK_AUTO;               /* `wifi radio auto` */
    on_timer(NULL);
    CHECK(line_is(""));
    CHECK(chosen(NET_PICK_AUTO));
    tap(s_radio[NET_PICK_C6]);
    s_ssid = "";                                /* `wifi forget` */
    on_timer(NULL);
    CHECK(line_is(""));
    s_ssid = "alpha";
    on_timer(NULL);
    s_pick_err = ESP_FAIL;
    tap(s_radio[NET_PICK_AUTO]);
    s_saved_pick = NET_PICK_EXTRA;
    on_timer(NULL);
    CHECK(line_is("The radio choice was not saved.") && chosen(NET_PICK_EXTRA));
    s_pick_err = ESP_OK;
    tap(s_forget);
    s_saved_pick = NET_PICK_AUTO;
    on_timer(NULL);
    CHECK(line_is("Saved network forgotten."));
    s_ssid = "";
}

/* A network whose password is known joins without a question; the one that hides its name asks for both. */
static void test_saved_and_hidden(void)
{
    s_busy = true;                                      /* no scan at the start */
    netui_wifi_open(NULL);
    s_busy = false;
    net_ap_t ap = AP_A;
    ap.known = true;
    dlg_open(&ap);
    CHECK(s_dlg && !s_pw && !s_dname && s_dsaved);
    on_dlg_join(NULL);
    run_worker();
    CHECK(!s_dlg && !strcmp(s_saved_join, "alpha"));    /* with the password that is known */
    strcpy(s_asked_again, "alpha");                     /* its password has just failed */
    dlg_open(&ap);
    CHECK(s_pw && !s_dname && !s_dsaved);
    s_asked_again[0] = 0;
    dlg_open(NULL);
    CHECK(s_pw && s_dname && !s_dsaved);
    on_dlg_join(NULL);                                  /* no name yet */
    CHECK(s_dlg && !lv_obj_has_flag(s_derr, LV_OBJ_FLAG_HIDDEN));
    lv_textarea_set_text(s_dname, "quiet");
    lv_textarea_set_text(s_pw, "short");
    on_dlg_join(NULL);
    CHECK(s_dlg && !lv_obj_has_flag(s_derr, LV_OBJ_FLAG_HIDDEN));
    lv_textarea_set_text(s_pw, "longenough");
    on_dlg_join(NULL);
    CHECK(!s_dlg && !strcmp(s_dssid, "quiet"));
    s_busy = false;
}

int main(void)
{
    lv_init();
    lv_display_t *disp = lv_display_create(1280, 720);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp, flush_cb);
    gfx_theme_apply(disp);
    s_ptr_indev = lv_indev_create();
    lv_indev_set_type(s_ptr_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_ptr_indev, ptr_read);
    lv_indev_set_display(s_ptr_indev, disp);
    gfx_kbd_init(disp);

    void (*cases[])(void) = {test_scan_keeps_network, test_scan_leaves_other_focus, test_password_masked_and_shown,
                             test_password_arrows_and_join, test_password_touch, test_password_layout,
                             test_join_closed_focus, test_join_closed_touch, test_page_layout,
                             test_radio_line, test_saved_and_hidden};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        netui_wifi_close();
        lv_timer_handler();                     /* the view's deferred deletion */
        lv_obj_clean(lv_layer_top());
        lv_group_remove_all_objs(s_group);
        s_scope = NULL;
        s_ncands = 0;
        s_dirty = true;
        s_page_focus = s_app_focus = s_resume_focus = s_init_focus = NULL;
        s_resuming = false;
        s_focus_lost = false;
        s_t_present = s_connected = false;
        ring_show(true);
        s_qh = s_qt = 0;
        s_nhist = 0;
        s_secret_us = 0;
        cases[i]();
    }
    /* A fixed address that is not in order has its own line, not the one that ends in "...". */
    s_addr_note = "The gateway 10.0.0.1 does not answer.";
    refresh();
    CHECK(strstr(lv_label_get_text(s_link), s_addr_note) && !strstr(lv_label_get_text(s_state), "gateway"));
    s_time_note = "The time server 10.0.0.5 doesn't answer.";
    refresh();
    CHECK(strstr(lv_label_get_text(s_link), s_addr_note) && strstr(lv_label_get_text(s_link), s_time_note));
    s_addr_note = s_time_note = "";
    refresh();
    CHECK(!strstr(lv_label_get_text(s_link), "gateway"));
    return DONE();
}
