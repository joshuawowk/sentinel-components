/*
 * The ways out of an app (sapp_core/sapp.c, included, and handoff.c): the camera stops before the first flash
 * write, the UI is held after the last exit function, then comes the restart. Built twice: with fakes of
 * tab5_camera's and sapp_gfx's part (WITH_PARTS), and without them. What the fakes see is one string of steps.
 */
#include <setjmp.h>
#include "t.h"
#include "../../sapp_core/sapp.c"
#include "sapp_handoff.h"

esp_err_t handoff_write(const char *app, const char *arg);
esp_err_t handoff_write_leaving(const char *app, const char *arg);

struct fake_hp_sys HP_SYS_CLKRST;
struct fake_lp_aon LP_AON_CLKRST;
struct fake_lp_sys LP_SYS;
struct fake_usj USB_SERIAL_JTAG;

static char s_steps[400];
static jmp_buf s_out;
static bool s_mailbox_there = true, s_flash_ok = true;
static uint8_t s_flash[0x2000];

static void step(const char *w)
{
    strcat(s_steps, s_steps[0] ? " " : "");
    strcat(s_steps, w);
}

#ifdef WITH_PARTS
#define CAM "cam-stop "
#define UI "ui-hold "
void camera_exit_stop(void) { step("cam-stop"); }
void gfx_exit_hold(void) { step("ui-hold"); }
#else
#define CAM ""
#define UI ""
#endif

static const esp_partition_t OTADATA = {ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, 0x2000, "otadata"};
static const esp_partition_t MAILBOX = {ESP_PARTITION_TYPE_DATA, 0x40, sizeof(s_flash), "mailbox"};

const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    (void)type;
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
void vTaskDelay(TickType_t t) { (void)t; step("delay"); }
void esp_restart(void) { step("restart"); longjmp(s_out, 1); }

/* Named by sapp.c, not reached here. */
const esp_partition_t *esp_ota_get_running_partition(void) { return NULL; }
esp_err_t nvs_flash_init(void) { return ESP_OK; }
const esp_app_desc_t *esp_app_get_description(void) { static const esp_app_desc_t d; return &d; }
esp_err_t esp_register_shutdown_handler(void (*fn)(void)) { (void)fn; return ESP_OK; }
int esp_reset_reason(void) { return 0; }
esp_err_t cfg_init(void) { return ESP_OK; }
bool cfg_get_str(const char *k, char *o, size_t n) { (void)k; (void)o; (void)n; return false; }
void logring_init(void) {}
void crashlog_persist(void) {}
void cmds_core_register(void) {}
void console_start(void) {}

static void app_exit(void) { step("app-saves"); }
static void late_exit(void) { step("late"); }

static void fresh(void)
{
    s_steps[0] = 0;
    s_nexit = 0;
    sapp_on_exit(app_exit);
    sapp_on_exit(late_exit);
}

#define LEAVE(call) do { fresh(); if (!setjmp(s_out)) { call; } } while (0)
#define STEPS(want) do { CHECK(!strcmp(s_steps, want)); if (strcmp(s_steps, want)) printf("  got: %s\n", s_steps); } while (0)

int main(void)
{
    LEAVE(sapp_return_to_launcher());
    STEPS(CAM "late app-saves erase-otadata " UI "delay restart");
    LEAVE(sapp_restart());
    STEPS(CAM "late app-saves " UI "delay restart");

    /* The mailbox is written before the exit functions run. The second stop finds nothing to do. */
    LEAVE(sapp_handoff("sentinel-kvm", "x"));
    STEPS(CAM "erase-mailbox write-mailbox " CAM "late app-saves erase-otadata " UI "delay restart");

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
    STEPS(CAM "erase-mailbox " CAM "late app-saves erase-otadata " UI "delay restart");
    /* What the console's `handoff` goes by. */
    LEAVE(CHECK(handoff_write_leaving("sentinel-kvm", NULL) == ESP_FAIL));
    STEPS(CAM "erase-mailbox");
    LEAVE(CHECK(handoff_write_leaving("", NULL) == ESP_ERR_INVALID_ARG));
    STEPS("");
    return DONE();
}
