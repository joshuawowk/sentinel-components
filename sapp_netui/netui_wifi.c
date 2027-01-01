/*
 * The shared Wi-Fi screen (sapp_netui.h).
 *
 * Tasks: the view lives on the UI task (LVGL under gfx_lock()). A scan or a join runs on one
 * worker task at a time (s_busy); it takes gfx_lock() only to show its result, and finds the view
 * gone (s_panel NULL) when it was closed meanwhile. A 1 s LVGL timer refreshes the card.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "lvgl.h"
#include "gfx.h"
#include "gfx_theme.h"
#include "sapp_net.h"
#include "sapp_netui.h"

#define MAX_APS     24
#define JOIN_MS     45000       /* net_connect(): long enough for the C5 to win a race (sapp_net.h) */
#define WORKER_STACK 6144       /* net_scan() with the C5's scan pages */

static netui_wifi_cfg_t s_cfg;
static lv_obj_t *s_panel, *s_list, *s_status, *s_link_status;
static lv_obj_t *s_name, *s_state, *s_link, *s_radio_box, *s_radio[3], *s_note, *s_forget;
static lv_timer_t *s_timer;
static lv_obj_t *s_scan;            /* the header's Scan button */
static lv_obj_t *s_rows[MAX_APS];   /* the list's rows, in the order of s_aps */
static int s_nrows;
static net_ap_t s_aps[MAX_APS];     /* the list on screen (UI task) */
static volatile bool s_busy;        /* a worker runs */
static int s_pick_said = -1;        /* the radio choice the card's status line names, -1: none */

/* The join dialog. */
static lv_obj_t *s_dlg, *s_pw, *s_kb, *s_derr, *s_dradio[3];
static char s_dssid[33];
static bool s_dsecure;
static bool s_dsaved;               /* its password is known: the dialog doesn't ask */
static lv_obj_t *s_dname;           /* the name field of "Other network" */
static char s_asked_again[33];      /* the network whose known password has just failed: the next dialog asks */
static net_pick_t s_dpick;

static const char *const PICK_TEXT[3] = {"Auto", "C6", "C5"};

/* A list row's value: "5 GHz, -48 dBm, saved, C5 only" ("C5 only": the C6 did not hear it). */
static void ap_value(const net_ap_t *ap, char *out, size_t len)
{
    snprintf(out, len, "%s, %d dBm%s%s", net_wifi_band(ap->channel), ap->rssi, ap->known ? ", saved" : "",
             ap->radios == NET_AP_EXTRA ? ", C5 only" : "");
}

/* The card's link line: "C5 Wi-Fi: 5 GHz channel 36, 802.11ax 20 MHz, -52 dBm". */
static void link_text(const net_wifi_link_t *l, char *out, size_t len)
{
    char width[16] = "";
    if (l->bandwidth) {
        snprintf(width, sizeof(width), " %u MHz", l->bandwidth);
    }
    snprintf(out, len, "%s: %s channel %u, %s%s, %d dBm", l->name ? l->name : "Wi-Fi", net_wifi_band(l->channel),
             l->channel, net_wifi_phy_name(l->wifi_gen), width, l->rssi);
}

static bool c5_built(void)
{
    return net_c5_state() != NET_C5_NONE;
}

/* ------------------------------------------------------------ radio choice */

