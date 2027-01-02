/*
 * Camera and flash stress test (issue #83). Not an app for people: everything is driven from the console.
 *
 *   cam on|off                       open or close the camera
 *   cycle <n>                        open it, take 3 frames, close it, n times: free memory and tasks each time
 *   fix <late 0|1> <clamp 0|1>       tab5_camera's repairs (camera_fix.h) on or off
 *   run <op> <core> <n> <period_ms>  start a load on a core: n operations (0 = until stop), one per period
 *        read   4 KB of flash through SPI1 (cache off, no wear)
 *        nvs    set and commit a 60 byte string    cfg    the same through cfg_set_str()
 *        hold   the same while holding a frame
 *        erase  one unused 4 KB page of this app's NVS area    write  256 bytes in such a page
 *        full   a page written full, then erased (an erase as long as one of NVS)
 *        i2c    motion sensor reading (the camera's bus)       sd     64 KB to a file on the card
 *      and in the background, not counted in ops:
 *        mem    copy 256 KB from PSRAM to PSRAM: what the frame interrupt uses leaves the L1 cache
 *        view   take a frame and make a grey picture of it, as a preview does
 *   stop                             stop the loads
 *   stat                             heartbeat of each core, frames, operations, counters
 *   last                             where the frame interrupt was when the chip reset
 *   ccm <x>                          give the ISP a color matrix with x in the blue corner, through esp_video
 *   blue <x>                         the blue balance gain, through esp_video
 *   pattern 0|1                      the sensor's own test picture: a ramp from left to right, all rows alike
 *   roll ref | <n> [rows]            is the picture where it was: keep the row and column means, or compare n frames
 *                                    with them. The test picture shows sideways moves only; up and down needs
 *                                    a lit scene (rows: shift by so many first, to see that it is noticed)
 *   snap                             a 160 x 90 grey picture, as data lines
 *   inexit                           a write after camera_exit_stop()
 */
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_cam_ctlr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_private/cache_utils.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "linux/videodev2.h"
#include "esp_video_device.h"
#include "esp_video_isp_ioctl.h"
#include "board.h"
#include "driver/i2c_master.h"
#include "camera_fix.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sapp_settings.h"
#include "tab5_camera.h"
#include "tab5_imu.h"

static const char *TAG = "stress";

/* ------------------------------------------------- where the interrupt is (LP memory, not cleared by the reset) */

enum { AT_NONE, AT_LIST, AT_MSYNC, AT_DONE, AT_TABLE };
static const char *const AT[] = {"none", "buffer list", "cache sync", "done list", "esp_video's table in flash"};
typedef struct {
    uint32_t magic, at, at_core, op_core, ops, up_ms, entered[5], left[5];
} rec_t;
#define REC_MAGIC 0x43414D35u
/* Near the top of the LP memory: the launcher, which starts after a reset, has its own data at the bottom of it.
 * It is part of the heap there and here, which hands out LP memory last. */
#define s_rec (*(volatile rec_t *)0x5010F000)
static rec_t s_prev;                            /* the run before this one */
static volatile int s_flash_core = -1;          /* the core a flash load is working on */

static bool IRAM_ATTR enter(int at)
{
    if (!xPortInIsrContext() || spi_flash_cache_enabled()) {
        return false;
    }
    s_rec.at_core = (uint32_t)xPortGetCoreID();
    s_rec.op_core = (uint32_t)s_flash_core;
    s_rec.entered[at]++;
    s_rec.at = (uint32_t)at;
    return true;
}

static void IRAM_ATTR leave(int at)
{
    s_rec.left[at]++;
    s_rec.at = AT_NONE;
}

esp_err_t __real_esp_cache_msync(void *addr, size_t size, int flags);
esp_err_t IRAM_ATTR __wrap_esp_cache_msync(void *addr, size_t size, int flags)
{
    bool in = enter(AT_MSYNC);
    esp_err_t e = __real_esp_cache_msync(addr, size, flags);
    if (in) {
        leave(AT_MSYNC);
    }
    return e;
}

