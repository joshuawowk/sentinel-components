/*
 * Flash jobs on the "flasher" task, see flasher.h. The target is only ever reached through the
 * USB serial adapter on USB-A; nothing here touches the Tab5's own flash.
 *
 * Library: espressif/esp-serial-flasher 2.1.0 (port in flash_port.c). Writes are compressed
 * (dfl.c) when that makes them smaller, and every region is checked with the target's MD5 command.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "board.h"
#include "baud.h"
#include "dfl.h"
#include "esp_loader.h"
#include "flash_port.h"
#include "flasher.h"
#include "imgrules.h"
#include "md5.h"
#include "monfilter.h"
#include "progress.h"
#include "resetseq.h"
#include "sapp_usbserial.h"

static const char *TAG = "flasher";

/* imgrules.c numbers the chips as the library does */
_Static_assert(ESP_MAX_CHIP == CHIP_COUNT, "chip table and library enum differ");
_Static_assert(ESP32_CHIP == 1 && ESP32S2_CHIP == 2 && ESP32C3_CHIP == 3 && ESP32S3_CHIP == 4 && ESP32C6_CHIP == 8 &&
                   ESP32H2_CHIP == 7 && ESP32P4_CHIP == 9,
               "chip table and library enum differ");

#define WRITE_BLOCK 1024            /* the block size every example of the library uses, with and without the stub */
#define CHUNK (64 * 1024)           /* file reads, compression pieces, flash reads */
#define MONITOR_MS 10000
#define MON_RING 4096
#define MAX_COMPRESS (16u << 20)
#define ZMARKS (MAX_COMPRESS / CHUNK)
#define WRITE_MS_PER_MB 40000       /* esptool's allowance for erasing and writing, per MB written */
#define WRITE_MS_MIN 3000

typedef struct {
    fl_op_t op;
    char image[IMG_NAME_MAX];
    img_plan_t plan;
    bool backup;
    uint32_t r_off, r_len;
    char r_file[160];
    char port[12];
} job_t;

static SemaphoreHandle_t s_mux;
static TaskHandle_t s_task;
static job_t s_job;
static fl_status_t s_st;
static fl_info_t s_info;
static char s_port_id[12];
static atomic_bool s_stop;
static prog_t s_prog;
static uint64_t s_wire;
static char s_mon[MON_RING];
static uint32_t s_mon_total;

/* ---------------------------------------------------------------- status */

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }
static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void set_phase(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_phase(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    lock();
    vsnprintf(s_st.phase, sizeof(s_st.phase), fmt, ap);
    unlock();
    va_end(ap);
}

static void set_msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    lock();
    vsnprintf(s_st.msg, sizeof(s_st.msg), fmt, ap);
    unlock();
    va_end(ap);
}

static void publish_progress(void)
{
    lock();
    s_st.pct = prog_percent(&s_prog);
    s_st.done = s_prog.done;
    s_st.total = s_prog.total;
    s_st.rate = prog_rate(&s_prog);
    s_st.eta_s = prog_eta_s(&s_prog);
    unlock();
}

static void progress(uint64_t done_raw)
{
    static uint32_t last;
    uint32_t t = now_ms();
    prog_set(&s_prog, done_raw, s_wire, t);
    if (t - last >= 100 || done_raw >= s_prog.total) {
        last = t;
        publish_progress();
    }
}

void fl_status(fl_status_t *s)
{
    lock();
    *s = s_st;
    unlock();
}

bool fl_info(fl_info_t *i)
{
    lock();
    *i = s_info;
    unlock();
    return i->valid;
}

void fl_set_port(const char *id)
{
    lock();
    snprintf(s_port_id, sizeof(s_port_id), "%s", id ? id : "");
    unlock();
}

const char *fl_port(void) { return s_port_id; }

size_t fl_monitor_read(char *out, size_t cap, uint32_t *pos)
{
    lock();
    uint32_t from = *pos;
    if (s_mon_total - from > MON_RING) {
        from = s_mon_total - MON_RING;
    }
    size_t n = 0;
    while (from < s_mon_total && n < cap) {
        out[n++] = s_mon[from % MON_RING];
        from++;
    }
    *pos = from;
    unlock();
    return n;
}

static void mon_clear(void)
{
    lock();
    s_mon_total = 0;
    unlock();
}

static void mon_add(const char *t, size_t n)
{
    lock();
    for (size_t i = 0; i < n; i++) {
        s_mon[s_mon_total++ % MON_RING] = t[i];
    }
    unlock();
}

/* ---------------------------------------------------------------- options */

static void (*s_opts_fn)(fl_opts_t *out);

void fl_set_opts_fn(void (*fn)(fl_opts_t *out))
{
    s_opts_fn = fn;
}

