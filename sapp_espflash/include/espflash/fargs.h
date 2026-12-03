/*
 * Reads the flasher_args.json that `idf.py build` writes next to its binaries: which file goes at
 * which flash offset, the flash settings the build used, and the chip it was built for. A small
 * JSON reader of its own (only what this file needs, with fixed limits), no ESP-IDF dependency.
 *
 *   { "flash_settings": {"flash_mode": "dio", "flash_freq": "80m", "flash_size": "2MB"},
 *     "flash_files": {"0x1000": "bootloader/bootloader.bin", "0x10000": "app.bin"},
 *     "extra_esptool_args": {"chip": "esp32", ...}, ... }
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FARGS_MAX_FILES 16
#define FARGS_PATH_MAX 96
#define FARGS_MAX_JSON (32 * 1024)

typedef struct {
    uint32_t offset;
    char path[FARGS_PATH_MAX];          /* relative to the folder, always with "/" */
} fargs_file_t;

typedef struct {
    char chip[16];                      /* "esp32s3", or "" when the file does not say */
    char mode[8], freq[8], size[8];     /* flash_settings: "dio", "80m", "2MB"; "" when missing */
    int nfiles;
    fargs_file_t files[FARGS_MAX_FILES]; /* sorted by offset */
} fargs_t;

typedef enum {
    FARGS_OK = 0,
    FARGS_SYNTAX,                       /* not JSON, or deeper or longer than the reader accepts */
    FARGS_NO_FILES,                     /* no "flash_files" object, or it is empty */
    FARGS_BAD_OFFSET,                   /* a key of flash_files is not an offset */
    FARGS_DUP_OFFSET,                   /* two files at one offset */
    FARGS_BAD_PATH,                     /* a path that is empty, too long, absolute or leaves the folder */
    FARGS_TOO_MANY                      /* more than FARGS_MAX_FILES files */
} fargs_err_t;

fargs_err_t fargs_parse(const char *json, size_t len, fargs_t *out);
const char *fargs_err_text(fargs_err_t e);
/* A path from the file is acceptable: relative, no "..", no drive letter, fits. */
int fargs_path_ok(const char *path);

#ifdef __cplusplus
}
#endif
