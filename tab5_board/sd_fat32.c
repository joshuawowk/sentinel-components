/* See sd_fat32.h. The layout: Microsoft's FAT specification (fatgen103) and the SD Association's File System Specification. */
#include "sd_fat32.h"
#include <string.h>

#define SEC 512

#define LABEL "SENTINEL   "
typedef uint32_t __attribute__((may_alias)) word_t;     /* little-endian, as the card */
static const char MARK[] = "Sentinel: formatting this card was not finished.";

static uint32_t get32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static bool signed_55aa(const uint8_t *b) { return b[510] == 0x55 && b[511] == 0xAA; }

static bool uniform(const uint8_t *b)
{
    return (b[0] == 0x00 || b[0] == 0xFF) && !memcmp(b, b + 1, SEC - 1);
}

static board_sd_kind_t boot_sector(const uint8_t *b)
{
    if (!signed_55aa(b)) {
        return BOARD_SD_OTHER;
    }
    if (!memcmp(b, "\xEB\x76\x90" "EXFAT   ", 11)) {
        return BOARD_SD_EXFAT;
    }
    const bool jump = b[0] == 0xEB || b[0] == 0xE9 || b[0] == 0xE8;
    return jump && (!memcmp(b + 82, "FAT32   ", 8) || !memcmp(b + 54, "FAT1", 4)) ? BOARD_SD_FAT : BOARD_SD_OTHER;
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

static board_sd_kind_t look(const sd_disk_t *d, uint32_t sectors, uint8_t *buf, uint32_t *sum, uint32_t *parts)
{
    if (!load(d, 0, buf, sum)) {
        return BOARD_SD_UNREADABLE;
    }
    if (!memcmp(buf, MARK, sizeof(MARK))) {
        return BOARD_SD_UNFINISHED;
    }
    if (uniform(buf)) {
        /* A lost first sector is no blank card: nothing either where GPT has its two headers and where partitions start. */
        const uint32_t at[] = {1, 2, 63, 2048, SD_FAT32_ALIGN, 4 * SD_FAT32_ALIGN, sectors - 1};
        bool blank = true;
        for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
            if (at[i] < sectors) {
                if (!load(d, at[i], buf, sum)) {
                    return BOARD_SD_UNREADABLE;
                }
                blank = blank && uniform(buf);
            }
        }
        return blank ? BOARD_SD_BLANK : BOARD_SD_OTHER;
    }
    board_sd_kind_t fs = boot_sector(buf);
    if (fs != BOARD_SD_OTHER || !signed_55aa(buf)) {
        return fs;
    }
    uint32_t start[4], seen = 0;        /* a bit for each kind */
    for (int i = 0; i < 4; i++) {
        start[i] = get32(buf + 446 + 16 * i + 8);
    }
    for (int i = 0; i < 4; i++) {
        if (start[i]) {
            ++*parts;
            fs = BOARD_SD_OTHER;
            if (start[i] < sectors) {
                if (!load(d, start[i], buf, sum)) {
                    return BOARD_SD_UNREADABLE;
                }
                fs = boot_sector(buf);
            }
            seen |= 1u << fs;
        }
    }
    return seen & 1u << BOARD_SD_FAT ? BOARD_SD_FAT : seen == 1u << BOARD_SD_EXFAT ? BOARD_SD_EXFAT : BOARD_SD_OTHER;
}