void fl_get_opts(fl_opts_t *o)
{
    *o = (fl_opts_t){.baud = 460800, .verify = true, .reset_mode = RS_MODE_AUTO};
    if (s_opts_fn) {
        s_opts_fn(o);
    }
    o->baud = baud_normalize(o->baud);
    if (o->reset_mode != RS_MODE_NONE) {
        o->reset_mode = RS_MODE_AUTO;
    }
}

static uint32_t opt_baud(void) { fl_opts_t o; fl_get_opts(&o); return o.baud; }
static bool opt_verify(void) { fl_opts_t o; fl_get_opts(&o); return o.verify; }
static int opt_reset_mode(void) { fl_opts_t o; fl_get_opts(&o); return o.reset_mode; }

/* 8N1 with both control lines released (asserted, they could hold the target in reset or in its
 * boot mode); a buffer that holds a good part of a flash block. */
static esp_err_t port_open(const usbser_port_t *p, uint32_t baud)
{
    const usbser_cfg_t cfg = {.out_buffer_size = 4096, .in_buffer_size = 512, .dtr = false, .rts = false};
    const usbser_line_t line = USBSER_LINE_8N1(baud);
    return usbser_open(p, &line, &cfg);
}

/* ---------------------------------------------------------------- the library and its errors */

static const char *loader_err(esp_loader_error_t e)
{
    switch (e) {
    case ESP_LOADER_SUCCESS: return "ok";
    case ESP_LOADER_ERROR_FAIL: return "the adapter or the target failed";
    case ESP_LOADER_ERROR_TIMEOUT: return "no answer from the target";
    case ESP_LOADER_ERROR_IMAGE_SIZE: return "the image does not fit in the target's flash";
    case ESP_LOADER_ERROR_INVALID_MD5: return "what the target holds does not match the file (MD5 differs)";
    case ESP_LOADER_ERROR_INVALID_PARAM: return "bad parameter (offset or size)";
    case ESP_LOADER_ERROR_INVALID_TARGET: return "unsupported chip or revision";
    case ESP_LOADER_ERROR_UNSUPPORTED_CHIP: return "unsupported chip or flash";
    case ESP_LOADER_ERROR_UNSUPPORTED_FUNC: return "the target does not support this";
    case ESP_LOADER_ERROR_INVALID_RESPONSE: return "garbled answer from the target (try a lower baud rate)";
    case ESP_LOADER_ERROR_EFUSE_BLOCK_IN_USE:
    case ESP_LOADER_ERROR_EFUSE_BURN_FAILED: return "eFuse error";
    }
    return "unknown error";
}

static bool stopped(void) { return atomic_load(&s_stop); }

typedef struct {
    esp_loader_t loader;
    fl_port_t port;
    usbser_port_t adapter;
    bool open;
    bool linked;
} sess_t;

static void sess_close(sess_t *s)
{
    if (s->linked) {
        esp_loader_deinit(&s->loader);
        s->linked = false;
    }
    if (s->open) {
        usbser_close();
        s->open = false;
    }
}

static bool pick_port(const char *want, usbser_port_t *out)
{
    usbser_port_t p[USBSER_MAX_PORTS];
    int n = usbser_list(p, USBSER_MAX_PORTS);
    for (int i = 0; i < n; i++) {
        if (!want[0] || !strcmp(p[i].id, want)) {
            *out = p[i];
            return true;
        }
    }
    if (want[0] && n > 0) {         /* the chosen one is gone: the first adapter */
        *out = p[0];
        return true;
    }
    return false;
}

