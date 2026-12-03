/*
 * The flash jobs: detect, write, erase, read. Each runs on the "flasher" task (never the UI task):
 * open the adapter, put the target into its bootloader, connect with esp-serial-flasher, do the
 * work, restart the target, close. Start functions return NULL when the job started, else a short
 * reason. Status and results are read with fl_status() / fl_info() from any task.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "images.h"

typedef enum { FL_OP_NONE = 0, FL_OP_DETECT, FL_OP_WRITE, FL_OP_ERASE, FL_OP_READ, FL_OP_MONITOR } fl_op_t;
typedef enum { FL_RES_NONE = 0, FL_RES_OK, FL_RES_ERROR, FL_RES_STOPPED } fl_res_t;

typedef struct {
    bool busy;
    fl_op_t op;                 /* the running job, or the last one */
    fl_res_t result;            /* of the last job (FL_RES_NONE while busy) */
    char phase[64];             /* "Writing app.bin" */
    char msg[200];              /* result text or the latest problem */
    int pct;                    /* 0..100 */
    uint64_t done, total;       /* raw bytes */
    uint32_t rate;              /* bytes per second on the wire */
    int32_t eta_s;              /* -1 unknown */
    uint32_t serial;            /* counts every change of op/result, for the screen to notice */
} fl_status_t;

typedef struct {
    bool valid;
    char port[12];
    uint16_t vid, pid;
    char bridge[48];            /* product string */
    char chip[16];              /* "ESP32-S3" */
    int chip_id;
    uint16_t rev;               /* major * 100 + minor */
    bool have_rev;
    uint8_t mac[6];
    bool have_mac;
    uint32_t flash_size;        /* 0 unknown */
    int sec_known;              /* security info answered */
    bool flash_enc, secure_dl, secure_boot;
} fl_info_t;

typedef struct {
    char image[IMG_NAME_MAX];
    bool have_off;
    uint32_t off;
    bool backup;                /* read the whole flash to the SD card first */
} fl_write_req_t;

esp_err_t fl_init(void);
void fl_set_port(const char *id);                   /* "usb0"; "" = the first adapter */
const char *fl_port(void);

const char *fl_start_detect(void);
const char *fl_start_write(const fl_write_req_t *req, char *err, size_t errcap);
const char *fl_start_erase(void);
/* len 0: to the end of the flash. file: a path under /sdcard/. */
const char *fl_start_read(uint32_t off, uint32_t len, const char *file);
void fl_stop(void);
bool fl_wait(uint32_t timeout_ms);                  /* true when no job is running any more */

void fl_status(fl_status_t *s);
bool fl_info(fl_info_t *i);
/* Text the target printed after the last restart, since *pos (start with 0); returns bytes copied. */
size_t fl_monitor_read(char *out, size_t cap, uint32_t *pos);

/* Options, read at the start of every job from the function the app sets (its settings);
 * without one: 460800 baud, verify on, automatic reset. Values are normalised (baud.h, resetseq.h). */
typedef struct {
    uint32_t baud;              /* after connecting at 115200 */
    bool verify;                /* MD5 check of every region written */
    int reset_mode;             /* RS_MODE_AUTO or RS_MODE_NONE */
} fl_opts_t;
void fl_set_opts_fn(void (*fn)(fl_opts_t *out));
void fl_get_opts(fl_opts_t *out);