void sd_fs_look(const sd_disk_t *d, uint8_t *buf, board_sd_found_t *f)
{
    f->sum = 2166136261u;
    f->parts = 0;
    f->kind = f->sectors ? look(d, f->sectors, buf, &f->sum, &f->parts) : BOARD_SD_UNREADABLE;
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

/* The sectors that are not just zeros: 0 to 5 the boot sector, free space and boot code, and the copy of the three; the two tables; then these.
 * P_FAR: a mark in two far sectors, for a card that has less than it says; P_CLEAR: zeros there again. */
enum { P_ROOT = 8, P_TABLE, P_MARK, P_FAR, P_CLEAR = P_FAR + 2 };
static uint32_t part_at(const sd_fat32_t *p, int i)
{
    static const uint8_t boot[] = {0, 1, 2, 6, 7, 8};
    const uint32_t vol = SD_FAT32_ALIGN, fats = vol + p->reserved;
    if (i >= P_FAR) {
        /* The last sector, where GPT has a copy of itself. And one that is sector 1 to a card that ignores the upper bits of the number. */
        uint32_t top = 1u << 31;
        while (top + 1 >= p->sectors) {
            top /= 2;
        }
        return (i - P_FAR) % 2 ? p->sectors - 1 : top + 1;
    }
    return i < 6 ? vol + boot[i] : i < P_ROOT ? fats + (uint32_t)(i - 6) * p->fat : i == P_ROOT ? fats + 2 * p->fat : 0;
}

static void part_make(const sd_fat32_t *p, int i, uint32_t id, uint8_t *b)
{
    word_t *w = (word_t *)b;
    const uint32_t size = p->sectors - SD_FAT32_ALIGN;
    memset(b, 0, SEC);
    if (i >= P_FAR) {
        if (i < P_CLEAR) {
            w[0] = id;                  /* not the mark of an earlier try */
            w[1] = part_at(p, i);
        }
        return;
    }
    if (i == P_MARK) {
        memcpy(b, MARK, sizeof(MARK));
        return;
    }
    if (i == P_ROOT) {
        memcpy(b, LABEL "\x08", 12);
        return;
    }
    if (i == 6 || i == 7) {
        w[0] = 0x0FFFFFF8;
        w[1] = w[2] = 0x0FFFFFFF;       /* the root folder, one cluster */
        return;
    }
    w[127] = 0xAA550000;
    if (i == P_TABLE) {
        static const uint8_t entry[] = {0x00, 0xFE, 0xFF, 0xFF, 0x0C, 0xFE, 0xFF, 0xFF};    /* FAT32 by sector numbers; no cylinders and heads */
        w[440 / 4] = id;
        memcpy(b + 446, entry, 8);
        put32(b + 454, SD_FAT32_ALIGN);
        put32(b + 458, size);
    } else if (i % 3 == 0) {
        memcpy(b, "\xEB\x58\x90MSDOS5.0", 11);
        w[3] = 2u | p->cluster << 8 | p->reserved << 16;    /* 512 bytes a sector: its low byte is 0, at 11 */
        w[4] = 2;                       /* tables */
        w[5] = 0xF800;                  /* a fixed disk */
        w[6] = 63 | 255 << 16;
        w[7] = SD_FAT32_ALIGN;
        w[8] = size;
        w[9] = p->fat;
        w[11] = 2;                      /* the root folder's cluster */
        w[12] = 1 | 6 << 16;            /* free space; the copy of these three sectors */
        w[16] = 0x290080;
        put32(b + 67, id);
        memcpy(b + 71, LABEL "FAT32   ", 19);
    } else if (i % 3 == 1) {
        w[0] = 0x41615252;
        w[121] = 0x61417272;
        w[122] = p->clusters - 1;
        w[123] = 3;
    }
}

static int step(const sd_disk_t *d, const sd_fat32_t *p, int i, uint32_t id, uint8_t *buf, bool check)
{
    const int err = check ? d->read(d->ctx, part_at(p, i), buf + SEC, 1) : 0;
    part_make(p, i, id, buf);
    return err ? err : !check ? d->write(d->ctx, part_at(p, i), buf, 1) : memcmp(buf, buf + SEC, SEC) ? -1 : 0;
}

enum { WRITE = 1, CHECK = 2, BOTH = 3 };
/* Unless there was an error before: writes the parts from..to, then reads them back. */
static int steps(int err, int what, const sd_disk_t *d, const sd_fat32_t *p, int from, int to, uint32_t id, uint8_t *buf)
{
    for (int check = !(what & WRITE); check <= what / CHECK; check++) {
        for (int i = from; !err && i <= to; i++) {
            err = step(d, p, i, id, buf, check);
        }
    }
    return err;
}

static int zeros(const sd_disk_t *d, uint32_t sector, uint8_t *buf)
{
    const int err = d->read(d->ctx, sector, buf, 1);
    return err ? err : buf[0] || !uniform(buf) ? -1 : 0;
}

int sd_fat32_format(const sd_disk_t *d, const sd_fat32_t *p, uint32_t id, uint8_t *buf)
{
    int err = steps(0, BOTH, d, p, P_MARK, P_MARK, id, buf);
    err = steps(err, WRITE, d, p, P_FAR, P_FAR + 1, id, buf);
    memset(buf, 0, SD_FAT32_BUF * SEC);
    /* Zeros from behind the mark to the end of the root folder; then one sector of every write is read back, any one. */
    const uint32_t end = part_at(p, P_ROOT) + p->cluster;
    uint32_t any = id;
    for (int check = 0; check < 2; check++) {
        for (uint32_t s = 1, n; !err && s < end; s += n) {
            n = SD_FAT32_BUF - s % SD_FAT32_BUF;
            n = n < end - s ? n : end - s;
            if (check) {
                any = any * 1664525 + 1013904223;
                err = zeros(d, s + (any >> 16) % n, buf);
                continue;
            }
            err = d->write(d->ctx, s, buf, n);
            if (d->progress) {
                d->progress(d->ctx, s + n, end);
            }
        }
    }
    for (int i = 7; !err && i <= P_ROOT; i++) {
        err = zeros(d, part_at(p, i) - 1, buf);         /* a table's last; its first is read back below */
    }
    err = steps(err, CHECK, d, p, P_FAR, P_FAR + 1, id, buf);
    err = steps(err, BOTH, d, p, P_CLEAR, P_CLEAR + 1, id, buf);
    err = steps(err, BOTH, d, p, 0, P_ROOT, id, buf);
    return steps(err, BOTH, d, p, P_TABLE, P_TABLE, id, buf);
}
