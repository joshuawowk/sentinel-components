/*
 * The ways out of an app (sapp_core/sapp.c, included, and handoff.c): the camera stops before the first flash
 * write, the UI is held after the last exit function, then comes the restart, which under Sentinel ends in a core
 * reset of the app's own with the launch marker cleared. The DMA bus is quiet before either reset. Built twice: with fakes of
 * tab5_camera's and sapp_gfx's part (WITH_PARTS), and without them. What the fakes see is one string of steps.
 */
#include <setjmp.h>
#include "t.h"
#include "../../sapp_core/sapp.c"
#include "sapp_handoff.h"

esp_err_t handoff_write(const char *app, const char *arg);
esp_err_t handoff_write_leaving(const char *app, const char *arg);

struct fake_hp_sys HP_SYS_CLKRST;
struct fake_lp_sys LP_SYS;
struct fake_usj USB_SERIAL_JTAG;
/* USB-C back to the console: for how long the line was held low, with the port already switched */
static uint32_t s_gone_us;
void esp_rom_delay_us(uint32_t us)
{
    if (USB_SERIAL_JTAG.conf0.pad_pull_override && USB_SERIAL_JTAG.conf0.dp_pulldown && !USB_SERIAL_JTAG.conf0.dp_pullup &&
        USB_SERIAL_JTAG.conf0.usb_pad_enable && !LP_SYS.usb_ctrl.sw_usb_phy_sel && !LP_SYS.usb_ctrl.sw_hw_usb_phy_sel) {
        s_gone_us += us;
    }
}
uint32_t fake_lp_store[16];

static char s_steps[400];
static jmp_buf s_out;
static bool s_mailbox_there = true, s_flash_ok = true;
static uint8_t s_flash[0x2000];

static void step(const char *w)
{
    strcat(s_steps, s_steps[0] ? " " : "");
    strcat(s_steps, w);
}

/* The resets in the low-power domain. A step when one is put on, "+" when it is let go again. */
struct fake_lp_aon *fake_lp_aon(void)
{
    static struct fake_lp_aon regs, seen;
    const struct { int *now, *was; const char *on, *off; } r[] = {
        {&regs.hp_usb_clkrst_ctrl1.rst_en_usb_otg11, &seen.hp_usb_clkrst_ctrl1.rst_en_usb_otg11, "usb-fs", "+"},
        {&regs.hp_usb_clkrst_ctrl1.rst_en_usb_otg20, &seen.hp_usb_clkrst_ctrl1.rst_en_usb_otg20, "usb-hs", "+"},
        {&regs.hp_sdmmc_emac_rst_ctrl.rst_en_sdmmc, &seen.hp_sdmmc_emac_rst_ctrl.rst_en_sdmmc, "sd", "+"},
    };
    for (size_t i = 0; i < sizeof(r) / sizeof(r[0]); i++) {
        if (*r[i].now != *r[i].was) {
            step(*r[i].now ? r[i].on : r[i].off);
            CHECK(fake_lp_store[15] == 0);  /* disarmed first: a hang here ends in the launcher */
            *r[i].was = *r[i].now;
        }
    }
    return &regs;
}

#ifdef WITH_PARTS
#define CAM "cam-stop "
#define UI "ui-hold "
void camera_exit_stop(void) { step("cam-stop"); }
void gfx_exit_hold(void) { step("ui-hold"); }
#define QUIET "bus-quiet "
uint32_t board_bus_quiet(void) { step("bus-quiet"); return 0; }
#else
#define CAM ""
#define UI ""
#define QUIET ""
#endif

static const esp_partition_t OTADATA = {ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, 0x2000, "otadata"};
static const esp_partition_t MAILBOX = {ESP_PARTITION_TYPE_DATA, 0x40, sizeof(s_flash), "mailbox"};

