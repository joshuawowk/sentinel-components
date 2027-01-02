/* See run.sh. Commands: make SECTORS, a card that was full of other data, formatted and used by FatFs; gpt SECTORS and over FILE; cuts SECTORS, a
 * power cut after every single write. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ff.h"
#include "diskio.h"
#include "sd_fat32.h"

#define DIE(...) do { printf(__VA_ARGS__); printf(" (line %d)\n", __LINE__); exit(1); } while (0)
#define NEED(x) do { if (!(x)) DIE("FAIL %s", #x); } while (0)

/* ------------------------------------------- the card: the sectors before the partition, and the partition for fsck.fat to read */

static int s_fd[2];
static uint32_t s_size, s_split;
static long s_writes, s_cut = -1;

static void card(uint32_t sectors)
{
    static const char *const name[] = {"card.head", "card.part"};
    s_size = sectors;
    s_split = SD_FAT32_ALIGN;
    s_writes = 0;
    s_cut = -1;
    for (int i = 0; i < 2; i++) {
        if (s_fd[i] > 0) {
            close(s_fd[i]);
        }
        NEED((s_fd[i] = open(name[i], O_RDWR | O_CREAT | O_TRUNC, 0644)) >= 0);
        NEED(!ftruncate(s_fd[i], (off_t)(i ? sectors - s_split : s_split) * 512));
    }
}

static void move(bool write, uint8_t *b, uint32_t s, uint32_t n)
{
    static const uint8_t zero[512];
    for (; n; s++, n--, b += 512) {
        const int fd = s_fd[s >= s_split];
        const off_t at = (off_t)(s >= s_split ? s - s_split : s) * 512;
        if (!write) {
            NEED(pread(fd, b, 512, at) == 512);
        } else if (n >= 8 && at % 4096 == 0 && !memcmp(b, zero, 512) && !memcmp(b, b + 512, 7 * 512)) {
            NEED(!fallocate(fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, at, 4096));      /* stays a small file */
            s += 7;
            n -= 7;
            b += 7 * 512;
        } else {
            NEED(pwrite(fd, b, 512, at) == 512);
        }
    }
}

static int rd(void *ctx, uint32_t s, void *b, uint32_t n)
{
    (void)ctx;
    NEED(s < s_size && n <= s_size - s);
    move(false, b, s, n);
    return 0;
}

static int wr(void *ctx, uint32_t s, const void *b, uint32_t n)
{
    (void)ctx;
    NEED(s < s_size && n <= s_size - s);
    if (s_cut >= 0 && s_writes >= s_cut) {
        return 8;
    }
    s_writes++;
    move(true, (uint8_t *)b, s, n);
    return 0;
}

static const sd_disk_t D = {rd, wr, NULL, NULL};
static _Alignas(4) uint8_t s_buf[SD_FAT32_BUF * 512];

/* What was on it before: no zeros. */
static void old_data(uint32_t from, uint32_t n)
{
    static uint8_t b[512 * 64];
    for (size_t i = 0; i < sizeof(b); i++) {
        b[i] = (uint8_t)(rand() >> 7) | 1;
    }
    for (uint32_t k; n; from += k, n -= k) {
        k = n < 64 ? n : 64;
        move(true, b, from, k);
    }
}

static board_sd_kind_t look(void)
{
    board_sd_found_t f = {.sectors = s_size};
    sd_fs_look(&D, s_buf, &f);
    return f.kind;
}

/* ------------------------------------------- what ESP-IDF's FatFs needs */

