/*
 * The checks between a card that somebody agreed to erase and the first write to it: the order of steps, without the hardware. sd.c gives
 * it the card, tests/host/test_sd_format.c one that is swapped, pulled out or can't be read at every step.
 */
#pragma once
#include <stdint.h>
#include "board_sd_found.h"
#include "sd_fat32.h"

#define SD_SPEED_LOWEST (-1)

typedef struct {
    /* Start the card from nothing: 0, SD_OPEN_SILENT when none answers, or another error. Fills in all of `f` but kind and sum.
     * `sectors`: 0 for what is no SD memory card with sectors of 512 bytes. `speed`: 0 to speeds - 1, slower each, or the lowest there is. */
    int (*open)(void *ctx, int speed, board_sd_found_t *f, uint32_t *sectors);
    void (*close)(void *ctx);
    sd_disk_t disk;             /* of the card that is open; its ctx is for all of these */
    int speeds;
} sd_card_t;
#define SD_OPEN_SILENT (-2)

/* Opened and read twice at the lowest speed. Two different answers, or any error, make it BOARD_SD_UNREADABLE. `buf`: one sector. */
void sd_look(const sd_card_t *c, uint8_t *buf, board_sd_found_t *out);

/* The errors of board_sd_format() (board.h), by number: this builds without ESP-IDF. */
typedef enum {
    SD_FORMATTED = 0,
    SD_FORMAT_CUT = -1,              /* a write failed: the card is unfinished, or as it was if that was the first one */
    SD_FORMAT_CHANGED = 0x105,        /* nothing written: not the card that `want` describes, or none */
    SD_FORMAT_UNREAD = 0x108,         /* nothing written: it can't be read, or doesn't start */
} sd_format_t;

/* `want`: from sd_look(), or of a mounted card (BOARD_SD_FAT, its sum is not compared). `buf`: SD_FAT32_BUF sectors. */
sd_format_t sd_format(const sd_card_t *c, const board_sd_found_t *want, const sd_fat32_t *plan, uint32_t id, uint8_t *buf);