const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    if (type == ESP_PARTITION_TYPE_APP) {
        return NULL;                        /* no factory app: a Sentinel view */
    }
    if (label) {
        return s_mailbox_there ? &MAILBOX : NULL;
    }
    return subtype == ESP_PARTITION_SUBTYPE_DATA_OTA ? &OTADATA : NULL;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n)
{
    (void)off; (void)n;
    step(p == &OTADATA ? "erase-otadata" : "erase-mailbox");
    return s_flash_ok ? ESP_OK : ESP_FAIL;
}
esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *src, size_t n)
{
    (void)p;
    step("write-mailbox");
    memcpy(s_flash + off, src, n);
    return ESP_OK;
}
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n)
{
    (void)p;
    memcpy(dst, s_flash + off, n);
    return ESP_OK;
}
/* Which task runs: 1, or 2 in the tests of two that leave at once. */
static uintptr_t s_me = 1;
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return (TaskHandle_t)s_me; }
static jmp_buf s_other;
static int s_waits, s_wait_max;
static bool s_watched;                      /* the task watchdog watches task 2, as Audio Toolkit's UI task */
esp_err_t esp_task_wdt_status(TaskHandle_t t) { (void)t; return s_watched && s_me == 2 ? ESP_OK : ESP_FAIL; }
esp_err_t esp_task_wdt_delete(TaskHandle_t t) { (void)t; CHECK(s_me == 2); s_watched = false; return ESP_OK; }
void vTaskDelay(TickType_t t)
{
    (void)t;
    if (s_me == 2 && s_waits < s_wait_max) {
        CHECK(!s_watched);                  /* it would go off during the wait */
        if (++s_waits == 3 && s_wait_max == 3) {
            longjmp(s_other, 1);            /* back to the first task */
        }
        return;
    }
    step("delay");
}

#define MARKER 0x53454E54u
#define HINT_PANIC 0x80040004u
static bool s_sentinel, s_panic, s_nested, s_usb_host;
static const esp_partition_t VIEW = {ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, 0x100000, "app"};
const esp_partition_t *esp_ota_get_running_partition(void) { return s_sentinel ? &VIEW : NULL; }

/* esp_restart() ends in esp_restart_noos(), which the linker's --wrap sends to sapp.c. A panic goes there too. */
void esp_restart(void)
{
    step("restart");
    if (s_panic) {
        fake_lp_store[6] = HINT_PANIC;
    }
    if (s_nested) {                     /* the handler failed too: it restarts before ESP-IDF left the hint */
        sapp_leaving_cancel();
    }
    __wrap_esp_restart_noos();
}
void __real_esp_restart_noos(void) { step("cpu-reset"); longjmp(s_out, 1); }
void rv_utils_intr_global_disable(void) { step("irq-off"); }
int esp_cpu_get_core_id(void) { return 1; }
void esp_cpu_unstall(int core) { fake_lp_aon(); CHECK(core == 0); step("core0-runs"); }     /* or the ROM never starts */
void esp_rom_software_reset_system(void)
{
    /* What the next boot finds: these registers outlive a core reset. */
    bool gates = HP_SYS_CLKRST.soc_clk_ctrl0.reg_psram_sys_clk_en && HP_SYS_CLKRST.peri_clk_ctrl00.reg_psram_pll_clk_en &&
                 HP_SYS_CLKRST.peri_clk_ctrl00.reg_psram_core_clk_en && HP_SYS_CLKRST.soc_clk_ctrl2.reg_timergrp0_apb_clk_en &&
                 HP_SYS_CLKRST.peri_clk_ctrl20.reg_timergrp0_wdt_clk_en;
    fake_lp_aon();
    step(HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en || HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg11_sys_clk_en
             ? "USB-CLOCKED" : "usb-off");
    step(gates ? "gates-open" : "GATES-CLOSED");
    step(fake_lp_store[15] ? "ARMED" : "disarmed");
    step("core-reset");
    longjmp(s_out, 1);
}