#if FF_DEFINED < 80386           /* R0.16, ESP-IDF 6.1 */
const
#endif
PARTITION VolToPart[FF_VOLUMES] = {{0, 0}, {1, 0}};
DSTATUS ff_disk_initialize(BYTE d) { (void)d; return 0; }
DSTATUS ff_disk_status(BYTE d) { (void)d; return 0; }
DRESULT ff_disk_read(BYTE d, BYTE *b, LBA_t s, UINT n) { (void)d; return rd(NULL, s, b, n) ? RES_ERROR : RES_OK; }
DRESULT ff_disk_write(BYTE d, const BYTE *b, LBA_t s, UINT n) { (void)d; return wr(NULL, s, b, n) ? RES_ERROR : RES_OK; }
DRESULT ff_disk_ioctl(BYTE d, BYTE cmd, void *b)
{
    (void)d;
    if (cmd == GET_SECTOR_COUNT) {
        *(DWORD *)b = s_size;
    } else if (cmd == GET_SECTOR_SIZE) {
        *(WORD *)b = 512;
    } else if (cmd != CTRL_SYNC) {
        return RES_ERROR;
    }
    return RES_OK;
}
DWORD get_fattime(void) { return (DWORD)47 << 25 | 1 << 21 | 1 << 16; }
void *ff_memalloc(UINT n) { return malloc(n); }
void ff_memfree(void *p) { free(p); }
int ff_mutex_create(int v) { (void)v; return 1; }
void ff_mutex_delete(int v) { (void)v; }
int ff_mutex_take(int v) { (void)v; return 1; }
void ff_mutex_give(int v) { (void)v; }

static FATFS s_fs;
static FRESULT mount(void)
{
    memset(&s_fs, 0, sizeof(s_fs));
    return f_mount(&s_fs, "0:", 1);
}

static int entries(void)
{
    FF_DIR d;
    FILINFO f;
    int n = 0;
    NEED(f_opendir(&d, "0:") == FR_OK);
    while (f_readdir(&d, &f) == FR_OK && f.fname[0]) {
        n++;
    }
    f_closedir(&d);
    return n;
}

/* ------------------------------------------- the tests */

static sd_fat32_t s_plan;

static void make(uint32_t sectors)
{
    char label[16];
    DWORD id, free_n;
    FATFS *fs;
    FIL f;
    UINT n;
    card(sectors);
    old_data(0, s_plan.reserved + 4 * SD_FAT32_ALIGN < sectors && sectors < 300000000 ? 2 * SD_FAT32_ALIGN + 2 * s_plan.fat + 64 : 4096);
    NEED(sd_fat32_format(&D, &s_plan, 0x12345678, s_buf) == 0);
    NEED(look() == BOARD_SD_FAT);
    NEED(mount() == FR_OK && s_fs.fs_type == FS_FAT32 && s_fs.csize == s_plan.cluster);
    NEED(f_getlabel("0:", label, &id) == FR_OK && !strcmp(label, "SENTINEL") && id == 0x12345678);
    NEED(f_getfree("0:", &free_n, &fs) == FR_OK && free_n == s_plan.clusters - 1 && entries() == 0);
    NEED(f_mkdir("0:/sentinel") == FR_OK && f_mkdir("0:/sentinel/library") == FR_OK);
    NEED(f_open(&f, "0:/sentinel/library/a long name.bin", FA_WRITE | FA_CREATE_NEW) == FR_OK);
    for (int i = 0; i < 40; i++) {
        memset(s_buf, i + 1, sizeof(s_buf));
        NEED(f_write(&f, s_buf, sizeof(s_buf), &n) == FR_OK && n == sizeof(s_buf));
    }
    NEED(f_close(&f) == FR_OK && f_mount(NULL, "0:", 0) == FR_OK);
    printf("%u sectors: clusters of %u, tables at %u, first cluster at %u\n", (unsigned)sectors, (unsigned)s_plan.cluster * 512,
           (unsigned)(SD_FAT32_ALIGN + s_plan.reserved), (unsigned)(SD_FAT32_ALIGN + s_plan.reserved + 2 * s_plan.fat));
}

static void cuts(uint32_t sectors)
{
    card(sectors);
    NEED(sd_fat32_format(&D, &s_plan, 1, s_buf) == 0);
    const long all = s_writes;
    for (long n = 0; n <= all; n++) {
        card(sectors);
        NEED(sd_fat32_format(&D, &s_plan, 1, s_buf) == 0);      /* a card in use, its tables and folders full */
        old_data(SD_FAT32_ALIGN + s_plan.reserved, 2 * s_plan.fat + s_plan.cluster);
        s_writes = 0;
        s_cut = n;
        const int err = sd_fat32_format(&D, &s_plan, 2, s_buf);
        s_cut = -1;
        const board_sd_kind_t k = look();
        const FRESULT r = mount();
        f_mount(NULL, "0:", 0);
        const bool whole = n == all;
        if ((err == 0) != whole || k != (n == 0 || whole ? BOARD_SD_FAT : BOARD_SD_UNFINISHED) || (n && r != (whole ? FR_OK : FR_NO_FILESYSTEM))) {
            DIE("cut after %ld of %ld writes: error %d, looks like %d, FatFs says %d", n, all, err, k, r);
        }
        NEED(sd_fat32_format(&D, &s_plan, 3, s_buf) == 0 && mount() == FR_OK && entries() == 0);
        f_mount(NULL, "0:", 0);
    }
    printf("%u sectors: cut after each of %ld writes, never mounted half done, a second try always worked\n", (unsigned)sectors, all);
}

