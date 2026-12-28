/*
 * The Gecko Bootloader's text menu: "Gecko Bootloader vX.YY.ZZ", "1. upload gbl", "2. run",
 * "3. ebl info", "BL >", and after an upload "Serial upload complete" or "Serial upload aborted"
 * with an error code. Feed it whatever arrives, in any pieces, noise included.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GECKO_KEY_UPLOAD '1'
#define GECKO_KEY_RUN    '2'
#define GECKO_KEY_INFO   '3'

typedef struct {
    bool banner, prompt, complete, aborted;
    char version[16];           /* "" until the banner's version has ended */
    bool has_error;
    uint32_t error;             /* the first 0x... after "aborted" */
    char error_text[96];        /* what followed "aborted", on one line */
    /* private */
    char tail[24], ver[16];
    uint8_t ver_len, err_len;
    bool in_version, in_error;
} gecko_menu_t;

void gecko_menu_init(gecko_menu_t *m);
void gecko_menu_feed(gecko_menu_t *m, const uint8_t *data, size_t len);
/* The line has gone quiet: close an error text that no prompt ended. */
void gecko_menu_finish(gecko_menu_t *m);

#ifdef __cplusplus
}
#endif
