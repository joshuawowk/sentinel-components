/* The whole update (include/gecko_job.h). */
#include <stdlib.h>
#include <string.h>
#include "gecko_job.h"

#define BOOT_BAUD 115200

/* The port, with everything received also going to the menu reader, so no text is lost to whoever reads. */
typedef struct {
    const gecko_io_t *io;
    gecko_menu_t menu;
    gecko_io_t tap;
} link_t;

static int tap_read(void *ctx, uint8_t *buf, size_t max, uint32_t timeout_ms)
{
    link_t *l = ctx;
    int n = l->io->read(l->io->ctx, buf, max, timeout_ms);
    if (n > 0) {
        gecko_menu_feed(&l->menu, buf, (size_t)n);
    }
    return n;
}
static int tap_write(void *ctx, const uint8_t *d, size_t n) { link_t *l = ctx; return l->io->write(l->io->ctx, d, n); }
static uint32_t tap_now(void *ctx) { link_t *l = ctx; return l->io->now_ms(l->io->ctx); }
static bool tap_cancelled(void *ctx) { link_t *l = ctx; return l->io->cancelled && l->io->cancelled(l->io->ctx); }

static void link_init(link_t *l, const gecko_io_t *io)
{
    l->io = io;
    gecko_menu_init(&l->menu);
    l->tap = (gecko_io_t){.read = tap_read, .write = tap_write, .now_ms = tap_now, .cancelled = tap_cancelled, .ctx = l};
}

typedef enum { UNTIL_MENU, UNTIL_RESULT, UNTIL_QUIET } until_t;

/* Reads for up to `ms`, or until what is waited for has arrived. -1 when the port is gone. */
static int listen(link_t *l, until_t until, uint32_t ms)
{
    uint32_t start = tap_now(l), last = start;
    uint8_t buf[64];
    for (;;) {
        uint32_t t = tap_now(l);
        const gecko_menu_t *m = &l->menu;
        if ((until == UNTIL_MENU && m->prompt) || (until == UNTIL_RESULT && (m->complete || (m->aborted && m->has_error)))
            || ((until == UNTIL_QUIET || (until == UNTIL_RESULT && m->aborted)) && t - last >= 300) || t - start >= ms) {
            return 0;
        }
        int n = tap_read(l, buf, sizeof buf, 50);
        if (n < 0) {
            return -1;
        }
        if (n) {
            last = tap_now(l);
        }
    }
}

/* Is the Gecko menu there? A key that is no choice makes it print again; "3" (ebl info) is the last
 * try. The prompt alone is not enough: other bootloaders (Ember's EM357) print "BL >" too. */
static gecko_result_t ask_menu(link_t *l)
{
    static const char keys[] = {'\r', '\n', GECKO_KEY_INFO};
    bool prompt = false;
    for (size_t i = 0; i < sizeof keys; i++) {
        if (tap_cancelled(l)) {
            return GECKO_CANCELLED;
        }
        l->menu.prompt = false;
        if (tap_write(l, (const uint8_t *)&keys[i], 1) || listen(l, UNTIL_MENU, 500)) {
            return GECKO_PORT_LOST;
        }
        prompt |= l->menu.prompt;
        if (l->menu.prompt && l->menu.banner) {
            return GECKO_OK;
        }
    }
    return prompt ? GECKO_OTHER_BOOTLOADER : GECKO_NO_BOOTLOADER;
}

/* (DTR off, RTS on) 0.1 s, (on, off) 0.5 s, both off. */
static gecko_result_t pulse(link_t *l)
{
    const gecko_io_t *io = l->io;
    if (io->set_lines(io->ctx, false, true)) {
        return GECKO_PORT_LOST;
    }
    io->sleep_ms(io->ctx, 100);
    if (io->set_lines(io->ctx, true, false)) {
        return GECKO_PORT_LOST;
    }
    io->sleep_ms(io->ctx, 500);
    return io->set_lines(io->ctx, false, false) ? GECKO_PORT_LOST : GECKO_OK;
}