static uint32_t crc32(const uint8_t *b, size_t n)
{
    uint32_t c = ~0u;
    while (n--) {
        c ^= *b++;
        for (int i = 0; i < 8; i++) {
            c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
        }
    }
    return ~c;
}

static void p32(uint8_t *b, uint32_t v) { memcpy(b, &v, 4); }

static void whole_file(const char *path, uint32_t sectors, bool fresh)
{
    s_size = s_split = sectors;         /* all in the first file */
    NEED((s_fd[0] = open(path, fresh ? O_RDWR | O_CREAT | O_TRUNC : O_RDWR, 0644)) >= 0);
    NEED(!ftruncate(s_fd[0], (off_t)sectors * 512));
}

static void gpt(uint32_t sectors)
{
    static uint8_t t[32 * 512], h[512], m[512];
    whole_file("card.img", sectors, true);
    memcpy(t, "\xA2\xA0\xD0\xEB\xE5\xB9\x33\x44\x87\xC0\x68\xB6\xB7\x26\x99\xC7", 16);     /* Microsoft basic data */
    memset(t + 16, 7, 16);
    p32(t + 32, 2048);
    p32(t + 40, sectors - 2048);
    for (int copy = 0; copy < 2; copy++) {
        memset(h, 0, sizeof(h));
        memcpy(h, "EFI PART\0\0\1\0\x5C\0\0\0", 16);
        p32(h + 24, copy ? sectors - 1 : 1);
        p32(h + 32, copy ? 1 : sectors - 1);
        p32(h + 40, 34);
        p32(h + 48, sectors - 34);
        memset(h + 56, 9, 16);
        p32(h + 72, copy ? sectors - 33 : 2);
        p32(h + 80, 128);
        p32(h + 84, 128);
        p32(h + 88, crc32(t, sizeof(t)));
        p32(h + 16, crc32(h, 92));
        move(true, t, copy ? sectors - 33 : 2, 32);
        move(true, h, copy ? sectors - 1 : 1, 1);
    }
    m[450] = 0xEE;
    p32(m + 454, 1);
    p32(m + 458, sectors - 1);
    m[510] = 0x55;
    m[511] = 0xAA;
    move(true, m, 0, 1);
    NEED(look() == BOARD_SD_OTHER);
}

static void over(const char *path, uint32_t sectors)
{
    whole_file(path, sectors, false);
    NEED(sd_fat32_plan(sectors, &s_plan) && sd_fat32_format(&D, &s_plan, 1, s_buf) == 0 && mount() == FR_OK);
    f_mount(NULL, "0:", 0);
    /* Not by the last sector either, where tools look for the copy. */
    static uint8_t b[512];
    move(false, b, 1, 1);
    NEED(memcmp(b, "EFI PART", 8));
    move(false, b, sectors - 1, 1);
    NEED(memcmp(b, "EFI PART", 8));
    printf("GPT and its copy are gone\n");
}

int main(int argc, char **argv)
{
    NEED(argc == 3);
    if (!strcmp(argv[1], "over")) {
        const int fd = open(argv[2], O_RDONLY);
        const off_t size = lseek(fd, 0, SEEK_END);
        close(fd);
        over(argv[2], (uint32_t)(size / 512));
        return 0;
    }
    const uint32_t sectors = (uint32_t)strtoul(argv[2], NULL, 10);
    NEED(sd_fat32_plan(sectors, &s_plan));
    !strcmp(argv[1], "make") ? make(sectors) : !strcmp(argv[1], "cuts") ? cuts(sectors) : gpt(sectors);
    return 0;
}