/* Open the adapter, get into the bootloader, connect (with the stub unless rom_only), then raise the baud rate. */
static esp_loader_error_t sess_open(sess_t *s, const char *port_id, bool rom_only, bool fast)
{
    memset(s, 0, sizeof(*s));
    if (!pick_port(port_id, &s->adapter)) {
        set_msg("No USB serial adapter found on USB-A. Plug the board's cable in and try again.");
        return ESP_LOADER_ERROR_FAIL;
    }
    uint32_t plan[3];
    int np = baud_plan(s->adapter.vid, fast ? opt_baud() : BAUD_SYNC, plan);
    esp_loader_error_t err = ESP_LOADER_ERROR_FAIL;
    for (int i = 0; i < np; i++) {
        memset(s, 0, sizeof(*s));
        pick_port(port_id, &s->adapter);
        if (port_open(&s->adapter, BAUD_SYNC) != ESP_OK) {
            set_msg("Could not open %s (%s)", s->adapter.id, s->adapter.name);
            return ESP_LOADER_ERROR_FAIL;
        }
        s->open = true;
        s->port.base.ops = &fl_port_ops;
        s->port.vid = s->adapter.vid;
        s->port.pid = s->adapter.pid;
        s->port.reset_mode = opt_reset_mode();
        s->port.min_timeout_ms = 0;
        if (esp_loader_init_serial(&s->loader, &s->port.base) != ESP_LOADER_SUCCESS) {
            sess_close(s);
            return ESP_LOADER_ERROR_FAIL;
        }
        s->linked = true;
        set_phase(rom_only ? "Connecting to the target" : "Connecting and loading the flasher stub");
        esp_loader_connect_args_t args = ESP_LOADER_CONNECT_DEFAULT();
        args.trials = 12;
        err = rom_only ? esp_loader_connect(&s->loader, &args) : esp_loader_connect_with_stub(&s->loader, &args);
        if (err != ESP_LOADER_SUCCESS) {
            if (err == ESP_LOADER_ERROR_TIMEOUT && rs_pick(s->adapter.vid, s->adapter.pid, s->port.reset_mode) == RS_NONE) {
                set_msg("No answer. Hold BOOT, tap RESET, release BOOT, then start again.");
            } else if (err == ESP_LOADER_ERROR_TIMEOUT) {
                set_msg("No answer from the target. Check the cable, or set Reset mode to None and hold BOOT while tapping RESET.");
            } else {
                set_msg("Could not connect: %s", loader_err(err));
            }
            sess_close(s);
            return err;
        }
        if (plan[i] == BAUD_SYNC) {
            return ESP_LOADER_SUCCESS;
        }
        set_phase("Changing the baud rate to %u", (unsigned)plan[i]);
        err = esp_loader_change_transmission_rate(&s->loader, plan[i]);
        if (err == ESP_LOADER_SUCCESS) {
            return ESP_LOADER_SUCCESS;
        }
        ESP_LOGW(TAG, "baud %u failed (%s), starting again slower", (unsigned)plan[i], loader_err(err));
        sess_close(s);              /* the two sides may disagree now: reconnect from 115200 */
    }
    set_msg("Could not connect: %s", loader_err(err));
    return err;
}

static void sess_restart_target(sess_t *s)
{
    usbser_set_baud(BAUD_SYNC);
    esp_loader_reset_target(&s->loader);
}

/* ---------------------------------------------------------------- detect */

/* esp-serial-flasher 2.1.0 sets flash_encryption_enabled from the parity of the KEY_PURPOSE bits,
 * so any chip with key purposes programmed reads as encrypted. Flash encryption is on when
 * SPI_BOOT_CRYPT_CNT (FLASH_CRYPT_CNT on the ESP32) has an odd number of bits set, as esptool
 * checks it. Register and mask per chip from esptool 5.7.0 targets/. Returns -1 if unknown. */
static int read_flash_crypt_on(esp_loader_t *ld, int chip)
{
    static const struct {
        int chip;
        uint32_t reg, mask;
    } t[] = {
        {ESP32_CHIP, 0x3FF5A000, 0x7Fu << 20},
        {ESP32S2_CHIP, 0x3F41A034, 0x7u << 18},
        {ESP32C3_CHIP, 0x60008834, 0x7u << 18},
        {ESP32S3_CHIP, 0x60007034, 0x7u << 18},
        {ESP32C2_CHIP, 0x60008830, 0x7u << 7},
        {ESP32C5_CHIP, 0x600B4834, 0x7u << 16},
        {ESP32C6_CHIP, 0x600B0834, 0x7u << 18},
        {ESP32P4_CHIP, 0x5012D034, 0x7u << 18},
        {ESP32C61_CHIP, 0x600B4830, 0x7u << 23},
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        uint32_t v;
        if (t[i].chip == chip && esp_loader_read_register(ld, t[i].reg, &v) == ESP_LOADER_SUCCESS) {
            return __builtin_popcount(v & t[i].mask) & 1;
        }
    }
    return -1;
}

