/* What board_sd_look() says about a card, for board_sd_format(): see board.h, which includes this. */
#pragma once
#include <stdint.h>

typedef enum {
    BOARD_SD_NONE,              /* no card answers, or a mounted one was taken out */
    BOARD_SD_UNREADABLE,        /* a read failed, two looks differ, or it has FAT and doesn't mount, or mounts without: never offer to format it */
    BOARD_SD_SPI,               /* mounted over SPI (board_sd_is_spi()): only after a power cycle */
    /* From here on it may be formatted. */
    BOARD_SD_FAT,               /* mounted */
    BOARD_SD_BLANK,
    BOARD_SD_EXFAT,
    BOARD_SD_UNFINISHED,        /* board_sd_format() was cut off */
    BOARD_SD_OTHER,             /* read without an error, and none of these: NTFS, Linux, GPT, a lost first sector. Warn that files may be on it */
} board_sd_kind_t;

typedef struct {
    uint32_t sectors;                   /* of 512 bytes; 0: not an SD memory card with such sectors */
    uint32_t serial, maker, made;       /* from the card's identification register (CID) */
    char name[8];                       /* the same: "SD32G" */
    uint32_t sum;                       /* of what was read: partition table and boot sectors, no files */
    board_sd_kind_t kind;
    uint32_t parts;                     /* partitions in its table; a GPT counts as one, and so do several in an extended one */
} board_sd_found_t;
