/*
 * What is on an SD card that holds no FAT file system, and formatting a card as FAT32. Plain C over two functions that read
 * and write sectors of 512 bytes: sd.c gives it the card, tests/host/test_sd_fat32.c a file.
 *
 * Why not FatFs's f_mkfs(), which ESP-IDF's format functions call: it starts the partition at sector 63, and it writes the
 * boot sector before the allocation tables. Cut off in between, the card mounts as FAT32 with the old data as its tables.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SD_FAT32_BUF   64      /* sectors of the buffer: 32 KB */
#define SD_FAT32_ALIGN 8192u   /* sectors, 4 MB: the erase blocks of SD cards. The partition and its first cluster start on one */

typedef struct {
    int (*read)(void *ctx, uint32_t sector, void *buf, uint32_t n);         /* 0: every one of them was read */
    int (*write)(void *ctx, uint32_t sector, const void *buf, uint32_t n);
    void (*progress)(void *ctx, uint32_t done, uint32_t total);             /* may be NULL */
    void *ctx;
} sd_disk_t;

typedef enum {
    SD_FS_UNREAD,           /* a read failed: nothing is known about it */
    SD_FS_OTHER,            /* read, and not one of those below */
    SD_FS_FAT,
    SD_FS_EXFAT,            /* every partition, or the whole card */
    SD_FS_BLANK,            /* nothing but 0x00 or 0xFF where a partition table or a file system starts */
    SD_FS_UNFINISHED,       /* sd_fat32_format() was cut off */
} sd_fs_t;

/* Reads the places where a file system would show itself. `buf`: one sector. `sum`: of everything it read, to compare two looks. */
sd_fs_t sd_fs_look(const sd_disk_t *d, uint32_t sectors, uint8_t *buf, uint32_t *sum);

typedef struct {
    uint32_t sectors;       /* of the card */
    uint32_t reserved;      /* from the partition's start, at SD_FAT32_ALIGN, to the first table */
    uint32_t fat;           /* one of the two tables */
    uint32_t clusters;
    uint32_t cluster;       /* sectors */
} sd_fat32_t;

/* Clusters of 32 KB, as the SD Association has them from 1 GB on; smaller only where FAT32 would have too few. False: a card too small. */
bool sd_fat32_plan(uint32_t sectors, sd_fat32_t *p);

/*
 * Everything on the card is lost from the first write on. `buf`: SD_FAT32_BUF sectors, aligned to 4 bytes. The first write marks the card as unfinished, and
 * the partition table comes last, once the rest was read back: cut off anywhere between, sd_fs_look() says SD_FS_UNFINISHED and a second
 * try works. 0, or the error of the read or write that failed (-1: what was read back is not what was written).
 */
int sd_fat32_format(const sd_disk_t *d, const sd_fat32_t *p, uint32_t id, uint8_t *buf);