/* Named by sapp.c, not reached here. */
esp_err_t nvs_flash_init(void) { return ESP_OK; }
const esp_app_desc_t *esp_app_get_description(void) { static const esp_app_desc_t d; return &d; }
esp_err_t esp_register_shutdown_handler(void (*fn)(void)) { (void)fn; return ESP_OK; }
int esp_reset_reason(void) { return 0; }
esp_err_t cfg_init(void) { return ESP_OK; }
bool cfg_get_shared(const char *key, char *out, size_t len) { (void)key; (void)out; (void)len; return false; }
bool cfg_is_shared(const char *key) { (void)key; return false; }
bool cfg_get_str(const char *k, char *o, size_t n) { (void)k; (void)o; (void)n; return false; }
void logring_init(void) {}
void crashlog_persist(void) {}
void cmds_core_register(void) {}
void sapp_random_init(void) {}
void console_start(void) {}

static void app_exit(void) { step("app-saves"); }
static void late_exit(void) { step("late"); }
/* While the first task runs its exit functions, the second one leaves too. */
static void other_leaves(void)
{
    s_me = 2;
    if (!setjmp(s_other)) {
        sapp_return_to_launcher();
    }
    s_me = 1;
}
static void leaves_again(void) { step("again"); sapp_return_to_launcher(); }

static void fresh(void)
{
    s_steps[0] = 0;
    s_nexit = 0;
    s_leaving = false;
    s_leaver = NULL;
    s_waits = 0;
    memset(&HP_SYS_CLKRST, 0, sizeof(HP_SYS_CLKRST));     /* an app without PSRAM: its gates are closed */
    memset(fake_lp_store, 0, sizeof(fake_lp_store));
    fake_lp_store[15] = MARKER;
    HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en = s_usb_host;
    sapp_on_exit(app_exit);
    sapp_on_exit(late_exit);
}

#define LEAVE(call) do { fresh(); if (!setjmp(s_out)) { call; } } while (0)
#define STEPS(want) do { CHECK(!strcmp(s_steps, want)); if (strcmp(s_steps, want)) printf("  got: %s\n", s_steps); } while (0)

/* What an app shows beside the time: whole and half hours, summer, and the days around New Year. */
static void test_utc_offset(void)
{
    static const struct { const char *tz; time_t t; int min; } C[] = {
        {"UTC0", 1798761600, 0}, {"CET-1CEST,M3.5.0,M10.5.0/3", 1798761600, 60}, {"CET-1CEST,M3.5.0,M10.5.0/3", 1814400000, 120},
        {"<+0545>-5:45", 1798761600, 345}, {"NST3:30NDT,M3.2.0,M11.1.0", 1798761600, -210}, {"<+14>-14", 1798750000, 840},
        {"<-11>11", 1798761600 + 3600, -660}, {"<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45", 1798761600, 825},
        {"<-02>2", 1830297600, -120},       /* 2028-01-01, and the next one in a leap year's end */
        {"<+03>-3", 1861919999, 180}};
    for (size_t i = 0; i < sizeof(C) / sizeof(C[0]); i++) {
        setenv("TZ", C[i].tz, 1);
        tzset();
        CHECK(sapp_utc_offset_min(C[i].t) == C[i].min);
    }
    unsetenv("TZ");
    tzset();
}

