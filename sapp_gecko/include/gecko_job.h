/*
 * A whole update: check the file, find the bootloader at 115200 (entering it by DTR/RTS if the app
 * agrees),
 * let the app confirm, upload, read the result, start the application. Blocking: run it on its own
 * task. The component reports facts and leaves the decision to the app's confirm callback.
 */
#pragma once
#include "gecko_gbl.h"
#include "gecko_io.h"
#include "gecko_menu.h"
#include "gecko_xmodem.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GECKO_ST_CHECK_FILE = 0,
    GECKO_ST_PROBE,
    GECKO_ST_ENTER,
    GECKO_ST_CONFIRM,
    GECKO_ST_START,
    GECKO_ST_UPLOAD,
    GECKO_ST_RESULT,
    GECKO_ST_RUN_APP,
    GECKO_ST_DONE,
} gecko_state_t;

typedef enum {
    GECKO_OK = 0,
    /* nothing was written */
    GECKO_FILE_READ,
    GECKO_FILE_BAD,             /* report.file_err */
    GECKO_FILE_REFUSED,         /* report.refuse */
    GECKO_NO_BOOTLOADER,
    GECKO_PORT_LOST,
    GECKO_NOT_CONFIRMED,
    GECKO_CANCELLED,
    GECKO_UPLOAD_NOT_STARTED,
    /* the upload had begun: see report.stick_changed */
    GECKO_UPLOAD_CANCELLED,
    GECKO_UPLOAD_REJECTED,      /* report.boot_error */
    GECKO_UPLOAD_TIMEOUT,
    GECKO_UPLOAD_LOST,
    GECKO_UPLOAD_FILE_ERROR,    /* the file read differently than when it was checked */
    GECKO_NO_RESULT,            /* all sent, the bootloader said nothing */
    /* the image was accepted */
    GECKO_APP_NOT_STARTED,      /* the bootloader's menu came back */
    GECKO_RUN_NOT_SENT,
    GECKO_NO_MEMORY,            /* nothing was written */
    GECKO_OTHER_BOOTLOADER,     /* a menu without the Gecko banner; nothing was written */
} gecko_result_t;

/* What the app knows about what is on the stick now; NULL or false for what it does not know. */
typedef struct {
    const char *fw_type;
    const char *fw_version;
    bool has_address;
    uint32_t flash_address;
} gecko_installed_t;

#define GECKO_FACT_NO_METADATA     (1u << 0)    /* absent or damaged */
#define GECKO_FACT_TYPE_CHANGE     (1u << 1)
#define GECKO_FACT_TYPE_UNKNOWN    (1u << 2)    /* one side's type is not known */
#define GECKO_FACT_DOWNGRADE       (1u << 3)
#define GECKO_FACT_SAME_VERSION    (1u << 4)
#define GECKO_FACT_VERSION_UNKNOWN (1u << 5)    /* cannot be compared (also after a type change) */
#define GECKO_FACT_CHIP_FAMILY     (1u << 6)    /* flash address in another region: likely the wrong chip */
#define GECKO_FACT_ADDRESS_CHANGE  (1u << 7)    /* same region, another start address */
#define GECKO_FACT_ADDRESS_UNKNOWN (1u << 8)

typedef struct {
    gecko_gbl_info_t file;
    char bootloader_version[16];    /* "" if the banner was not seen */
    uint32_t flags;                 /* GECKO_FACT_* */
} gecko_facts_t;

uint32_t gecko_compare(const gecko_gbl_info_t *file, const gecko_installed_t *installed);

typedef struct {
    gecko_io_t io;
    gecko_file_t file;
    gecko_installed_t installed;
    /* Asked when no menu answers, before DTR/RTS are pulsed: on many boards that is a reset (ESP32
     * ones too). NULL or false: never pulse (the user uses the stick's button). */
    bool (*confirm_reset)(void *ctx);
    /* Optional. Asked when the job stops before writing with the stick in its bootloader (declined or
     * cancelled): true sends "run", so that the stick does not stay there. */
    bool (*offer_run)(void *ctx);
    gecko_xm_opts_t xm;             /* all 0 for the defaults; its progress is called */
    /* Required: nothing is written unless it returns true. It may block for the user. */
    bool (*confirm)(void *ctx, const gecko_facts_t *facts);
    void (*state)(void *ctx, gecko_state_t st);     /* optional */
    void *ctx;                                      /* for the callbacks above and state */
} gecko_job_cfg_t;

typedef struct {
    gecko_result_t code;
    gecko_state_t stopped_in;
    gecko_facts_t facts;
    gecko_gbl_err_t file_err;
    gecko_refuse_t refuse;
    gecko_xm_err_t xm_err;
    bool stick_changed;             /* a block was sent: the old image may be partly or wholly overwritten */
    const char *note;               /* "" or what became of the stick: show it after the result's sentence */
    bool has_boot_error;
    uint32_t boot_error;
    char boot_text[96];
    uint32_t acked_bytes, retries;
} gecko_report_t;

/* Returns report->code. */
gecko_result_t gecko_job_run(const gecko_job_cfg_t *cfg, gecko_report_t *report);

/* Just the first two steps, to show the version before a file is chosen. confirm_reset as in the job.
 * GECKO_OK, GECKO_NO_BOOTLOADER, GECKO_OTHER_BOOTLOADER, GECKO_NOT_CONFIRMED, GECKO_PORT_LOST or
 * GECKO_CANCELLED. */
gecko_result_t gecko_bootloader_find(const gecko_io_t *io, bool (*confirm_reset)(void *ctx), void *ctx,
                                     char version[16]);
/* "2. run" from the menu. GECKO_OK, GECKO_APP_NOT_STARTED or GECKO_RUN_NOT_SENT. */
gecko_result_t gecko_bootloader_run(const gecko_io_t *io);

const char *gecko_result_text(gecko_result_t code);     /* a plain sentence for the user */

#ifdef __cplusplus
}
#endif