static void job_detect(const job_t *j)
{
    sess_t s;
    esp_loader_error_t e = sess_open(&s, j->port, true, false);
    if (e != ESP_LOADER_SUCCESS) {
        return;
    }
    fl_info_t in = {.valid = true};
    snprintf(in.port, sizeof(in.port), "%s", s.adapter.id);
    in.vid = s.adapter.vid;
    in.pid = s.adapter.pid;
    snprintf(in.bridge, sizeof(in.bridge), "%s", s.adapter.name);
    in.chip_id = (int)esp_loader_get_target(&s.loader);
    snprintf(in.chip, sizeof(in.chip), "%s", chip_name(in.chip_id));
    in.have_rev = esp_loader_get_chip_revision(&s.loader, &in.rev) == ESP_LOADER_SUCCESS;
    in.have_mac = esp_loader_read_mac(&s.loader, in.mac) == ESP_LOADER_SUCCESS;
    if (esp_loader_flash_detect_size(&s.loader, &in.flash_size) != ESP_LOADER_SUCCESS) {
        in.flash_size = 0;
    }
    esp_loader_target_security_info_t sec;
    if (esp_loader_get_security_info(&s.loader, &sec) == ESP_LOADER_SUCCESS) {
        in.sec_known = 1;
        int on = read_flash_crypt_on(&s.loader, in.chip_id);
        in.flash_enc = on >= 0 ? on == 1 : sec.flash_encryption_enabled;
        in.secure_dl = sec.secure_download_mode_enabled;
        in.secure_boot = sec.secure_boot_enabled;
    }
    lock();
    s_info = in;
    unlock();
    sess_restart_target(&s);
    sess_close(&s);
    char sz[16] = "unknown";
    if (in.flash_size) {
        fmt_size(sz, sizeof(sz), in.flash_size);
    }
    lock();
    s_st.result = FL_RES_OK;
    unlock();
    set_msg("%s found, flash %s", in.chip, sz);
}

/* ---------------------------------------------------------------- reading flash */

static bool ensure_info_for_read(sess_t *s, uint32_t *flash_size)
{
    esp_loader_error_t e = esp_loader_flash_detect_size(&s->loader, flash_size);
    if (e != ESP_LOADER_SUCCESS || *flash_size == 0) {
        set_msg("Could not tell how big the target's flash is");
        return false;
    }
    return true;
}

/* Read [off, off+len) to path; removes the file again unless it is whole. */
static fl_res_t read_to_file(sess_t *s, uint32_t off, uint32_t len, const char *path)
{
    uint8_t *buf = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM);
    FILE *f = fopen(path, "wb");
    fl_res_t res = FL_RES_ERROR;
    if (!buf || !f) {
        set_msg(!f ? "Could not create %s" : "Out of memory", path);
        goto out;
    }
    uint32_t done = 0;
    while (done < len) {
        if (stopped()) {
            res = FL_RES_STOPPED;
            goto out;
        }
        uint32_t k = len - done < CHUNK ? len - done : CHUNK;
        esp_loader_error_t e = esp_loader_flash_read(&s->loader, buf, off + done, k);
        if (e != ESP_LOADER_SUCCESS) {
            set_msg("Reading flash at 0x%x failed: %s", (unsigned)(off + done), loader_err(e));
            goto out;
        }
        if (fwrite(buf, 1, k, f) != k) {
            set_msg("Writing to the SD card failed (full?)");
            goto out;
        }
        done += k;
        s_wire = done;
        progress(done);
    }
    res = FL_RES_OK;
out:
    if (f) {
        fclose(f);
        if (res != FL_RES_OK) {
            remove(path);
        }
    }
    free(buf);
    return res;
}

static void job_read(const job_t *j)
{
    sess_t s;
    img_make_dirs();
    if (sess_open(&s, j->port, false, true) != ESP_LOADER_SUCCESS) {
        return;
    }
    uint32_t size;
    fl_res_t res = FL_RES_ERROR;
    if (ensure_info_for_read(&s, &size)) {
        uint32_t len = j->r_len ? j->r_len : (size > j->r_off ? size - j->r_off : 0);
        if (len == 0 || (uint64_t)j->r_off + len > size) {
            set_msg("That range is beyond the target's %u byte flash", (unsigned)size);
        } else {
            prog_init(&s_prog, len, now_ms());
            s_wire = 0;
            set_phase("Reading flash to %s", j->r_file);
            res = read_to_file(&s, j->r_off, len, j->r_file);
            if (res == FL_RES_OK) {
                set_msg("Read %u bytes to %s", (unsigned)len, j->r_file);
            } else if (res == FL_RES_STOPPED) {
                set_msg("Stopped. The partial file was removed.");
            }
        }
    }
    sess_restart_target(&s);
    sess_close(&s);
    lock();
    s_st.result = res;
    unlock();
}

/* ---------------------------------------------------------------- erase */

static void job_erase(const job_t *j)
{
    sess_t s;
    if (sess_open(&s, j->port, false, true) != ESP_LOADER_SUCCESS) {
        return;
    }
    set_phase("Erasing the whole flash (cannot be stopped)");
    esp_loader_error_t e = esp_loader_flash_erase(&s.loader);
    fl_res_t res = FL_RES_ERROR;
    if (e == ESP_LOADER_SUCCESS) {
        set_msg("Flash erased. The target will not start until something is written.");
        res = FL_RES_OK;
    } else {
        set_msg("Erase failed: %s", loader_err(e));
    }
    sess_restart_target(&s);
    sess_close(&s);
    lock();
    s_st.result = res;
    unlock();
}