static gecko_result_t find(link_t *l, bool (*confirm_reset)(void *), void (*state)(void *, gecko_state_t),
                           void *ctx, gecko_state_t *in)
{
    const gecko_io_t *io = l->io;
    *in = GECKO_ST_PROBE;
    if (state) {
        state(ctx, *in);
    }
    if (io->set_baud && io->set_baud(io->ctx, BOOT_BAUD)) {
        return GECKO_PORT_LOST;
    }
    if (listen(l, UNTIL_QUIET, 600)) {
        return GECKO_PORT_LOST;
    }
    gecko_menu_init(&l->menu);
    gecko_result_t r = ask_menu(l);
    if (r != GECKO_NO_BOOTLOADER || !confirm_reset || !io->set_lines) {
        return r;
    }
    *in = GECKO_ST_ENTER;
    if (state) {
        state(ctx, *in);
    }
    if (!confirm_reset(ctx)) {
        return GECKO_NOT_CONFIRMED;
    }
    if (tap_cancelled(l)) {
        return GECKO_CANCELLED;
    }
    for (int attempt = 0; attempt < 2 && r == GECKO_NO_BOOTLOADER; attempt++) {
        gecko_menu_init(&l->menu);
        if ((r = pulse(l)) != GECKO_OK || listen(l, UNTIL_MENU, 1500)) {
            return GECKO_PORT_LOST;
        }
        r = l->menu.prompt && l->menu.banner ? GECKO_OK : ask_menu(l);
    }
    return r;
}

/* From the menu: "2", then see whether the menu comes back. */
static gecko_result_t run_app(link_t *l)
{
    const uint8_t key = GECKO_KEY_RUN;
    if (listen(l, UNTIL_QUIET, 2000)) {
        return GECKO_RUN_NOT_SENT;
    }
    gecko_menu_init(&l->menu);
    if (tap_write(l, &key, 1)) {
        return GECKO_RUN_NOT_SENT;
    }
    /* A port that goes away now is a stick restarting. */
    listen(l, UNTIL_MENU, 2000);
    return l->menu.banner || l->menu.prompt ? GECKO_APP_NOT_STARTED : GECKO_OK;
}

gecko_result_t gecko_bootloader_find(const gecko_io_t *io, bool (*confirm_reset)(void *), void *ctx,
                                     char version[16])
{
    link_t l;
    gecko_state_t in;
    link_init(&l, io);
    gecko_result_t r = find(&l, confirm_reset, NULL, ctx, &in);
    memcpy(version, l.menu.version, sizeof l.menu.version);
    return r;
}

gecko_result_t gecko_bootloader_run(const gecko_io_t *io)
{
    link_t l;
    link_init(&l, io);
    return run_app(&l);
}

/* ---- the facts ---- */

/* The first dotted number in a version string, as up to four parts. */
static bool version_parts(const char *s, uint32_t v[4])
{
    memset(v, 0, 4 * sizeof v[0]);
    while (s && *s && (*s < '0' || *s > '9')) {
        s++;
    }
    if (!s || !*s) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        while (*s >= '0' && *s <= '9') {
            v[i] = v[i] < 100000000 ? v[i] * 10 + (uint32_t)(*s - '0') : v[i];
            s++;
        }
        if (*s != '.' || s[1] < '0' || s[1] > '9') {
            break;
        }
        s++;
    }
    return true;
}

uint32_t gecko_compare(const gecko_gbl_info_t *file, const gecko_installed_t *now)
{
    uint32_t f = 0, a[4], b[4];
    bool same_type = false;
    if (file->meta != GECKO_META_OK) {
        f |= GECKO_FACT_NO_METADATA;
    }
    if (!file->fw_type[0] || !now->fw_type || !now->fw_type[0]) {
        f |= GECKO_FACT_TYPE_UNKNOWN;
    } else if (strcmp(file->fw_type, now->fw_type)) {
        f |= GECKO_FACT_TYPE_CHANGE;
    } else {
        same_type = true;
    }
    if (same_type && version_parts(file->fw_version, a) && version_parts(now->fw_version, b)) {
        int i = 0;
        while (i < 4 && a[i] == b[i]) {
            i++;
        }
        f |= i == 4 ? GECKO_FACT_SAME_VERSION : a[i] < b[i] ? GECKO_FACT_DOWNGRADE : 0;
    } else {
        f |= GECKO_FACT_VERSION_UNKNOWN;
    }
    if (!file->has_address || !now->has_address) {
        f |= GECKO_FACT_ADDRESS_UNKNOWN;
    } else if ((file->flash_address ^ now->flash_address) & 0xFF000000u) {
        f |= GECKO_FACT_CHIP_FAMILY;
    } else if (file->flash_address != now->flash_address) {
        f |= GECKO_FACT_ADDRESS_CHANGE;
    }
    return f;
}

/* ---- the job ---- */

typedef struct {
    link_t link;
    gecko_gbl_t gbl;
    const gecko_file_t *file;
    uint32_t want_crc, crc, crc_at;
} job_t;