/* Mark the chosen chip; C5 is offered only while the C5 can carry Wi-Fi, or while chosen. */
static void show_pick(lv_obj_t *const chips[3], net_pick_t pick, net_c5_state_t c5)
{
    for (int i = 0; i < 3; i++) {
        if (!chips[i]) {
            continue;
        }
        if ((net_pick_t)i == pick) {
            lv_obj_add_state(chips[i], LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(chips[i], LV_STATE_CHECKED);
        }
    }
    if (chips[NET_PICK_EXTRA]) {
        if (c5 == NET_C5_READY || pick == NET_PICK_EXTRA) {
            lv_obj_remove_state(chips[NET_PICK_EXTRA], LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(chips[NET_PICK_EXTRA], LV_STATE_DISABLED);
        }
    }
}

static void radio_row(lv_obj_t *parent, lv_obj_t *chips[3], lv_event_cb_t cb)
{
    gfx_label(parent, "Wi-Fi radio", GFX_F_SM, GFX_C_MUTED);
    lv_obj_t *row = gfx_chip_row(parent);
    for (int i = 0; i < 3; i++) {
        chips[i] = gfx_button(row, PICK_TEXT[i], GFX_BTN_CHIP, cb, (void *)(intptr_t)i);
    }
}

/* ------------------------------------------------------------ the card */

static void set_text(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t)) {
        lv_label_set_text(l, t);
    }
}

static void refresh(void)
{
    static const char *const states[] = {"Wi-Fi is starting", "Not connected", "Connecting...", "Connected",
                                         "Could not connect"};
    net_state_t st = net_state();
    const char *ssid = net_ssid();
    set_text(s_name, ssid && ssid[0] ? ssid : "No network");
    char buf[400], ip[16];
    net_wifi_ip(ip);
    if (st == NET_CONNECTED && ip[0]) {
        snprintf(buf, sizeof(buf), "Connected, address %s", ip);
    } else {
        snprintf(buf, sizeof(buf), "%s", st <= NET_FAILED ? states[st] : "?");
    }
    set_text(s_state, buf);
    lv_obj_set_style_text_color(s_state, lv_color_hex(st == NET_CONNECTED ? GFX_C_OK : st == NET_FAILED ? GFX_C_BAD :
                                                      GFX_C_MUTED), 0);
    net_wifi_link_t l;
    if (net_wifi_link(&l)) {
        link_text(&l, buf, sizeof(buf));
    } else {
        buf[0] = 0;
    }
    char addr[144];                 /* in this label: it has as many lines as it needs */
    net_wifi_addr_note(addr, sizeof(addr));
    if (addr[0]) {
        size_t n = strlen(buf);
        snprintf(buf + n, sizeof(buf) - n, "%s%s", n ? "\n" : "", addr);
    }
    net_time_note(addr, sizeof(addr));
    if (addr[0]) {
        size_t n = strlen(buf);
        snprintf(buf + n, sizeof(buf) - n, "%s%s", n ? "\n" : "", addr);
    }
    set_text(s_link, buf);
    bool have = ssid && ssid[0];
    if (have) {
        lv_obj_remove_state(s_forget, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_forget, LV_STATE_DISABLED);
    }
    if (s_radio_box) {
        net_c5_state_t c5 = net_c5_state();
        net_pick_t pick = have ? net_wifi_pick(ssid) : NET_PICK_AUTO;   /* each time: the console's `wifi radio` sets it too */
        if (s_pick_said >= 0 && s_pick_said != (int)pick) {
            s_pick_said = -1;
            gfx_status_set(s_link_status, GFX_ST_MUTED, "");    /* "Wi-Fi radio: C5." is no longer so */
        }
        show_pick(s_radio, pick, c5);
        if (!have) {
            for (int i = 0; i < 3; i++) {
                lv_obj_add_state(s_radio[i], LV_STATE_DISABLED);
            }
        } else {
            lv_obj_remove_state(s_radio[NET_PICK_AUTO], LV_STATE_DISABLED);
            lv_obj_remove_state(s_radio[NET_PICK_C6], LV_STATE_DISABLED);
        }
        set_text(s_note, net_c5_state_text(c5));
    }
}

static void on_timer(lv_timer_t *t)
{
    (void)t;
    if (s_panel) {
        refresh();
    }
}