/* ---------------------------------------------------------------- write */

typedef struct {
    uint8_t *chunk;             /* CHUNK bytes */
    uint8_t *zout;              /* compressed output (PSRAM) */
    int32_t *zwork;             /* DFL_WORK_BYTES (PSRAM) */
    uint64_t raw_done;          /* raw bytes of finished regions */
    uint64_t raw_total;
} wctx_t;

/* Fill a chunk from the file, padding the last one to a multiple of 4 with 0xFF. Returns bytes, or -1. */
static int read_chunk(FILE *f, uint8_t *buf, uint32_t want, uint32_t left_in_file)
{
    uint32_t k = want < left_in_file ? want : left_in_file;
    if (fread(buf, 1, k, f) != k) {
        return -1;
    }
    uint32_t padded = pad4(k);
    if (left_in_file <= want) {         /* the end of the file: pad */
        memset(buf + k, 0xFF, padded - k);
        return (int)padded;
    }
    return (int)k;
}

/* Compressed output size after each CHUNK piece of the region being written. */
static uint32_t s_zmark[ZMARKS];
static int s_nzmark;

/*
 * How long to wait for the answer to the compressed block [from, to). The target inflates a block
 * and writes it before it answers, and one 1 KB block of a blank (0xFF) area can stand for a
 * megabyte of flash: the library's 1 s per block is then far too short (a 4 MB merged image failed
 * on the Tab5 that way). esptool allows 40 s per MB written. The raw size here is every whole
 * piece whose output overlaps the block or the one before it (dfl keeps up to 8 bytes of a piece
 * in its bit buffer, so the edges are widened by 8).
 */
static uint32_t block_timeout_ms(uint32_t from, uint32_t to)
{
    int a = 0;
    while (a < s_nzmark - 1 && s_zmark[a] + 8 <= from) {
        a++;
    }
    int b = a;
    while (b < s_nzmark - 1 && s_zmark[b] < to + 8) {
        b++;
    }
    uint64_t raw = (uint64_t)(b - a + 1) * CHUNK;
    uint32_t ms = (uint32_t)(raw * WRITE_MS_PER_MB / (1024 * 1024));
    return ms < WRITE_MS_MIN ? WRITE_MS_MIN : ms;
}