struct esp_video;
void *__real_esp_video_get_queued_element(struct esp_video *video, uint32_t type);
void *IRAM_ATTR __wrap_esp_video_get_queued_element(struct esp_video *video, uint32_t type)
{
    bool in = enter(AT_LIST);
    void *p = __real_esp_video_get_queued_element(video, type);
    if (in) {
        leave(AT_LIST);
    }
    return p;
}

esp_err_t __real_esp_video_done_buffer(struct esp_video *video, uint32_t type, uint8_t *buffer, uint32_t n);
esp_err_t IRAM_ATTR __wrap_esp_video_done_buffer(struct esp_video *video, uint32_t type, uint8_t *buffer, uint32_t n)
{
    bool in = enter(AT_DONE);
    esp_err_t e = __real_esp_video_done_buffer(video, type, buffer, n);
    if (in) {
        leave(AT_DONE);
    }
    return e;
}

/* esp_video's callback reads its const table of functions, in flash, before anything else. The marker stands until the
 * next one (the buffer list) replaces it. */
static bool (*s_new_trans)(esp_cam_ctlr_handle_t h, esp_cam_ctlr_trans_t *t, void *user);
static bool IRAM_ATTR new_trans(esp_cam_ctlr_handle_t h, esp_cam_ctlr_trans_t *t, void *user)
{
    bool in = enter(AT_TABLE);
    bool r = s_new_trans(h, t, user);
    if (in) {
        leave(AT_TABLE);
    }
    return r;
}

esp_err_t __real_esp_cam_ctlr_register_event_callbacks(esp_cam_ctlr_handle_t h, const esp_cam_ctlr_evt_cbs_t *cbs,
                                                       void *user);
esp_err_t __wrap_esp_cam_ctlr_register_event_callbacks(esp_cam_ctlr_handle_t h, const esp_cam_ctlr_evt_cbs_t *cbs,
                                                       void *user)
{
    esp_cam_ctlr_evt_cbs_t c = *cbs;
    s_new_trans = c.on_get_new_trans;
    c.on_get_new_trans = new_trans;
    return __real_esp_cam_ctlr_register_event_callbacks(h, &c, user);
}

/* ------------------------------------------------- loads */

typedef struct {
    const char *name;
    int (*fn)(uint32_t n);
    bool flash, back;
} op_t;

static volatile uint32_t s_beat[2];
static volatile bool s_stop;
static volatile int s_running;
static volatile bool s_nvs_run;                 /* since the last stop */
static volatile uint32_t s_ops, s_errs, s_max_us;
static volatile uint64_t s_busy_us;
static nvs_handle_t s_nvs;
static const esp_partition_t *s_part;           /* this app's own NVS area, as the partition table says at run time */
static size_t s_free[8];
static int s_nfree;

/* Pages NVS does not use: all 0xFF. Erasing one again leaves it as NVS expects it. */
static void find_free_pages(void)
{
    uint8_t *b = heap_caps_malloc(4096, MALLOC_CAP_INTERNAL);
    s_nfree = 0;
    for (size_t o = 0; b && s_part && o + 4096 <= s_part->size && s_nfree < 8; o += 4096) {
        bool blank = esp_partition_read(s_part, o, b, 4096) == ESP_OK;
        for (int i = 0; blank && i < 4096; i++) {
            blank = b[i] == 0xFF;
        }
        if (blank) {
            s_free[s_nfree++] = o;
        }
    }
    free(b);
}

static int op_read(uint32_t n)
{
    static uint8_t b[2][4096];
    return esp_partition_read(s_part, (n % 6) * 4096, b[xPortGetCoreID()], 4096);
}

static int op_nvs(uint32_t n)
{
    char v[64];
    snprintf(v, sizeof(v), "%010u abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuv", (unsigned)n);
    esp_err_t e = nvs_set_str(s_nvs, "k", v);
    return e == ESP_OK ? nvs_commit(s_nvs) : e;
}