static void on_card_pick(lv_event_t *e)
{
    net_pick_t p = (net_pick_t)(intptr_t)lv_event_get_user_data(e);
    esp_err_t err = net_wifi_set_pick(NULL, p);
    s_pick_said = err == ESP_OK ? (int)p : -1;
    if (err != ESP_OK) {
        gfx_status_set(s_link_status, GFX_ST_BAD, err == ESP_ERR_NVS_INVALID_STATE ? "Settings are not available." :
                                             err == ESP_ERR_NOT_FOUND ? "No network is saved." :
                                             err == ESP_ERR_INVALID_STATE ? "The C5 cannot carry Wi-Fi now." :
                                             "The radio choice was not saved.");
    } else {
        char t[64];
        snprintf(t, sizeof(t), "Wi-Fi radio: %s.", PICK_TEXT[p]);
        gfx_status_set(s_link_status, GFX_ST_MUTED, t);
    }
    refresh();
}

static void on_forget(lv_event_t *e)
{
    (void)e;
    if (s_busy) {
        return;
    }
    net_forget();
    s_pick_said = -1;
    gfx_status_set(s_link_status, GFX_ST_MUTED, "Saved network forgotten.");
    refresh();
}

/* ------------------------------------------------------------ workers */

typedef struct {
    bool scan;
    bool saved;             /* with the password that is known */
    char ssid[33];
    char pass[65];
} job_t;

static void fill_list(const net_ap_t *aps, int n);

static void worker(void *arg)
{
    job_t *j = arg;
    if (j->scan) {
        net_ap_t *aps = calloc(MAX_APS, sizeof(*aps));
        int n = aps ? net_scan(aps, MAX_APS) : -1;
        gfx_lock();
        if (s_panel) {
            fill_list(aps, n);
        }
        s_busy = false;
        gfx_unlock();
        free(aps);
    } else {
        esp_err_t err = j->saved ? net_connect_saved(j->ssid, JOIN_MS) : net_connect(j->ssid, j->pass, JOIN_MS);
        gfx_lock();
        strlcpy(s_asked_again, err != ESP_OK && j->saved ? j->ssid : "", sizeof(s_asked_again));
        if (s_panel) {
            char t[96];
            if (err == ESP_OK) {
                char ip[16];
                net_ip(ip);
                snprintf(t, sizeof(t), "Connected to %s, address %s.", j->ssid, ip);
                gfx_status_set(s_status, GFX_ST_OK, t);
            } else {
                snprintf(t, sizeof(t), j->saved ? "Could not join %s. Tap it again to enter its password." :
                                       "Could not join %s. Check the password and try again.", j->ssid);
                gfx_status_set(s_status, GFX_ST_BAD, t);
            }
            refresh();
        }
        s_busy = false;
        gfx_unlock();
    }
    memset(j, 0, sizeof(*j));
    free(j);
    vTaskDelete(NULL);
}

static bool start_job(job_t *j)
{
    s_busy = true;
    if (xTaskCreate(worker, "netui", WORKER_STACK, j, 3, NULL) != pdPASS) {
        memset(j, 0, sizeof(*j));
        free(j);
        s_busy = false;
        gfx_status_set(s_status, GFX_ST_BAD, "Out of memory.");
        return false;
    }
    return true;
}

static void on_scan(lv_event_t *e)
{
    (void)e;
    if (s_busy) {
        return;
    }
    job_t *j = calloc(1, sizeof(*j));
    if (!j) {
        return;
    }
    j->scan = true;
    if (start_job(j)) {
        gfx_status_set(s_status, GFX_ST_MUTED, c5_built() && net_c5_state() == NET_C5_READY ?
                                               "Looking for networks with the C6 and the C5..." :
                                               "Looking for networks...");
    }
}

/* ------------------------------------------------------------ the join dialog */

/* The keyboard focus on a network's row, or on Scan when it is not listed. */
static void focus_network(const char *ssid)
{
    lv_obj_t *to = s_scan;
    for (int i = 0; i < s_nrows; i++) {
        if (!strcmp(s_aps[i].ssid, ssid)) {
            to = s_rows[i];
            break;
        }
    }
    gfx_kbd_focus(to);
}