static esp_loader_error_t write_region(sess_t *s, wctx_t *w, const plan_file_t *pf, const char *label, fl_res_t *res)
{
    FILE *f = fopen(pf->path, "rb");
    if (!f) {
        set_msg("Could not open %s", label);
        return ESP_LOADER_ERROR_FAIL;
    }
    uint32_t padded = pad4(pf->len);
    md5_t md;
    md5_init(&md);
    bool deflate = false;
    uint32_t zn = 0;
    esp_loader_error_t e = ESP_LOADER_SUCCESS;
    bool io_fail = false;

    if (padded >= 4096 && padded <= MAX_COMPRESS && w->zout && w->zwork) {
        set_phase("Compressing %s", label);
        dfl_t d;
        dfl_begin(&d, w->zout, padded, w->zwork);
        s_nzmark = 0;
        uint32_t left = pf->len;
        bool ok = true;
        while (left > 0 && ok) {
            if (stopped()) {
                fclose(f);
                *res = FL_RES_STOPPED;
                return ESP_LOADER_ERROR_FAIL;
            }
            int n = read_chunk(f, w->chunk, CHUNK, left);
            if (n < 0) {
                io_fail = true;
                break;
            }
            uint32_t consumed = left < CHUNK ? left : CHUNK;
            md5_update(&md, w->chunk, (size_t)n);
            left -= consumed;
            ok = dfl_feed(&d, w->chunk, (size_t)n, left == 0);
            if (s_nzmark < ZMARKS) {
                s_zmark[s_nzmark++] = (uint32_t)dfl_size(&d);
            }
        }
        if (!io_fail && ok && dfl_size(&d) < padded - padded / 20) {
            deflate = true;
            zn = (uint32_t)dfl_size(&d);
        }
        if (!deflate) {
            md5_init(&md);              /* the plain path hashes again as it sends */
            rewind(f);
        }
    }
    if (io_fail) {
        fclose(f);
        set_msg("Reading %s from the SD card failed", label);
        return ESP_LOADER_ERROR_FAIL;
    }

    uint64_t base_raw = w->raw_done;
    uint64_t wire_before = s_wire;
    set_phase("Writing %s at 0x%x", label, (unsigned)pf->off);
    if (deflate) {
        esp_loader_flash_deflate_cfg_t cfg = {.offset = pf->off, .image_size = padded, .compressed_size = zn, .block_size = WRITE_BLOCK};
        e = esp_loader_flash_deflate_start(&s->loader, &cfg);
        uint32_t sent = 0;
        uint8_t payload[WRITE_BLOCK];
        while (e == ESP_LOADER_SUCCESS && sent < zn) {
            if (stopped()) {
                *res = FL_RES_STOPPED;
                break;
            }
            uint32_t k = zn - sent < WRITE_BLOCK ? zn - sent : WRITE_BLOCK;
            memcpy(payload, w->zout + sent, k);
            s->port.min_timeout_ms = block_timeout_ms(sent >= WRITE_BLOCK ? sent - WRITE_BLOCK : 0, sent + k);
            e = esp_loader_flash_deflate_write(&s->loader, &cfg, payload, k);
            sent += k;
            s_wire = wire_before + sent;
            progress(base_raw + prog_scale(sent, zn, padded));
        }
        if (*res == FL_RES_STOPPED || e != ESP_LOADER_SUCCESS) {
            esp_loader_flash_deflate_finish(&s->loader, &cfg);      /* best effort: leaves the stub idle */
        } else {
            e = esp_loader_flash_deflate_finish(&s->loader, &cfg);
        }
        s->port.min_timeout_ms = 0;
    } else {
        esp_loader_flash_cfg_t cfg = {.offset = pf->off, .image_size = padded, .block_size = WRITE_BLOCK, .skip_verify = true};
        e = esp_loader_flash_start(&s->loader, &cfg);
        uint32_t left = pf->len, sent = 0;
        while (e == ESP_LOADER_SUCCESS && left > 0 && *res != FL_RES_STOPPED) {
            int n = read_chunk(f, w->chunk, CHUNK, left);
            if (n < 0) {
                set_msg("Reading %s from the SD card failed", label);
                e = ESP_LOADER_ERROR_FAIL;
                break;
            }
            left -= left < CHUNK ? left : CHUNK;
            md5_update(&md, w->chunk, (size_t)n);
            for (int off = 0; off < n && e == ESP_LOADER_SUCCESS; off += WRITE_BLOCK) {
                if (stopped()) {
                    *res = FL_RES_STOPPED;
                    break;
                }
                int k = n - off < WRITE_BLOCK ? n - off : WRITE_BLOCK;
                e = esp_loader_flash_write(&s->loader, &cfg, w->chunk + off, (uint32_t)k);
                sent += (uint32_t)k;
                s_wire = wire_before + sent;
                progress(base_raw + sent);
            }
        }
        if (e == ESP_LOADER_SUCCESS && *res != FL_RES_STOPPED) {
            e = esp_loader_flash_finish(&s->loader, &cfg);
        }
    }
    fclose(f);
    if (*res == FL_RES_STOPPED) {
        return ESP_LOADER_ERROR_FAIL;
    }
    if (e != ESP_LOADER_SUCCESS) {
        set_msg("Writing %s failed: %s", label, loader_err(e));
        return e;
    }
    w->raw_done = base_raw + padded;
    s_wire = wire_before + (deflate ? zn : padded);
    progress(w->raw_done);
    if (opt_verify()) {
        set_phase("Verifying %s", label);
        uint8_t dig[16];
        char hex[33];
        md5_final(&md, dig);
        md5_hex(dig, hex);
        e = esp_loader_flash_verify_known_md5(&s->loader, pf->off, padded, (const uint8_t *)hex);
        if (e != ESP_LOADER_SUCCESS) {
            set_msg("Check of %s failed: %s", label, loader_err(e));
            return e;
        }
    }
    return ESP_LOADER_SUCCESS;
}

static const char *base_name(const char *path)
{
    const char *p = strrchr(path, '/');
    return p ? p + 1 : path;
}