static int op_cfg(uint32_t n)
{
    char v[64];
    snprintf(v, sizeof(v), "%010u abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuv", (unsigned)n);
    return cfg_set_str("stress", v);
}

/* A write by the task that holds a frame. */
static int op_hold(uint32_t n)
{
    camera_frame_t f;
    bool got = camera_get(&f, 200);
    int e = op_cfg(n);
    if (got) {
        camera_put(&f);
    }
    return e;
}

static int op_erase(uint32_t n)
{
    return s_nfree ? esp_partition_erase_range(s_part, s_free[n % s_nfree], 4096) : ESP_ERR_NOT_FOUND;
}

static int op_write(uint32_t n)
{
    static const DRAM_ATTR uint8_t zero[256];
    return s_nfree ? esp_partition_write(s_part, s_free[0] + (n % 16) * 256, zero, 256) : ESP_ERR_NOT_FOUND;
}

static int op_i2c(uint32_t n)
{
    imu_sample_t s;
    return imu_read(&s) ? 0 : 1;
}

static int op_sd(uint32_t n)
{
    static uint8_t *b;
    if (!b) {
        b = heap_caps_calloc(1, 65536, MALLOC_CAP_SPIRAM);
    }
    FILE *f = fopen("/sdcard/camstress.tmp", "wb");
    int ok = f && b && fwrite(b, 1, 65536, f) == 65536;
    return (f && fclose(f) == 0 && ok) ? 0 : 1;
}

static int op_full(uint32_t n)
{
    static const DRAM_ATTR uint8_t zero[256];
    if (!s_nfree) {
        return ESP_ERR_NOT_FOUND;
    }
    int e = 0;
    for (int i = 0; i < 16; i++) {
        e |= esp_partition_write(s_part, s_free[n % s_nfree] + (size_t)i * 256, zero, 256);
    }
    return e | esp_partition_erase_range(s_part, s_free[n % s_nfree], 4096);
}

static int op_mem(uint32_t n)
{
    static uint8_t *b[2];
    int c = xPortGetCoreID();
    if (!b[c]) {
        b[c] = heap_caps_malloc(512 * 1024, MALLOC_CAP_SPIRAM);
    }
    if (!b[c]) {
        return 1;
    }
    memcpy(b[c] + (n & 1 ? 256 * 1024 : 0), b[c] + (n & 1 ? 0 : 256 * 1024), 256 * 1024);
    return 0;
}

static int op_view(uint32_t n)
{
    static uint8_t *g;
    if (!g) {
        g = heap_caps_malloc(640 * 360, MALLOC_CAP_SPIRAM);
    }
    camera_frame_t f;
    if (!g || !camera_get(&f, 200)) {
        return 0;
    }
    camera_to_grey(&f, 2, g);
    camera_put(&f);
    return 0;
}

static const op_t OPS[] = {
    {"read", op_read, true, false}, {"nvs", op_nvs, true, false},   {"cfg", op_cfg, true, false}, {"erase", op_erase, true, false},
    {"write", op_write, true, false}, {"hold", op_hold, true, false}, {"i2c", op_i2c, false, false}, {"sd", op_sd, false, false},
    {"full", op_full, true, false}, {"mem", op_mem, false, true}, {"view", op_view, false, true},
};

typedef struct {
    const op_t *op;
    uint32_t n, period;
} job_t;

