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
esp_err_t net_connect(const char *ssid, const char *pass, int timeout_ms)
{
    (void)ssid;
    (void)timeout_ms;
    strlcpy(s_joined_pass, pass, sizeof(s_joined_pass));
    return ESP_FAIL;
}
void net_forget(void) {}
net_state_t net_state(void) { return (net_state_t)1; }
const char *net_ssid(void) { return ""; }
void net_ip(char out[16]) { out[0] = 0; }
void net_wifi_ip(char out[16]) { out[0] = 0; }
bool net_wifi_link(net_wifi_link_t *out) { (void)out; return false; }
const char *net_wifi_band(uint8_t channel) { return channel > 14 ? "5 GHz" : "2.4 GHz"; }
const char *net_wifi_phy_name(uint8_t wifi_gen) { (void)wifi_gen; return "802.11ax"; }
net_c5_state_t net_c5_state(void) { return NET_C5_READY; }
const char *net_c5_state_text(net_c5_state_t s) { (void)s; return "The C5 is ready."; }
net_pick_t net_wifi_pick(const char *ssid) { (void)ssid; return NET_PICK_AUTO; }
esp_err_t net_wifi_set_pick(const char *ssid, net_pick_t pick) { (void)ssid; (void)pick; return ESP_OK; }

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
__attribute__((unused)) static void tap(lv_obj_t *o)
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
__attribute__((unused)) static void key(uint8_t code) { key_mod(code, 0); }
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
    CHECK((int)lv_obj_get_child_count(s_list) == n);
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

    void (*cases[])(void) = {test_scan_keeps_network, test_scan_leaves_other_focus};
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
        s_qh = s_qt = 0;
        s_nhist = 0;
        s_secret_us = 0;
        cases[i]();
    }
    return DONE();
}