static void monitor_after(sess_t *s)
{
    /* The target runs its application at 115200; show what it prints for a while. */
    mon_clear();
    set_phase("Target restarted: its output for %d s", MONITOR_MS / 1000);
    lock();
    s_st.op = FL_OP_MONITOR;
    unlock();
    monfilter_t mf;
    monfilter_init(&mf);
    int64_t end = esp_timer_get_time() + (int64_t)MONITOR_MS * 1000;
    uint8_t raw[128];
    char txt[128];
    while (esp_timer_get_time() < end && !stopped()) {
        if (usbser_state() == USBSER_LOST) {
            /* a target with its own USB port drops off the bus when it restarts and comes back as the application */
            uint16_t vid = s->adapter.vid, pid = s->adapter.pid;
            usbser_close();
            usbser_port_t p[USBSER_MAX_PORTS];
            int n = usbser_list(p, USBSER_MAX_PORTS);
            for (int i = 0; i < n; i++) {
                if (p[i].vid == vid && p[i].pid == pid && port_open(&p[i], BAUD_SYNC) == ESP_OK) {
                    break;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        size_t n = usbser_read_some(raw, sizeof(raw), 100);
        if (n) {
            size_t t = monfilter_feed(&mf, raw, n, txt, sizeof(txt));
            if (t) {
                mon_add(txt, t);
            }
        }
    }
}

static void job_write(const job_t *j)
{
    sess_t s;
    wctx_t w = {0};
    fl_res_t res = FL_RES_ERROR;
    if (sess_open(&s, j->port, false, true) != ESP_LOADER_SUCCESS) {
        return;
    }
    int chip = (int)esp_loader_get_target(&s.loader);
    chipchk_t cc = chip_check(j->plan.chip, chip);
    char why[220];
    chip_explain(why, sizeof(why), j->plan.chip, chip, cc);
    if (chipchk_refuses(cc)) {
        set_msg("%s", why);
        goto done_no_reset;
    }
    /* Read the security state again (the target may not be the one detected) and refuse a
     * target a plain image would brick, or one whose flash size nobody knows. */
    bool sec_known = false, enc = false, sb = false, sdl = false;
    esp_loader_target_security_info_t sec;
    if (esp_loader_get_security_info(&s.loader, &sec) == ESP_LOADER_SUCCESS) {
        sec_known = true;
        sdl = sec.secure_download_mode_enabled;
        sb = sec.secure_boot_enabled;
        int on = sdl ? -1 : read_flash_crypt_on(&s.loader, chip);
        enc = on >= 0 ? on == 1 : sec.flash_encryption_enabled;
    }
    uint32_t flash = 0;
    if (sdl || esp_loader_flash_detect_size(&s.loader, &flash) != ESP_LOADER_SUCCESS) {
        flash = 0;
        ESP_LOGW(TAG, "flash size unknown");
    }
    uint32_t bound = 0;
    wcheck_t wc = write_check(sec_known, enc, sb, sdl, flash, flashsize_parse(j->plan.flash_size), &bound);
    if (wc != WCHK_OK) {
        set_msg("%s", wcheck_text(wc));
        goto done_no_reset;
    }
    region_t reg[FARGS_MAX_FILES];
    for (int i = 0; i < j->plan.nfiles; i++) {
        reg[i] = (region_t){j->plan.files[i].off, j->plan.files[i].len};
        w.raw_total += pad4(j->plan.files[i].len);
    }
    int bad;
    regcheck_t rc = regions_check(reg, j->plan.nfiles, bound, &bad);
    if (rc != REG_OK) {
        set_msg("%s (%s)", regcheck_text(rc), bad >= 0 ? base_name(j->plan.files[bad].path) : "");
        goto done_no_reset;
    }
    uint32_t built_for = flashsize_parse(j->plan.flash_size);
    if (built_for && flash && built_for > flash) {
        ESP_LOGW(TAG, "image built for %s flash, target has %u bytes", j->plan.flash_size, (unsigned)flash);
    }

    w.chunk = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM);
    w.zwork = heap_caps_malloc(DFL_WORK_BYTES, MALLOC_CAP_SPIRAM);
    uint32_t biggest = 0;
    for (int i = 0; i < j->plan.nfiles; i++) {
        if (pad4(j->plan.files[i].len) > biggest) {
            biggest = pad4(j->plan.files[i].len);
        }
    }
    w.zout = biggest <= MAX_COMPRESS ? heap_caps_malloc(biggest, MALLOC_CAP_SPIRAM) : NULL;
    if (!w.chunk) {
        set_msg("Out of memory");
        goto done_no_reset;
    }

    if (j->backup) {
        uint8_t mac[6] = {0};
        uint32_t size = flash;
        esp_loader_read_mac(&s.loader, mac);
        if (!size) {
            set_msg("Backup needs the flash size, which the target did not report");
            goto done_no_reset;
        }
        img_make_dirs();
        time_t t = time(NULL);
        struct tm tm;
        gmtime_r(&t, &tm);
        char nm[64], path[sizeof(nm) + IMG_DIR_MAX + 10];
        backup_name(nm, sizeof(nm), mac, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
        snprintf(path, sizeof(path), "%s/%s", img_backup_dir(), nm);
        prog_init(&s_prog, size, now_ms());
        s_wire = 0;
        set_phase("Backing up the flash to %s", nm);
        fl_res_t br = read_to_file(&s, 0, size, path);
        if (br != FL_RES_OK) {
            res = br;
            if (br == FL_RES_STOPPED) {
                set_msg("Stopped during the backup. Nothing was written.");
            }
            goto done_no_reset;
        }
    }

    prog_init(&s_prog, w.raw_total, now_ms());
    s_wire = 0;
    res = FL_RES_NONE;
    for (int i = 0; i < j->plan.nfiles; i++) {
        const char *label = base_name(j->plan.files[i].path);
        esp_loader_error_t e = write_region(&s, &w, &j->plan.files[i], label, &res);
        if (res == FL_RES_STOPPED) {
            set_msg("Stopped. The target holds a partly written image: write it again before use.");
            goto done_no_reset;
        }
        if (e != ESP_LOADER_SUCCESS) {
            res = FL_RES_ERROR;
            goto done_no_reset;
        }
    }
    res = FL_RES_OK;
    set_msg("Written%s. The target was restarted.", opt_verify() ? " and checked" : "");
    sess_restart_target(&s);
    monitor_after(&s);
    goto cleanup;
done_no_reset:
    if (res == FL_RES_NONE) {
        res = FL_RES_ERROR;
    }
cleanup:
    free(w.chunk);
    free(w.zwork);
    free(w.zout);
    sess_close(&s);
    lock();
    s_st.result = res;
    unlock();
}

/* ---------------------------------------------------------------- the task */

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        job_t j = s_job;
        atomic_store(&s_stop, false);
        switch (j.op) {
        case FL_OP_DETECT: job_detect(&j); break;
        case FL_OP_WRITE: job_write(&j); break;
        case FL_OP_ERASE: job_erase(&j); break;
        case FL_OP_READ: job_read(&j); break;
        default: break;
        }
        lock();
        if (s_st.result == FL_RES_NONE) {
            s_st.result = FL_RES_ERROR;         /* a job that ended without saying how: it failed (the text is in msg) */
        }
        s_st.busy = false;
        s_st.phase[0] = 0;
        if (s_st.result == FL_RES_OK && s_st.op == FL_OP_MONITOR) {
            s_st.op = FL_OP_WRITE;
        }
        s_st.serial++;
        unlock();
        ESP_LOGI(TAG, "job %d finished: result %d: %s", (int)j.op, (int)s_st.result, s_st.msg);
    }
}

esp_err_t fl_init(void)
{
    s_mux = xSemaphoreCreateMutex();
    if (!s_mux || xTaskCreate(worker, "flasher", 10240, NULL, 5, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static const char *begin(fl_op_t op, const job_t *j)
{
    if (!s_task) {
        return "not started";
    }
    lock();
    if (s_st.busy) {
        unlock();
        return "busy: another job is running";
    }
    s_job = *j;
    s_job.op = op;
    snprintf(s_job.port, sizeof(s_job.port), "%s", s_port_id);
    memset(s_st.phase, 0, sizeof(s_st.phase));
    s_st.msg[0] = 0;
    s_st.busy = true;
    s_st.op = op;
    s_st.result = FL_RES_NONE;
    s_st.pct = 0;
    s_st.done = s_st.total = 0;
    s_st.rate = 0;
    s_st.eta_s = -1;
    s_st.serial++;
    unlock();
    xTaskNotifyGive(s_task);
    return NULL;
}

const char *fl_start_detect(void)
{
    job_t j = {0};
    return begin(FL_OP_DETECT, &j);
}

const char *fl_start_write(const fl_write_req_t *req, char *err, size_t errcap)
{
    static job_t j;                 /* large: not on the caller's stack */
    memset(&j, 0, sizeof(j));
    if (!img_plan(req->image, req->have_off, req->off, &j.plan, err, errcap)) {
        return err;
    }
    snprintf(j.image, sizeof(j.image), "%s", req->image);
    j.backup = req->backup;
    const char *r = begin(FL_OP_WRITE, &j);
    if (r) {
        snprintf(err, errcap, "%s", r);
    }
    return r ? err : NULL;
}

const char *fl_start_erase(void)
{
    job_t j = {0};
    return begin(FL_OP_ERASE, &j);
}

const char *fl_start_read(uint32_t off, uint32_t len, const char *file)
{
    static job_t j;
    memset(&j, 0, sizeof(j));
    if (!board_sd_mounted()) {
        return "No SD card";
    }
    if (!strncmp(file, "/sdcard/", 8)) {
        snprintf(j.r_file, sizeof(j.r_file), "%s", file);
    } else if (file[0] != '/' && file[0] && !strstr(file, "..")) {
        snprintf(j.r_file, sizeof(j.r_file), "%s/%s", img_backup_dir(), file);
    } else {
        return "the file must be a name, or a path under /sdcard/";
    }
    j.r_off = off;
    j.r_len = len;
    return begin(FL_OP_READ, &j);
}

void fl_stop(void)
{
    atomic_store(&s_stop, true);
}

bool fl_wait(uint32_t timeout_ms)
{
    int64_t end = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    for (;;) {
        fl_status_t st;
        fl_status(&st);
        if (!st.busy) {
            return true;
        }
        if (esp_timer_get_time() >= end) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