static void load_task(void *arg)
{
    job_t j = *(job_t *)arg;
    free(arg);
    for (uint32_t i = 0; !s_stop && (!j.n || i < j.n); i++) {
        if (j.op->flash) {
            s_flash_core = xPortGetCoreID();
        }
        int64_t t0 = esp_timer_get_time();
        int e = j.op->fn(i);
        uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        s_errs += e != 0;
        if (j.op->back) {
            vTaskDelay(j.period ? pdMS_TO_TICKS(j.period) : 1);
            continue;
        }
        s_ops++;
        s_rec.ops = s_ops;
        s_busy_us += us;
        if (us > s_max_us) {
            s_max_us = us;
        }
        if (j.period) {
            vTaskDelay(pdMS_TO_TICKS(j.period));
        }
    }
    if (j.op->fn == op_write && s_nfree) {
        esp_partition_erase_range(s_part, s_free[0], 4096);
    }
    if (j.op->fn == op_sd) {
        unlink("/sdcard/camstress.tmp");
    }
    s_running--;
    vTaskDelete(NULL);
}

static void beat_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    for (;;) {
        s_beat[core]++;
        if (!core) {
            s_rec.up_ms = (uint32_t)(esp_timer_get_time() / 1000);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void cmd_run(int argc, char **argv)
{
    if (argc < 5) {
        console_err("usage: run <op> <core> <n> <period_ms>");
        return;
    }
    const op_t *op = NULL;
    for (size_t i = 0; i < sizeof(OPS) / sizeof(OPS[0]); i++) {
        if (!strcmp(argv[1], OPS[i].name)) {
            op = &OPS[i];
        }
    }
    int core = atoi(argv[2]);
    if (!op || core < 0 || core > 1 || !s_part) {
        console_err("no such load, or no NVS area");
        return;
    }
    if (op->fn == op_erase || op->fn == op_write || op->fn == op_full) {
        if (s_nvs_run) {
            console_err("not while NVS is written: it could take the page");
            return;
        }
        find_free_pages();
    }
    if (op->fn == op_i2c && !imu_ready() && imu_init() != ESP_OK) {
        console_err("no motion sensor");
        return;
    }
    if (op->fn == op_nvs || op->fn == op_cfg || op->fn == op_hold) {
        s_nvs_run = true;
    }
    if (op->fn == op_sd && !board_sd_mounted() && board_sd_mount() != ESP_OK) {
        console_err("no card");
        return;
    }
    if (!s_running) {
        s_ops = s_errs = s_max_us = 0;
        s_busy_us = 0;
    }
    s_stop = false;
    job_t *j = malloc(sizeof(*j));
    *j = (job_t){op, strtoul(argv[3], NULL, 0), strtoul(argv[4], NULL, 0)};
    s_running++;
    if (xTaskCreatePinnedToCore(load_task, "load", 6144, j, op->back ? 3 : 5, NULL, core) != pdPASS) {
        s_running--;
        free(j);
        console_err("no memory");
        return;
    }
    console_ok("run %s core=%d free_pages=%d", op->name, core, s_nfree);
}

static void cmd_stop(int argc, char **argv)
{
    s_stop = true;
    for (int i = 0; i < 300 && s_running; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_nvs_run = s_running && s_nvs_run;
    console_ok("running=%d", s_running);
}

static void cmd_stat(int argc, char **argv)
{
    camera_status_t c;
    camera_fix_stats_t f;
    camera_status(&c);
    camera_fix_stats(&f);
    console_ok("stat up_ms=%u beat0=%u beat1=%u run=%d ops=%u errs=%u busy_ms=%u max_us=%u cam=%d frames=%u fps=%.1f "
               "cut=%u direct=%u late=%u clamped=%u isr_off=%u/%u/%u",
               (unsigned)(esp_timer_get_time() / 1000), (unsigned)s_beat[0], (unsigned)s_beat[1], s_running,
               (unsigned)s_ops, (unsigned)s_errs, (unsigned)(s_busy_us / 1000), (unsigned)s_max_us, c.open,
               (unsigned)c.frames, c.fps, (unsigned)c.cut, (unsigned)f.direct, (unsigned)f.late, (unsigned)f.clamped,
               (unsigned)s_rec.entered[AT_LIST], (unsigned)s_rec.entered[AT_MSYNC], (unsigned)s_rec.entered[AT_DONE]);
}

static void cmd_last(int argc, char **argv)
{
    if (s_prev.magic != REC_MAGIC) {
        console_ok("last none reset=%d", (int)esp_reset_reason());
        return;
    }
    console_ok("last at=\"%s\" isr_core=%d flash_core=%d ops=%u up_ms=%u table=%u/%u entered=%u/%u/%u left=%u/%u/%u",
               s_prev.at < 5 ? AT[s_prev.at] : "?", (int)s_prev.at_core, (int)s_prev.op_core, (unsigned)s_prev.ops,
               (unsigned)s_prev.up_ms, (unsigned)s_prev.entered[AT_TABLE],
               (unsigned)s_prev.left[AT_TABLE], (unsigned)s_prev.entered[1], (unsigned)s_prev.entered[2],
               (unsigned)s_prev.entered[3], (unsigned)s_prev.left[1], (unsigned)s_prev.left[2], (unsigned)s_prev.left[3]);
}

/* ------------------------------------------------- camera */

static void cmd_cam(int argc, char **argv)
{
    int64_t t0 = esp_timer_get_time();
    esp_err_t e = ESP_OK;
    if (argc > 1 && !strcmp(argv[1], "on")) {
        e = camera_open(CAMERA_RGB565);
    } else {
        camera_close();
    }
    int ms = (int)((esp_timer_get_time() - t0) / 1000);
    e == ESP_OK ? console_ok("cam=%d ms=%d", camera_is_open(), ms) : console_err("camera_open: %s", esp_err_to_name(e));
}

static void cmd_cycle(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 20;
    for (int i = 0; i <= n; i++) {
        int frames = 0, t_open = 0, t_close = 0;
        if (i) {                                    /* 0: before */
            int64_t t0 = esp_timer_get_time();
            esp_err_t e = camera_open(CAMERA_RGB565);
            int64_t t1 = esp_timer_get_time();
            camera_frame_t f;
            while (e == ESP_OK && frames < 3 && camera_get(&f, 1000)) {
                frames++;
                camera_put(&f);
            }
            int64_t t2 = esp_timer_get_time();
            camera_close();
            t_open = (int)((t1 - t0) / 1000);
            t_close = (int)((esp_timer_get_time() - t2) / 1000);
            vTaskDelay(pdMS_TO_TICKS(100));         /* the idle tasks free what has ended */
        }
        console_line("%2d: frames %d, open %d ms, close %d ms, internal free %u, tasks %u", i, frames, t_open, t_close,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)uxTaskGetNumberOfTasks());
    }
    console_ok("cycle");
}

static void cmd_fix(int argc, char **argv)
{
    if (argc < 3) {
        console_err("usage: fix <late> <clamp>");
        return;
    }
    camera_fix_set(atoi(argv[1]), atoi(argv[2]));
    console_ok("late=%d clamp=%d", atoi(argv[1]), atoi(argv[2]));
}

static void cmd_ccm(int argc, char **argv)
{
    int fd = open(ESP_VIDEO_ISP1_DEVICE_NAME, O_RDWR);
    if (fd < 0 || argc < 2) {
        console_err("no ISP device, or no value");
        return;
    }
    esp_video_isp_ccm_t m = {.enable = true, .matrix = {{1, 0, 0}, {0, 1, 0}, {0, 0, strtof(argv[1], NULL)}}};
    struct v4l2_ext_control c = {.id = V4L2_CID_USER_ESP_ISP_CCM, .p_u8 = (uint8_t *)&m, .size = sizeof(m)};
    struct v4l2_ext_controls cs = {.ctrl_class = V4L2_CTRL_CLASS_USER, .count = 1, .controls = &c};
    int r = ioctl(fd, VIDIOC_S_EXT_CTRLS, &cs);
    close(fd);
    console_ok("ccm %s set=%d", argv[1], r);
}

static void cmd_pattern(int argc, char **argv)
{
    i2c_master_dev_handle_t dev;
    i2c_device_config_t dc = {.device_address = 0x36, .scl_speed_hz = 400000};
    uint8_t reg[2] = {0x45, 0x01}, v = 0, w[3];
    esp_err_t e = i2c_master_bus_add_device(board_i2c(), &dc, &dev);
    if (e == ESP_OK) {
        e = i2c_master_transmit_receive(dev, reg, 2, &v, 1, 100);
        w[0] = reg[0];
        w[1] = reg[1];
        w[2] = argc > 1 && atoi(argv[1]) ? (uint8_t)(v | 8) : (uint8_t)(v & ~8);
        e |= i2c_master_transmit(dev, w, 3, 100);
        i2c_master_bus_rm_device(dev);
    }
    console_ok("pattern reg %02x to %02x: %d", v, w[2], e);
}

#define ROWS 720
#define COLS 1280
static float s_rows[2][ROWS], s_cols[2][COLS];

static bool profile(int which, int shift)
{
    camera_frame_t f;
    if (!camera_get(&f, 1000)) {
        return false;
    }
    memset(s_cols[which], 0, sizeof(s_cols[0]));
    for (int y = 0; y < ROWS; y++) {
        const uint16_t *p = (const uint16_t *)(f.data + (size_t)((y + shift) % ROWS) * (size_t)f.stride);
        uint32_t sum = 0;
        for (int x = 0; x < COLS; x++) {
            uint32_t g = (p[x] >> 5) & 63;
            sum += g;
            s_cols[which][x] += (float)g / ROWS;
        }
        s_rows[which][y] = (float)sum / COLS;
    }
    camera_put(&f);
    return true;
}

/* The shift at which the two fit best, without their means (exposure and gain may move). */
static int best_shift(const float *a, const float *b, int n, float *at0, float *best)
{
    float ma = 0, mb = 0, lo = 1e9f;
    int at = 0;
    for (int i = 0; i < n; i++) {
        ma += a[i] / n;
        mb += b[i] / n;
    }
    for (int d = 0; d < n; d++) {
        float s = 0;
        for (int i = 0; i < n; i += 2) {
            s += fabsf((a[i] - ma) - (b[(i + d) % n] - mb));
        }
        s = s * 2 / n;
        if (d == 0) {
            *at0 = s;
        }
        if (s < lo) {
            lo = s;
            at = d;
        }
    }
    *best = lo;
    return at > n / 2 ? at - n : at;
}

static void cmd_roll(int argc, char **argv)
{
    if (argc < 2) {
        console_err("usage: roll ref | <n> [rows]");
        return;
    }
    if (!strcmp(argv[1], "ref")) {
        bool ok = profile(0, 0);
        float lo = 1e9f, hi = 0, clo = 1e9f, chi = 0;
        for (int i = 0; i < ROWS; i++) {
            lo = fminf(lo, s_rows[0][i]);
            hi = fmaxf(hi, s_rows[0][i]);
        }
        for (int i = 0; i < COLS; i++) {
            clo = fminf(clo, s_cols[0][i]);
            chi = fmaxf(chi, s_cols[0][i]);
        }
        console_ok("roll ref=%d rows %.2f..%.2f cols %.2f..%.2f", ok, lo, hi, clo, chi);
        return;
    }
    int n = atoi(argv[1]), shift = argc > 2 ? atoi(argv[2]) : 0, got = 0, moved = 0, last_r = 0, last_c = 0;
    float worst = 0, a0, b;
    for (int i = 0; i < n; i++) {
        if (!profile(1, shift)) {
            continue;
        }
        got++;
        last_r = best_shift(s_rows[0], s_rows[1], ROWS, &a0, &b);
        worst = fmaxf(worst, a0);
        last_c = best_shift(s_cols[0], s_cols[1], COLS, &a0, &b);
        worst = fmaxf(worst, a0);
        moved += abs(last_r) > 1 || abs(last_c) > 1;
    }
    console_ok("roll frames=%d moved=%d last_rows=%d last_cols=%d worst_diff=%.2f", got, moved, last_r, last_c, worst);
}

static void cmd_blue(int argc, char **argv)
{
    int fd = open(ESP_VIDEO_ISP1_DEVICE_NAME, O_RDWR);
    if (fd < 0 || argc < 2) {
        console_err("no ISP device, or no value");
        return;
    }
    struct v4l2_ext_control c = {.id = V4L2_CID_BLUE_BALANCE, .value = (int)(strtof(argv[1], NULL) * V4L2_CID_BLUE_BALANCE_DEN)};
    struct v4l2_ext_controls cs = {.ctrl_class = V4L2_CID_USER_CLASS, .count = 1, .controls = &c};
    int r = ioctl(fd, VIDIOC_S_EXT_CTRLS, &cs);
    close(fd);
    console_ok("blue %s set=%d", argv[1], r);
}

static void cmd_snap(int argc, char **argv)
{
    camera_frame_t f;
    uint8_t *g = heap_caps_malloc(320 * 180, MALLOC_CAP_SPIRAM), *o = heap_caps_malloc(160 * 90, MALLOC_CAP_SPIRAM);
    if (g && o && camera_get(&f, 1000)) {
        camera_to_grey(&f, 4, g);
        camera_put(&f);
        for (int y = 0; y < 90; y++) {
            for (int x = 0; x < 160; x++) {
                o[y * 160 + x] = g[y * 2 * 320 + x * 2];
            }
        }
        console_send_blob(o, 160 * 90);
        console_ok("snap 160x90 seq=%u", (unsigned)f.seq);
    } else {
        console_err("no frame");
    }
    free(g);
    free(o);
}

static void cmd_inexit(int argc, char **argv)
{
    camera_exit_stop();
    int e = 0;
    for (int i = 0; i < 20; i++) {
        e |= op_cfg((uint32_t)i);
    }
    console_ok("20 writes after camera_exit_stop: %d", e);
}

void app_main(void)
{
    memcpy(&s_prev, (const void *)&s_rec, sizeof(s_prev));
    memset((void *)&s_rec, 0, sizeof(s_prev));
    s_rec.magic = REC_MAGIC;
    static const sapp_info_t info = {.name = "Camera stress", .id = "camstress"};
    sapp_init(&info);
    console_register("cam", "cam on|off", cmd_cam);
    console_register("cycle", "cycle <n>: open and close the camera n times", cmd_cycle);
    console_register("fix", "fix <late> <clamp>: tab5_camera's repairs on or off", cmd_fix);
    console_register("run", "run <op> <core> <n> <period_ms>: start a load", cmd_run);
    console_register("stop", "stop the loads", cmd_stop);
    console_register("stat", "stat: counters", cmd_stat);
    console_register("last", "last: where the frame interrupt was at the reset", cmd_last);
    console_register("ccm", "ccm <x>: color matrix with x in the blue corner", cmd_ccm);
    console_register("blue", "blue <x>: blue balance gain", cmd_blue);
    console_register("pattern", "pattern 0|1: the sensor's test picture", cmd_pattern);
    console_register("roll", "roll ref | <n> [rows]: is the picture where it was", cmd_roll);
    console_register("snap", "snap: a small grey picture", cmd_snap);
    console_register("inexit", "inexit: settings writes after camera_exit_stop()", cmd_inexit);
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NULL);
    ESP_ERROR_CHECK(nvs_open("stress", NVS_READWRITE, &s_nvs));
    if (board_init() != ESP_OK || board_display_init() != ESP_OK) {
        ESP_LOGE(TAG, "no board or display");
    }
    board_backlight(20);
    for (int i = 0; i < 2; i++) {
        xTaskCreatePinnedToCore(beat_task, "beat", 2560, (void *)(intptr_t)i, 2, NULL, i);
    }
    ESP_LOGI(TAG, "ready, reset reason %d, display DMA on core %d", (int)esp_reset_reason(), board_display_dma_core());
}
