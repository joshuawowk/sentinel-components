/*
 * The .gbl file: tags of {id, length, data}, little endian, ending in a tag with a CRC32 of
 * everything before the CRC (UG489 chapter 2). The file is untrusted. The parser takes it in pieces
 * of any size and keeps no more than the metadata tag in memory.
 */
#pragma once
#include "gecko_io.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GECKO_GBL_MAX_FILE (8u * 1024 * 1024)   /* larger than any EFR32's flash */
#define GECKO_GBL_MAX_META 1024

typedef enum {
    GECKO_GBL_OK = 0,
    GECKO_GBL_NOT_GBL,          /* does not start with the header tag */
    GECKO_GBL_TRUNCATED,        /* ends before the end tag does */
    GECKO_GBL_BAD_LENGTH,       /* a tag's length cannot be right */
    GECKO_GBL_BAD_CRC,
    GECKO_GBL_TRAILING_DATA,    /* more than padding after the end tag */
    GECKO_GBL_TOO_BIG,
    GECKO_GBL_READ_ERROR,
} gecko_gbl_err_t;

/* Why version 1 does not write an otherwise good file. */
typedef enum {
    GECKO_REFUSE_NONE = 0,
    GECKO_REFUSE_BOOTLOADER,
    GECKO_REFUSE_SECURE_ENGINE,
    GECKO_REFUSE_ENCRYPTED,     /* what is inside cannot be checked */
    GECKO_REFUSE_DELTA,         /* a patch of one particular installed image */
    GECKO_REFUSE_NO_APPLICATION,
    GECKO_REFUSE_UNKNOWN_TAG,
    GECKO_REFUSE_ADDRESS,       /* data below an application's start, or outside the known flash */
} gecko_refuse_t;

typedef enum { GECKO_META_ABSENT = 0, GECKO_META_OK, GECKO_META_BAD } gecko_meta_t;

typedef struct {
    uint32_t size;              /* bytes read, padding included */
    uint32_t crc32;             /* the end tag's */
    uint32_t gbl_version;       /* 0x03000000 in the files seen */
    bool has_application, has_bootloader, has_secure_engine, encrypted, delta, is_signed;
    uint32_t unknown_tags, first_unknown_tag;
    bool outside_application;
    bool has_address;
    uint32_t flash_address;     /* lowest address the application's data goes to */
    bool has_app_info;
    uint32_t app_type;          /* UG489 bits: 1 Zigbee, 2 Thread, ... */
    uint32_t app_version;
    uint32_t bootloader_version;
    /* Publisher's JSON metadata, printable ASCII; empty or 0 when not given. */
    gecko_meta_t meta;
    char fw_type[32];           /* "zigbee_ncp", "openthread_rcp", ... */
    char fw_version[64];        /* the first "..._version" that is not the SDK's or the metadata's */
    char sdk_version[24];
    uint32_t baudrate;          /* the application's, not the bootloader's */
} gecko_gbl_info_t;

typedef struct {
    gecko_gbl_info_t info;
    /* private */
    gecko_gbl_err_t err;
    uint8_t phase, hdr[8], hdr_len;
    uint32_t crc, tag, len, got;
    uint8_t cap[GECKO_GBL_MAX_META];
} gecko_gbl_t;

/* CRC-32 as zlib's: start with 0, feed the result back in. */
uint32_t gecko_crc32(uint32_t crc, const uint8_t *data, size_t len);

void gecko_gbl_init(gecko_gbl_t *g);
/* The next piece of the stream. An error stays: later calls return it too. */
gecko_gbl_err_t gecko_gbl_feed(gecko_gbl_t *g, const uint8_t *data, size_t len);
/* At the end of the stream: GECKO_GBL_OK only for a whole file with a good CRC. g->info is then valid. */
gecko_gbl_err_t gecko_gbl_finish(gecko_gbl_t *g);
/* The same for a whole file through its callback; file_crc (optional) gets the CRC32 of all its bytes. */
gecko_gbl_err_t gecko_gbl_check_file(gecko_gbl_t *g, const gecko_file_t *file, uint32_t *file_crc);

gecko_refuse_t gecko_gbl_refusal(const gecko_gbl_info_t *info);
const char *gecko_gbl_err_text(gecko_gbl_err_t err);
const char *gecko_refuse_text(gecko_refuse_t why);

#ifdef __cplusplus
}
#endif