/* The file as uploaded must be the file that was checked: the last piece is withheld if it is not. */
static int checked_read(void *ctx, uint32_t off, uint8_t *buf, size_t len)
{
    job_t *j = ctx;
    int n = j->file->read_at(j->file->ctx, off, buf, len);
    if (n <= 0 || (size_t)n > len) {
        return -1;
    }
    if (off != j->crc_at) {
        return -1;
    }
    j->crc = gecko_crc32(j->crc, buf, (size_t)n);
    j->crc_at += (uint32_t)n;
    return j->crc_at == j->file->size && j->crc != j->want_crc ? -1 : n;
}

static void enter(const gecko_job_cfg_t *cfg, gecko_report_t *r, gecko_state_t st)
{
    r->stopped_in = st;
    if (cfg->state) {
        cfg->state(cfg->ctx, st);
    }
}

static gecko_result_t upload(const gecko_job_cfg_t *cfg, job_t *j, gecko_report_t *r)
{
    link_t *l = &j->link;
    const uint8_t key = GECKO_KEY_UPLOAD;
    gecko_file_t src = {checked_read, j, j->file->size};
    gecko_xm_stats_t stats;

    enter(cfg, r, GECKO_ST_START);
    if (listen(l, UNTIL_QUIET, 2000)) {
        return GECKO_PORT_LOST;
    }
    gecko_menu_init(&l->menu);
    if (tap_write(l, &key, 1)) {
        return GECKO_PORT_LOST;
    }
    enter(cfg, r, GECKO_ST_UPLOAD);
    r->xm_err = gecko_xmodem_send(&l->tap, &src, &cfg->xm, &stats);
    r->acked_bytes = stats.acked_bytes;
    r->retries = stats.retries;
    r->stick_changed = stats.data_sent;

    gecko_state_t sent_in = r->stopped_in;
    enter(cfg, r, GECKO_ST_RESULT);
    if (r->xm_err != GECKO_XM_IO) {
        listen(l, UNTIL_RESULT, r->xm_err == GECKO_XM_OK ? 5000 : 2000);
    }
    gecko_menu_finish(&l->menu);
    gecko_result_t res;
    if (l->menu.complete) {
        r->stick_changed = true;
        res = GECKO_OK;             /* even if the ACK of the EOT was lost */
    } else {
        /* The transfer's own end first: after our CAN the bootloader says "aborted" too. */
        switch (r->xm_err) {
        case GECKO_XM_OK:            res = l->menu.aborted ? GECKO_UPLOAD_REJECTED : GECKO_NO_RESULT; break;
        case GECKO_XM_REMOTE_CANCEL: res = GECKO_UPLOAD_REJECTED; break;
        case GECKO_XM_NO_START:      res = GECKO_UPLOAD_NOT_STARTED; break;
        case GECKO_XM_CANCELLED:     res = r->stick_changed ? GECKO_UPLOAD_CANCELLED : GECKO_CANCELLED; break;
        case GECKO_XM_IO:            res = r->stick_changed ? GECKO_UPLOAD_LOST : GECKO_PORT_LOST; break;
        case GECKO_XM_SOURCE:        res = GECKO_UPLOAD_FILE_ERROR; break;
        default:                     res = GECKO_UPLOAD_TIMEOUT; break;
        }
        if (r->xm_err != GECKO_XM_OK) {
            r->stopped_in = sent_in;
        }
    }
    if (res == GECKO_UPLOAD_REJECTED) {
        r->has_boot_error = l->menu.has_error;
        r->boot_error = l->menu.error;
        memcpy(r->boot_text, l->menu.error_text, sizeof r->boot_text);
    }
    return res;
}

/* Nothing was written and the stick waits in its bootloader. */
static void offer_run(const gecko_job_cfg_t *cfg, job_t *j, gecko_report_t *r)
{
    if (cfg->offer_run && cfg->offer_run(cfg->ctx) && run_app(&j->link) == GECKO_OK) {
        r->note = "The stick was told to start its application again.";
    } else {
        r->note = "The stick is still in its bootloader. Choose Run, or unplug it and plug it in.";
    }
}