/* The computer must see a USB device of the app's go, whichever way the app ends: the line low for 20 ms, once */
static bool usb_c_console(void)
{
    return !sapp_usb_c_is_otg() && USB_SERIAL_JTAG.conf0.usb_pad_enable == 1 && !USB_SERIAL_JTAG.conf0.pad_pull_override && USB_SERIAL_JTAG.conf0.dp_pullup == 1 &&
           !USB_SERIAL_JTAG.conf0.dp_pulldown && !USB_SERIAL_JTAG.conf0.dm_pulldown;
}
static void test_usb_c_disconnect(void)
{
    USB_SERIAL_JTAG.conf0.dp_pullup = 1;     /* as after a reset */
    void (*const back[])(void) = {sapp_usb_c_to_console, on_shutdown, sapp_early_usb_reset};
    for (int i = 0; i < 3; i++) {
        s_gone_us = 0;
        sapp_usb_c_to_otg();
        CHECK(sapp_usb_c_is_otg() && !USB_SERIAL_JTAG.conf0.usb_pad_enable);
        back[i]();
        CHECK(usb_c_console() && s_gone_us == 20000);
        sapp_early_usb_reset();     /* the start after it: the console stays connected */
        CHECK(usb_c_console() && s_gone_us == 20000);
    }
    /* a crash: the panic handler switches, the next start lets go; and a start with a random word in the RTC memory doesn't */
    s_gone_us = 0;
    sapp_usb_c_to_otg();
    sapp_usb_hw_reset();
    CHECK(usb_c_console() && s_gone_us == 0);
    sapp_early_usb_reset();
    CHECK(usb_c_console() && s_gone_us == 20000);
    s_usb_device = 0x12345678;
    sapp_early_usb_reset();
    CHECK(s_gone_us == 20000);
    /* the last run left the pull-up off (a Tab5 without USB-C for two hours, 2027-01-01): every start puts it back, and letting go does too */
    USB_SERIAL_JTAG.conf0.dp_pullup = 0;
    sapp_early_usb_reset();
    CHECK(usb_c_console() && s_gone_us == 20000);
    USB_SERIAL_JTAG.conf0.pad_pull_override = USB_SERIAL_JTAG.conf0.dp_pulldown = USB_SERIAL_JTAG.conf0.dm_pulldown = 1;
    sapp_early_usb_reset();
    CHECK(usb_c_console());
    sapp_usb_c_to_otg();
    USB_SERIAL_JTAG.conf0.dp_pullup = 0;
    sapp_usb_c_to_console();
    CHECK(usb_c_console() && s_gone_us == 40000);
}

