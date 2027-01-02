/* See sd_fat32.h. The layout: Microsoft's FAT specification (fatgen103) and the SD Association's File System Specification. */
#include "sd_fat32.h"
#include <string.h>

#define SEC 512

static const char MARK[] = "Sentinel: formatting this card was not finished.";

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static bool signed_55aa(const uint8_t *b) { return b[510] == 0x55 && b[511] == 0xAA; }

static bool uniform(const uint8_t *b)
{
    return (b[0] == 0x00 || b[0] == 0xFF) && !memcmp(b, b + 1, SEC - 1);
}

static sd_fs_t boot_sector(const uint8_t *b)
{
    if (!signed_55aa(b)) {
        return SD_FS_OTHER;
    }
    if (!memcmp(b, "\xEB\x76\x90" "EXFAT   ", 11)) {
        return SD_FS_EXFAT;
    }
    const bool jump = b[0] == 0xEB || b[0] == 0xE9 || b[0] == 0xE8;
    return jump && (!memcmp(b + 82, "FAT32   ", 8) || !memcmp(b + 54, "FAT1", 4)) ? SD_FS_FAT : SD_FS_OTHER;
}

static bool load(const sd_disk_t *d, uint32_t sector, uint8_t *buf, uint32_t *sum)
{
    if (d->read(d->ctx, sector, buf, 1)) {
        return false;
    }
    for (int i = 0; i < SEC; i++) {
        *sum = (*sum ^ buf[i]) * 16777619u;     /* FNV-1a */
    }
    return true;
}

sd_fs_t sd_fs_look(const sd_disk_t *d, uint32_t sectors, uint8_t *buf, uint32_t *sum)
{
    *sum = 2166136261u;
    if (!load(d, 0, buf, sum)) {
        return SD_FS_UNREAD;
    }
    if (!memcmp(buf, MARK, sizeof(MARK))) {
        return SD_FS_UNFINISHED;
    }
    if (uniform(buf)) {
        /* A lost first sector is no blank card: nothing either where GPT has its two headers and where partitions start. */
        const uint32_t at[] = {1, 2, 63, 2048, SD_FAT32_ALIGN, 4 * SD_FAT32_ALIGN, sectors - 1};
        bool blank = true;
        for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
            if (at[i] < sectors) {
                if (!load(d, at[i], buf, sum)) {
                    return SD_FS_UNREAD;
                }
                blank = blank && uniform(buf);
            }
        }
        return blank ? SD_FS_BLANK : SD_FS_OTHER;
    }
    sd_fs_t fs = boot_sector(buf);
    if (fs != SD_FS_OTHER || !signed_55aa(buf)) {
        return fs;
    }
    uint32_t start[4];
    for (int i = 0; i < 4; i++) {
        start[i] = get32(buf + 446 + 16 * i + 8);
    }
    bool fat = false, exfat = false, other = false;
    for (int i = 0; i < 4; i++) {
        if (!start[i]) {
            continue;
        }
        if (start[i] >= sectors) {
            other = true;
            continue;
        }
        if (!load(d, start[i], buf, sum)) {
            return SD_FS_UNREAD;
        }
        fs = boot_sector(buf);
        fat = fat || fs == SD_FS_FAT;
        exfat = exfat || fs == SD_FS_EXFAT;
        other = other || fs == SD_FS_OTHER;
    }
    return fat ? SD_FS_FAT : exfat && !other ? SD_FS_EXFAT : SD_FS_OTHER;
}

bool sd_fat32_plan(uint32_t sectors, sd_fat32_t *p)
{
    if (sectors <= 2 * SD_FAT32_ALIGN) {
        return false;
    }
    const uint32_t size = sectors - SD_FAT32_ALIGN;
    for (uint32_t c = 64; c; c /= 2) {
        const uint32_t fat = (size / c + 2 + SEC / 4 - 1) / (SEC / 4);
        const uint32_t data = (32 + 2 * fat + SD_FAT32_ALIGN - 1) / SD_FAT32_ALIGN * SD_FAT32_ALIGN;
        if (data >= size) {
            return false;
        }
        const uint32_t n = (size - data) / c;
        if (n >= 65525 + 16) {          /* fewer are FAT16; the specification says to stay clear of the border */
            *p = (sd_fat32_t){.sectors = sectors, .reserved = data - 2 * fat, .fat = fat, .clusters = n, .cluster = c};
            return true;
        }
    }
    return false;
}

