/*
 * The images on the SD card (/sdcard/flasher/): listing them and turning a name into the files and
 * flash offsets to write. The rules themselves are in imgrules.c and fargs.c (host-tested); this
 * file reads the card.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "fargs.h"
#include "imgrules.h"

#define IMG_DIR_DEFAULT "/sdcard/flasher"
#define IMG_DIR_MAX 48               /* with the terminating NUL */
#define IMG_MAX 24
#define IMG_NAME_MAX 64

typedef struct {
    char name[IMG_NAME_MAX];
    img_kind_t kind;
    char chip[16];              /* from flasher_args.json, "" if not said */
    char flash_size[8];         /* the same, "" if not said */
    int nfiles;
    uint64_t bytes;
    bool has_offset;            /* single .bin: an offset is known (merged: 0; sidecar file) */
    uint32_t offset;
} img_info_t;

typedef struct {
    uint32_t off;
    uint32_t len;               /* bytes in the file; the write pads to 4 */
    char path[160];
} plan_file_t;

typedef struct {
    char chip[16];
    char flash_size[8];
    int nfiles;
    plan_file_t files[FARGS_MAX_FILES];
} img_plan_t;

/* Images found, sorted by name; 0 with no card or no folder. */
int img_list(img_info_t *out, int max);
/* The files to write for image `name`. have_off/off: an offset for a single .bin. false with err filled in. */
bool img_plan(const char *name, bool have_off, uint32_t off, img_plan_t *out, char *err, size_t errcap);
/* The folder images are listed from (default /sdcard/flasher); backups go to its "backup" folder.
 * Set it before the first job. */
void img_set_dir(const char *dir);
const char *img_dir(void);
const char *img_backup_dir(void);
/* Make the image folder and its backup folder. */
void img_make_dirs(void);