static gecko_result_t job(const gecko_job_cfg_t *cfg, job_t *j, gecko_report_t *r)
{
    gecko_state_t in;
    enter(cfg, r, GECKO_ST_CHECK_FILE);
    r->file_err = gecko_gbl_check_file(&j->gbl, &cfg->file, &j->want_crc);
    r->facts.file = j->gbl.info;
    if (r->file_err) {
        return r->file_err == GECKO_GBL_READ_ERROR ? GECKO_FILE_READ : GECKO_FILE_BAD;
    }
    if ((r->refuse = gecko_gbl_refusal(&j->gbl.info)) != GECKO_REFUSE_NONE) {
        return GECKO_FILE_REFUSED;
    }
    gecko_result_t res = find(&j->link, cfg->confirm_reset, cfg->state, cfg->ctx, &in);
    r->stopped_in = in;
    if (res != GECKO_OK) {
        return res;
    }
    enter(cfg, r, GECKO_ST_CONFIRM);
    memcpy(r->facts.bootloader_version, j->link.menu.version, sizeof r->facts.bootloader_version);
    r->facts.flags = gecko_compare(&r->facts.file, &cfg->installed);
    if (!cfg->confirm || !cfg->confirm(cfg->ctx, &r->facts)) {
        res = GECKO_NOT_CONFIRMED;
    } else {
        res = tap_cancelled(&j->link) ? GECKO_CANCELLED : upload(cfg, j, r);
    }
    if (res == GECKO_NOT_CONFIRMED || res == GECKO_CANCELLED) {
        offer_run(cfg, j, r);
    }
    if (res != GECKO_OK) {
        return res;
    }
    enter(cfg, r, GECKO_ST_RUN_APP);
    if ((res = run_app(&j->link)) != GECKO_OK) {
        return res;
    }
    enter(cfg, r, GECKO_ST_DONE);
    return GECKO_OK;
}

gecko_result_t gecko_job_run(const gecko_job_cfg_t *cfg, gecko_report_t *r)
{
    memset(r, 0, sizeof *r);
    r->note = "";
    job_t *j = calloc(1, sizeof *j);    /* about 1.5 KB: not on the caller's stack */
    if (!j) {
        return r->code = GECKO_NO_MEMORY;
    }
    link_init(&j->link, &cfg->io);
    j->file = &cfg->file;
    r->code = job(cfg, j, r);
    free(j);
    return r->code;
}

const char *gecko_result_text(gecko_result_t code)
{
    static const char *const t[] = {
        [GECKO_OK] = "The image was written and the stick was told to start it.",
        [GECKO_FILE_READ] = "The file could not be read. Nothing was written.",
        [GECKO_FILE_BAD] = "The file is not a good .gbl image. Nothing was written.",
        [GECKO_FILE_REFUSED] = "This kind of image is not written. Nothing was changed.",
        [GECKO_NO_BOOTLOADER] = "The stick's bootloader did not answer. If the stick has a button, hold it while "
                                "you plug the stick in, then try again. Nothing was written.",
        [GECKO_PORT_LOST] = "The stick was disconnected. Nothing was written.",
        [GECKO_NOT_CONFIRMED] = "Stopped before writing. Nothing was written.",
        [GECKO_CANCELLED] = "Cancelled before writing. Nothing was written.",
        [GECKO_UPLOAD_NOT_STARTED] = "The bootloader did not start the upload. Nothing was written.",
        [GECKO_UPLOAD_CANCELLED] = "Cancelled during the upload. The old image may be partly overwritten: the stick "
                                   "may not work until an image is written completely.",
        [GECKO_UPLOAD_REJECTED] = "The bootloader refused the image. The old image may be partly overwritten. Check "
                                  "that the file is made for this stick, then write the right one.",
        [GECKO_UPLOAD_TIMEOUT] = "The upload did not get through: the stick stopped answering or the line had errors. "
                                 "The old image may be partly overwritten. Unplug the stick, plug it in and write "
                                 "the image again.",
        [GECKO_UPLOAD_LOST] = "The stick was disconnected during the upload. The old image may be partly "
                              "overwritten. Plug it in and write the image again.",
        [GECKO_UPLOAD_FILE_ERROR] = "The file could not be read the same way a second time, so the upload was stopped. "
                                    "The old image may be partly overwritten. Check the SD card and write the "
                                    "image again.",
        [GECKO_NO_RESULT] = "Everything was sent, but the bootloader did not say whether it accepted it. Unplug the "
                            "stick, plug it in and check.",
        [GECKO_APP_NOT_STARTED] = "The image was written, but the stick stayed in its bootloader. The image is "
                                  "probably not made for this stick.",
        [GECKO_RUN_NOT_SENT] = "The image was written, but the stick could not be told to start it. Unplug it and "
                               "plug it in.",
        [GECKO_NO_MEMORY] = "There is not enough memory to start. Nothing was written.",
        [GECKO_OTHER_BOOTLOADER] = "This is not a stick this app supports: another bootloader's menu answered. "
                                   "Nothing was written.",
    };
    return (unsigned)code < sizeof t / sizeof t[0] ? t[code] : "Unknown result.";
}