int main(void)
{
    test_utc_offset();
    test_usb_c_disconnect();
    LEAVE(sapp_return_to_launcher());
    STEPS(CAM "late app-saves erase-otadata " UI "delay restart " QUIET "cpu-reset");
    CHECK(fake_lp_store[15] == MARKER);     /* not under Sentinel: LP_STORE15 is not ours */
    LEAVE(sapp_restart());
    STEPS(CAM "late app-saves " UI "delay restart " QUIET "cpu-reset");

    /* Under Sentinel the way to the launcher ends in the app's own core reset, disarmed. */
    s_sentinel = true;
    LEAVE(sapp_return_to_launcher());
    STEPS(CAM "late app-saves erase-otadata " UI "delay restart irq-off " QUIET "sd + core0-runs usb-off gates-open disarmed core-reset");
    /* A USB host left running: its controller is reset after interrupts are off and before the core reset. */
    s_usb_host = true;
    LEAVE(sapp_return_to_launcher());
    STEPS(CAM "late app-saves erase-otadata " UI "delay restart irq-off " QUIET "usb-hs + sd + core0-runs usb-off gates-open disarmed core-reset");
    s_usb_host = false;
    LEAVE(sapp_handoff("sentinel-kvm", "x"));
    STEPS(CAM "erase-mailbox write-mailbox " CAM "late app-saves erase-otadata " UI
              "delay restart irq-off " QUIET "sd + core0-runs usb-off gates-open disarmed core-reset");
    /* A restart of the app itself stays armed: the bootloader starts it again. */
    LEAVE(sapp_restart());
    STEPS(CAM "late app-saves " UI "delay restart " QUIET "cpu-reset");
    CHECK(fake_lp_store[15] == MARKER);
    /* A panic on the way out (a shutdown handler) goes the old way, armed, so the bootloader counts it. */
    s_panic = true;
    LEAVE(sapp_return_to_launcher());
    STEPS(CAM "late app-saves erase-otadata " UI "delay restart " QUIET "cpu-reset");
    CHECK(fake_lp_store[15] == MARKER);
    s_panic = false;
    s_nested = true;
    LEAVE(sapp_return_to_launcher());
    STEPS(CAM "late app-saves erase-otadata " UI "delay restart " QUIET "cpu-reset");
    CHECK(fake_lp_store[15] == MARKER);
    s_nested = s_sentinel = false;

    /* The mailbox is written before the exit functions run. The second stop finds nothing to do. */
    LEAVE(sapp_handoff("sentinel-kvm", "x"));
    STEPS(CAM "erase-mailbox write-mailbox " CAM "late app-saves erase-otadata " UI "delay restart " QUIET "cpu-reset");

    /* The request alone: the app goes on (Timelapse, when the Tab5 stays on), and so does the camera. */
    LEAVE(CHECK(handoff_write("sentinel-timelapse", "wake") == ESP_OK));
    STEPS("erase-mailbox write-mailbox");

    /* A handoff refused before it writes leaves the app as it was, camera included. */
    LEAVE(CHECK(sapp_handoff("", NULL) == ESP_ERR_INVALID_ARG));
    STEPS("");
    s_mailbox_there = false;
    LEAVE(CHECK(sapp_handoff("sentinel-kvm", NULL) == ESP_ERR_NOT_SUPPORTED));
    STEPS("");
    s_mailbox_there = true;
    s_flash_ok = false;
    /* The mailbox cannot be written: too late to go on without the camera, so it leaves all the same. */
    LEAVE(sapp_handoff("sentinel-kvm", NULL); step("RETURNED"));
    STEPS(CAM "erase-mailbox " CAM "late app-saves erase-otadata " UI "delay restart " QUIET "cpu-reset");
    /* What the console's `handoff` goes by. */
    LEAVE(CHECK(handoff_write_leaving("sentinel-kvm", NULL) == ESP_FAIL));
    STEPS(CAM "erase-mailbox");
    LEAVE(CHECK(handoff_write_leaving("", NULL) == ESP_ERR_INVALID_ARG));
    STEPS("");

    /* Two tasks leave at once: the exit functions run once, and the second task only waits. */
    s_wait_max = 3;
    s_watched = true;
    LEAVE(sapp_on_exit(other_leaves); sapp_return_to_launcher());
    STEPS(CAM "late app-saves erase-otadata " UI "delay restart " QUIET "cpu-reset");
    CHECK(s_waits == 3 && s_me == 1);
    /* The first one hangs (on the lock the second holds, say): after 20 s the second leaves without them. */
    s_wait_max = LEAVE_WAIT_MS / 100;
    LEAVE(s_leaver = (TaskHandle_t)1; s_me = 2; sapp_return_to_launcher());
    STEPS("erase-otadata " UI "delay restart " QUIET "cpu-reset");
    CHECK(LEAVE_WAIT_MS >= 20000 && s_waits == s_wait_max);
    s_me = 1;
    /* An exit function that leaves by itself does not wait for itself. */
    LEAVE(sapp_on_exit(leaves_again); sapp_return_to_launcher());
    STEPS(CAM "again erase-otadata " UI "delay restart " QUIET "cpu-reset");
    /* The app's info: copied, cut to size, and left alone by a NULL. */
    CHECK(sapp_info() == NULL);
    char name[80] = "MeshCore Messenger", id[40] = "meshcore";
    sapp_set_info(&(sapp_info_t){.name = name, .id = id});
    memset(name, 'x', sizeof(name) - 1);
    memset(id, 'y', sizeof(id) - 1);
    CHECK(sapp_info() && !strcmp(sapp_info()->name, "MeshCore Messenger") && !strcmp(sapp_info()->id, "meshcore"));
    sapp_set_info(NULL);
    CHECK(sapp_info() && !strcmp(sapp_info()->id, "meshcore"));
    sapp_set_info(&(sapp_info_t){.name = name, .id = id});
    CHECK(strlen(sapp_info()->name) == 47 && strlen(sapp_info()->id) == 23);
    sapp_set_info(&(sapp_info_t){0});
    CHECK(sapp_info() && !sapp_info()->name[0] && !sapp_info()->id[0]);
    return DONE();
}
