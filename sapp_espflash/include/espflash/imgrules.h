/*
 * The rules about images, offsets and chips, with no ESP-IDF dependency (tests/host/test_imgrules.c):
 * which entries of /sdcard/flasher/ are images and how each is flashed, flash offsets (text, sidecar
 * files, alignment), whether a set of regions fits the flash, which chip an image is for against the
 * chip that answered, and the backup file name.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- chips: the order is the loader library's target_chip_t (checked in flasher.c) ---- */

#define CHIP_COUNT 14
#define CHIP_UNKNOWN (-1)

const char *chip_key(int chip);             /* esptool's name: "esp32s3" */
const char *chip_name(int chip);            /* for people: "ESP32-S3" */
bool chip_flashable(int chip);              /* everything the library knows except the ESP8266 */
uint32_t chip_bootloader_offset(int chip);  /* where idf.py puts the second-stage bootloader */
/* Parse an esptool chip name (any case, "-" and "_" ignored: "ESP32-S3", "esp32s3"); CHIP_UNKNOWN if none. */
int chip_from_name(const char *name);

typedef enum {
    CHIPCHK_OK = 0,             /* the image is for this chip */
    CHIPCHK_NO_INFO,            /* the image does not say: flash on the person's word */
    CHIPCHK_MISMATCH,           /* built for another chip: refuse */
    CHIPCHK_UNKNOWN_NAME,       /* names a chip this app does not know: refuse */
    CHIPCHK_NOT_FLASHABLE       /* the connected chip cannot be flashed by this app */
} chipchk_t;

chipchk_t chip_check(const char *image_chip, int connected);
/* One or two plain sentences saying why a chip check refused (or why it passed with no information). */
void chip_explain(char *out, size_t cap, const char *image_chip, int connected, chipchk_t r);
static inline bool chipchk_refuses(chipchk_t r)
{
    return r == CHIPCHK_MISMATCH || r == CHIPCHK_UNKNOWN_NAME || r == CHIPCHK_NOT_FLASHABLE;
}

/* ---- offsets ---- */

#define FLASH_SECTOR 4096u

/* "0x1000", "4096", surrounding blanks and a trailing newline allowed. False for anything else (a sign, 2 GiB or more, junk). */
bool off_parse(const char *text, uint32_t *out);
/* Flash is written in whole sectors, so every offset is a multiple of 4096. */
bool off_valid(uint32_t off);
/* Size rounded up to a multiple of 4: the loader writes whole words, and esptool pads with 0xFF too. */
static inline uint32_t pad4(uint32_t n)
{
    return (n + 3u) & ~3u;
}
/* "2MB" -> 2097152; 0 if not a size esptool writes ("256KB", "512KB", "1MB" ... "128MB"). */
uint32_t flashsize_parse(const char *text);

/* ---- what is on the card ---- */

typedef enum {
    IMG_NONE = 0,           /* not an image: skip it */
    IMG_BUILD,              /* a folder with flasher_args.json (an idf.py build) */
    IMG_MERGED,             /* name-merged.bin or name-factory.bin: one image for 0x0 */
    IMG_BIN                 /* any other .bin: needs an offset */
} img_kind_t;

img_kind_t img_classify(const char *name, bool is_dir, bool dir_has_flasher_args);
/* The two sidecar names to look for next to "app.bin": "app.bin.offset", then "app.offset". */
void img_sidecar_names(const char *bin_name, char *first, char *second, size_t cap);
/* The offsets a single .bin can be flashed at, offered in the screen. */
extern const uint32_t IMG_OFFSET_CHOICES[4];

/* ---- regions ---- */

typedef struct {
    uint32_t off, len;
} region_t;

typedef enum {
    REG_OK = 0,
    REG_EMPTY,              /* nothing to write */
    REG_UNALIGNED,          /* an offset is not a multiple of 4096 */
    REG_OVERLAP,            /* two regions share flash */
    REG_BEYOND_FLASH,       /* a region ends after the flash does */
    REG_TOO_LONG            /* offset + length does not fit in 32 bits */
} regcheck_t;

/* Check the regions (any order). flash_size 0 skips the size test (not known yet). *bad is the
 * index of the first region at fault, or -1. */
regcheck_t regions_check(const region_t *r, int n, uint32_t flash_size, int *bad);
const char *regcheck_text(regcheck_t c);

/*
 * Whether a write may go ahead on what the target says about itself. A plain image on a chip
 * with flash encryption on, secure boot on, or in secure download mode leaves it unbootable
 * or is refused half way, so the write is refused first. sec_known false (an ESP32, whose ROM
 * cannot tell) checks nothing. A flash size of 0 (not detected) is refused unless the image
 * says what it was built for (built_for, from flasher_args.json), which then stands in for it.
 */
typedef enum {
    WCHK_OK,
    WCHK_FLASH_ENC,
    WCHK_SECURE_BOOT,
    WCHK_SECURE_DL,
    WCHK_SIZE_UNKNOWN,
} wcheck_t;

wcheck_t write_check(bool sec_known, bool flash_enc, bool secure_boot, bool secure_dl,
                     uint32_t flash_size, uint32_t built_for, uint32_t *use_size);
const char *wcheck_text(wcheck_t c);

/* ---- backups ---- */

/* "aabbccddeeff-20261203-101530.bin"; with year < 2020 (the clock was never set) the date part is "nodate". */
void backup_name(char *out, size_t cap, const uint8_t mac[6], int year, int mon, int day, int hour, int min, int sec);

#ifdef __cplusplus
}
#endif