/* The sectors that are not just zeros, as sector numbers on the card. The partition table is the last one. */
#define PARTS 10
static uint32_t part_at(const sd_fat32_t *p, int i)
{
    static const uint8_t boot[] = {0, 1, 2, 6, 7, 8};       /* boot sector, free space, boot code; and the copy of the three */
    const uint32_t vol = SD_FAT32_ALIGN, fats = vol + p->reserved;
    return i < 6 ? vol + boot[i] : i < 8 ? fats + (uint32_t)(i - 6) * p->fat : i == 8 ? fats + 2 * p->fat : 0;
}

static void part_make(const sd_fat32_t *p, int i, uint32_t id, uint8_t *b)
{
    static const uint8_t sector0[] = {
        0xEB, 0x58, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0',
        0x00, 0x02, 0, 0, 0, 2, 0, 0, 0, 0, 0xF8, 0, 0,     /* 512 bytes, two tables, a fixed disk */
        63, 0, 255, 0,
    };
    const uint32_t size = p->sectors - SD_FAT32_ALIGN;
    memset(b, 0, SEC);
    if (i == 6 || i == 7) {
        put32(b, 0x0FFFFFF8);
        put32(b + 4, 0x0FFFFFFF);
        put32(b + 8, 0x0FFFFFFF);       /* the root folder, one cluster */
        return;
    }
    if (i == 8) {
        memcpy(b, "SENTINEL   \x08", 12);
        return;
    }
    b[510] = 0x55;
    b[511] = 0xAA;
    if (i == 9) {
        put32(b + 440, id);
        memcpy(b + 446, "\x00\xFE\xFF\xFF\x0C\xFE\xFF\xFF", 8);     /* FAT32 by sector numbers; no cylinders and heads */
        put32(b + 454, SD_FAT32_ALIGN);
        put32(b + 458, size);
    } else if (i % 3 == 0) {
        memcpy(b, sector0, sizeof(sector0));
        b[13] = (uint8_t)p->cluster;
        b[14] = (uint8_t)p->reserved;
        b[15] = (uint8_t)(p->reserved >> 8);
        put32(b + 28, SD_FAT32_ALIGN);
        put32(b + 32, size);
        put32(b + 36, p->fat);
        put32(b + 44, 2);
        b[48] = 1;                      /* free space */
        b[50] = 6;                      /* the copy */
        b[64] = 0x80;
        b[66] = 0x29;
        put32(b + 67, id);
        memcpy(b + 71, "SENTINEL   FAT32   ", 19);
    } else if (i % 3 == 1) {
        put32(b, 0x41615252);
        put32(b + 484, 0x61417272);
        put32(b + 488, p->clusters - 1);
        put32(b + 492, 3);
    }
}

static int write_part(const sd_disk_t *d, const sd_fat32_t *p, int i, uint32_t id, uint8_t *buf)
{
    part_make(p, i, id, buf);
    return d->write(d->ctx, part_at(p, i), buf, 1);
}

static int check_part(const sd_disk_t *d, const sd_fat32_t *p, int i, uint32_t id, uint8_t *buf)
{
    const int err = d->read(d->ctx, part_at(p, i), buf + SEC, 1);
    part_make(p, i, id, buf);
    return err ? err : memcmp(buf, buf + SEC, SEC) ? -1 : 0;
}

int sd_fat32_format(const sd_disk_t *d, const sd_fat32_t *p, uint32_t id, uint8_t *buf)
{
    memset(buf, 0, SEC);
    memcpy(buf, MARK, sizeof(MARK));
    int err = d->write(d->ctx, 0, buf, 1);
    if (!err) {
        err = d->read(d->ctx, 0, buf + SEC, 1);
    }
    if (!err && memcmp(buf, buf + SEC, SEC)) {
        err = -1;
    }
    memset(buf, 0, SD_FAT32_BUF * SEC);
    /* From behind the mark to the end of the root folder; and the last sector, where GPT has a copy of itself. */
    const uint32_t end = part_at(p, 8) + p->cluster;
    for (uint32_t s = 1, n; !err && s < end; s += n) {
        n = SD_FAT32_BUF - s % SD_FAT32_BUF;
        n = n < end - s ? n : end - s;
        err = d->write(d->ctx, s, buf, n);
        if (d->progress) {
            d->progress(d->ctx, s + n, end);
        }
    }
    if (!err) {
        err = d->write(d->ctx, p->sectors - 1, buf, 1);
    }
    for (int i = 0; !err && i < PARTS - 1; i++) {
        err = write_part(d, p, i, id, buf);
    }
    for (int i = 0; !err && i < PARTS - 1; i++) {
        err = check_part(d, p, i, id, buf);
    }
    if (!err) {
        err = write_part(d, p, PARTS - 1, id, buf);
    }
    return err ? err : check_part(d, p, PARTS - 1, id, buf);
}