static void dlg_close(void)
{
    if (s_dlg) {
        /* The shade, with the card and the keyboard; later, since this runs in their own events. Hidden at once:
         * a keyboard sync before the deletion would take the dialog for the one in front. */
        lv_obj_t *shade = lv_obj_get_parent(s_dlg);
        lv_obj_add_flag(shade, LV_OBJ_FLAG_HIDDEN);
        lv_obj_delete_async(shade);
    }
    s_dlg = s_pw = s_kb = s_derr = s_dname = NULL;
    memset(s_dradio, 0, sizeof(s_dradio));
}

/* Cancel and Join: with a keyboard, back on the network the dialog was opened from (issue 140). */
static void dlg_done(void)
{
    dlg_close();
    if (gfx_kbd_present()) {
        focus_network(s_dssid);
    }
}

static void on_dlg_cancel(lv_event_t *e)
{
    (void)e;
    dlg_done();
}

/* WPA: a passphrase of 8 to 63 characters, or the key as 64 hex digits. */
static bool pass_ok(const char *pw)
{
    size_t n = strlen(pw);
    if (n == 64) {
        for (size_t i = 0; i < n; i++) {
            char c = pw[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                return false;
            }
        }
        return true;
    }
    return n >= 8 && n <= 63;
}

static void on_dlg_join(lv_event_t *e)
{
    (void)e;
    if (s_busy || !s_dlg) {
        return;
    }
    const char *pw = s_pw ? lv_textarea_get_text(s_pw) : "";
    const char *name = s_dname ? lv_textarea_get_text(s_dname) : s_dssid;
    bool bad_name = !name[0] || strlen(name) > 32;
    if (bad_name || (s_pw && (s_dsecure || pw[0]) && !pass_ok(pw))) {
        /* In the dialog: the screen's status line is behind its shade. */
        lv_label_set_text(s_derr, bad_name ? "A network name has 1 to 32 characters." :
                                             "A Wi-Fi password has 8 to 63 characters, or 64 hex digits.");
        lv_obj_remove_flag(s_derr, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    job_t *j = calloc(1, sizeof(*j));
    if (!j) {
        return;
    }
    if (s_dname) {
        strlcpy(s_dssid, name, sizeof(s_dssid));
    }
    j->saved = s_dsaved;
    strlcpy(j->ssid, s_dssid, sizeof(j->ssid));
    strlcpy(j->pass, pw, sizeof(j->pass));
    /* The radio first: net_connect() follows the pick of the network it joins. */
    if (s_dradio[0] && net_wifi_set_pick(s_dssid, s_dpick) != ESP_OK && s_dpick != NET_PICK_AUTO) {
        gfx_status_set(s_status, GFX_ST_WARN, "The radio choice was not saved; joining with Auto.");
    }
    dlg_done();
    char t[80];
    snprintf(t, sizeof(t), "Joining %s...", j->ssid);
    if (start_job(j)) {
        gfx_status_set(s_status, GFX_ST_MUTED, t);
    }
}

static void on_dlg_pick(lv_event_t *e)
{
    s_dpick = (net_pick_t)(intptr_t)lv_event_get_user_data(e);
    show_pick(s_dradio, s_dpick, net_c5_state());
}

static void on_field_clicked(lv_event_t *e)
{
    if (s_kb) {
        lv_keyboard_set_textarea(s_kb, lv_event_get_current_target_obj(e));
    }
    if (s_kb && !gfx_kbd_present()) {
        lv_obj_remove_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_kb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
        on_dlg_join(e);
    } else if (code == LV_EVENT_CANCEL) {
        lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_show_pw(lv_event_t *e)
{
    if (s_pw) {
        lv_textarea_set_password_mode(s_pw, !lv_obj_has_state(lv_event_get_current_target_obj(e), LV_STATE_CHECKED));
    }
}

/* The password field and "Show password" beside it: hidden until asked, each time the dialog opens. */
static void password_row(lv_obj_t *body)
{
    lv_obj_t *row = lv_obj_create(body);
    lv_obj_remove_style_all(row);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, GFX_GAP, 0);
    gfx_focus_room(row);
    s_pw = lv_textarea_create(row);
    lv_textarea_set_one_line(s_pw, true);
    lv_textarea_set_password_mode(s_pw, true);
    gfx_kbd_mark_secret(s_pw);              /* `kbd` never prints it, also while it is shown */
    lv_textarea_set_max_length(s_pw, 64);
    lv_obj_set_height(s_pw, GFX_BTN_H);
    lv_obj_set_flex_grow(s_pw, 1);
    lv_obj_add_event_cb(s_pw, on_field_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *show = gfx_button(row, "Show password", GFX_BTN_NORMAL, NULL, NULL);
    lv_obj_add_flag(show, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_remove_flag(show, LV_OBJ_FLAG_CLICK_FOCUSABLE);     /* a tap leaves the field its focus */
    lv_obj_add_event_cb(show, on_show_pw, LV_EVENT_VALUE_CHANGED, NULL);
}

/* ap NULL: a network that hides its name, so the dialog asks for that too. */
static void dlg_open(const net_ap_t *ap)
{
    dlg_close();
    strlcpy(s_dssid, ap ? ap->ssid : "", sizeof(s_dssid));
    s_dsecure = ap && ap->secure;
    s_dsaved = ap && ap->known && strcmp(s_asked_again, ap->ssid) != 0;
    char title[64];
    snprintf(title, sizeof(title), ap ? "Join %s" : "Other network", s_dssid);
    s_dlg = gfx_dialog(title, 720);
    lv_obj_t *body = gfx_dialog_body(s_dlg);
    if (ap) {
        char v[64];
        ap_value(ap, v, sizeof(v));
        gfx_label_line(body, v, GFX_F_SM, GFX_C_MUTED);
    } else {
        gfx_label(body, "Network name", GFX_F_SM, GFX_C_MUTED);
        s_dname = lv_textarea_create(body);
        lv_textarea_set_one_line(s_dname, true);
        lv_textarea_set_max_length(s_dname, 32);
        lv_obj_set_size(s_dname, LV_PCT(100), GFX_BTN_H);
        lv_obj_add_event_cb(s_dname, on_field_clicked, LV_EVENT_CLICKED, NULL);
    }
    if (!ap || (ap->secure && !s_dsaved)) {
        gfx_label(body, ap ? "Password" : "Password (empty for an open network)", GFX_F_SM, GFX_C_MUTED);
        password_row(body);
        s_derr = gfx_label(body, "", GFX_F_SM, GFX_C_BAD);      /* BAD text on CARD: 4.9:1 */
        lv_obj_set_width(s_derr, LV_PCT(100));
        lv_label_set_long_mode(s_derr, LV_LABEL_LONG_WRAP);
        lv_obj_add_flag(s_derr, LV_OBJ_FLAG_HIDDEN);
    }
    if (c5_built() && ap) {
        s_dpick = net_wifi_pick(ap->ssid);
        radio_row(body, s_dradio, on_dlg_pick);
        show_pick(s_dradio, s_dpick, net_c5_state());
        gfx_label(body, net_c5_state_text(net_c5_state()), GFX_F_SM, GFX_C_MUTED);
    }
    lv_obj_t *row = gfx_dialog_buttons(s_dlg);
    gfx_kbd_mark_escape(gfx_button(row, "Cancel", GFX_BTN_NORMAL, on_dlg_cancel, NULL));
    gfx_button(row, "Join", GFX_BTN_PRIMARY, on_dlg_join, NULL);
    if (s_pw) {
        s_kb = lv_keyboard_create(lv_obj_get_parent(s_dlg));
        lv_keyboard_set_textarea(s_kb, s_dname ? s_dname : s_pw);
        lv_obj_add_event_cb(s_kb, on_kb, LV_EVENT_ALL, NULL);
        gfx_dialog_keyboard(s_dlg, s_kb);
        lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);      /* shown on a tap of the field (on_field_clicked) */
        gfx_kbd_focus(s_dname ? s_dname : s_pw);
    }
}

/* ------------------------------------------------------------ the list */

static void on_ap(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_busy || i < 0 || i >= MAX_APS) {
        return;
    }
    dlg_open(&s_aps[i]);
}

static void on_other(lv_event_t *e)
{
    (void)e;
    if (!s_busy) {
        dlg_open(NULL);
    }
}

/* The network whose row has the keyboard focus. */
static bool focused_ssid(char out[33])
{
    lv_group_t *g = gfx_kbd_group();
    lv_obj_t *f = g ? lv_group_get_focused(g) : NULL;
    for (int i = 0; f && i < s_nrows; i++) {
        if (s_rows[i] == f) {
            strlcpy(out, s_aps[i].ssid, 33);
            return true;
        }
    }
    return false;
}

static void show_list(const net_ap_t *aps, int n)
{
    s_nrows = 0;
    lv_obj_clean(s_list);
    if (n < 0) {
        gfx_status_set(s_status, GFX_ST_BAD, "Wi-Fi is not available.");
        gfx_empty_state(s_list, "No radio can scan now.");
        return;
    }
    memcpy(s_aps, aps, (size_t)n * sizeof(*aps));
    if (n == 0) {
        gfx_status_set(s_status, GFX_ST_MUTED, "No networks found.");
    }
    for (int i = 0; i < n; i++) {
        char v[64];
        ap_value(&s_aps[i], v, sizeof(v));
        lv_obj_t *r = gfx_row_button(s_list, s_aps[i].ssid, v, on_ap, (void *)(intptr_t)i);
        const char *cur = net_ssid();
        if (net_state() == NET_CONNECTED && cur && !strcmp(cur, s_aps[i].ssid)) {
            lv_obj_add_state(r, LV_STATE_CHECKED);      /* the network in use */
        }
        s_rows[i] = r;
        s_nrows = i + 1;
    }
    gfx_row_button(s_list, "Other network...", "hidden name", on_other, NULL);
    if (n > 0) {
        char t[48];
        snprintf(t, sizeof(t), "%d networks. Tap one to join.", n);
        gfx_status_set(s_status, GFX_ST_MUTED, t);
    }
}

/* A scan's answer replaces the rows. A keyboard user on one stays on that network, else goes to Scan. */
static void fill_list(const net_ap_t *aps, int n)
{
    char had[33];
    bool on_row = focused_ssid(had);
    show_list(aps, n);
    if (on_row) {
        focus_network(had);
    }
}

/* ------------------------------------------------------------ open and close */

static void on_back(lv_event_t *e)
{
    (void)e;
    netui_wifi_close();
}

void netui_wifi_close(void)
{
    if (!s_panel) {
        return;
    }
    dlg_close();
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    lv_obj_delete_async(s_panel);   /* Back's own event may be running */
    s_panel = s_list = s_status = s_link_status = s_name = s_state = s_link = s_radio_box = s_note = s_forget = NULL;
    memset(s_radio, 0, sizeof(s_radio));
    s_scan = NULL;
    s_nrows = 0;
    if (s_cfg.on_close) {
        s_cfg.on_close(s_cfg.ctx);
    }
}

bool netui_wifi_is_open(void)
{
    return s_panel != NULL;
}

void netui_wifi_open(const netui_wifi_cfg_t *cfg)
{
    if (s_panel) {
        return;
    }
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_pick_said = -1;
    if (cfg) {
        s_cfg = *cfg;
    }
    lv_obj_t *top = lv_layer_top();
    s_panel = lv_obj_create(top);
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, lv_obj_get_width(lv_screen_active()), lv_obj_get_height(lv_screen_active()));
    lv_obj_set_style_bg_color(s_panel, lv_color_hex(GFX_C_BG), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);       /* touches stop here, not on the app below */
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *actions = NULL;
    gfx_topbar(s_panel, "Wi-Fi", &actions);
    s_scan = gfx_button(actions, LV_SYMBOL_REFRESH "  Scan", GFX_BTN_PRIMARY, on_scan, NULL);
    gfx_kbd_mark_escape(gfx_button(actions, LV_SYMBOL_LEFT "  Back", GFX_BTN_NORMAL, on_back, NULL));

    /* Upright, the network in use is above the list, as high as it needs; else beside it. */
    bool upright = lv_obj_get_width(lv_screen_active()) < lv_obj_get_height(lv_screen_active());
    lv_obj_t *body = gfx_body(s_panel);
    lv_obj_set_flex_flow(body, upright ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, GFX_GAP, 0);
    lv_obj_set_style_pad_row(body, 8, 0);

    /* Left: the network in use. The column ends with a status line of its own, like the list's, so
     * the card ends level with the list (ui.md, rule 2). */
    lv_obj_t *left = lv_obj_create(body);
    lv_obj_remove_style_all(left);
    lv_obj_set_size(left, upright ? LV_PCT(100) : LV_PCT(40), upright ? LV_SIZE_CONTENT : LV_PCT(100));
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(left, 8, 0);
    gfx_focus_room(left);
    lv_obj_t *card = gfx_card(left);
    lv_obj_set_width(card, LV_PCT(100));
    if (upright) {
        lv_obj_set_height(card, LV_SIZE_CONTENT);
    } else {
        lv_obj_set_flex_grow(card, 1);
    }
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 8, 0);
    gfx_label(card, "Network", GFX_F_SM, GFX_C_MUTED);
    s_name = gfx_label_line(card, "", GFX_F_LG, GFX_C_TEXT);
    s_state = gfx_label_line(card, "", GFX_F_MD, GFX_C_MUTED);
    s_link = gfx_label(card, "", GFX_F_SM, GFX_C_MUTED);
    lv_obj_set_width(s_link, LV_PCT(100));
    lv_label_set_long_mode(s_link, LV_LABEL_LONG_WRAP);
    if (c5_built()) {
        s_radio_box = lv_obj_create(card);
        lv_obj_remove_style_all(s_radio_box);
        lv_obj_set_size(s_radio_box, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(s_radio_box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(s_radio_box, 8, 0);
        lv_obj_set_style_pad_top(s_radio_box, GFX_GAP, 0);
        gfx_focus_room(s_radio_box);
        radio_row(s_radio_box, s_radio, on_card_pick);
        s_note = gfx_label(s_radio_box, "", GFX_F_SM, GFX_C_MUTED);
        lv_obj_set_width(s_note, LV_PCT(100));
        lv_label_set_long_mode(s_note, LV_LABEL_LONG_WRAP);
    }
    lv_obj_t *grow = lv_obj_create(card);       /* the button at the card's foot */
    lv_obj_remove_style_all(grow);
    lv_obj_set_size(grow, 1, 0);
    lv_obj_set_flex_grow(grow, upright ? 0 : 1);
    s_forget = gfx_button(card, LV_SYMBOL_TRASH "  Forget this network", GFX_BTN_DANGER, on_forget, NULL);
    lv_obj_set_width(s_forget, LV_PCT(100));
    s_link_status = gfx_status_line(left);

    /* Right (upright: below): the networks in reach, and the status line under them. */
    lv_obj_t *col = lv_obj_create(body);
    lv_obj_remove_style_all(col);
    if (upright) {
        lv_obj_set_width(col, LV_PCT(100));
    } else {
        lv_obj_set_height(col, LV_PCT(100));
    }
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 8, 0);
    gfx_focus_room(col);
    s_list = gfx_list(col);
    s_status = gfx_status_line(col);

    refresh();
    s_timer = lv_timer_create(on_timer, 1000, NULL);
    if (s_busy) {
        gfx_status_set(s_status, GFX_ST_MUTED, "Still busy with the last scan or join...");
    } else {
        on_scan(NULL);
    }
}
