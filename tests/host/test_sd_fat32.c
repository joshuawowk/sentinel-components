/* tab5_board/sd_fat32.c on cards of 64 MB to 1 TB held as the sectors written: the layout read back as Microsoft's specification has it,
 * the power cut after every write, reads that fail, and what may be called blank or exFAT. The same code under FatFs itself and fsck.fat: the
 * pull request that added it. */
#include <stdlib.h>
#include <string.h>
#include "../../tab5_board/sd_fat32.h"
#include "t.h"

/* ---- a card: the sectors that are not zero, or not written */
#define MAX 4096
static struct {
    uint32_t at;
    uint8_t b[512];
} s_sec[MAX];
static int s_n;
static uint32_t s_size, s_zero_to, s_old_from, s_old_to;
static long s_writes, s_cut = -1;
static int64_t s_bad = -1, s_deaf = -1;      /* a sector whose read fails; one whose writes do nothing */
static long s_deaf_from;                     /* ... after so many writes */
static uint32_t s_drop_from, s_drop_to;      /* of the run of zeros: these are not written */
static uint32_t s_real;                      /* what the card has of the size it says; 0: all */
static bool s_wraps;                         /* and what is behind that goes to the start; else it is dropped */
static uint8_t s_old = 0xA5;                 /* what was there before, outside s_sec */
static uint32_t s_last;
static int s_back;                           /* progress that went back */

static int find(uint32_t at)
{
    for (int i = 0; i < s_n; i++) {
        if (s_sec[i].at == at) {
            return i;
        }
    }
    return -1;
}

static void put(uint32_t at, const uint8_t *b)
{
    int i = find(at);
    if (i < 0) {
        i = s_n++;
        if (s_n > MAX) {
            abort();
        }
    }
    s_sec[i].at = at;
    memcpy(s_sec[i].b, b, 512);
}

static void get(uint32_t at, uint8_t *b)
{
    const int i = find(at);
    if (i >= 0) {
        memcpy(b, s_sec[i].b, 512);
    } else {
        memset(b, at >= s_drop_from && at < s_drop_to ? s_old : at >= 1 && at < s_zero_to ? 0 : at >= s_old_from && at < s_old_to ? s_old : 0, 512);
    }
}

static int rd(void *ctx, uint32_t s, void *buf, uint32_t n)
{
    (void)ctx;
    for (uint32_t i = 0; i < n; i++) {
        if (s + i >= s_size || (int64_t)(s + i) == s_bad) {
            return 7;
        }
        if (!s_real || s + i < s_real || s_wraps) {
            get(s_real ? (s + i) % s_real : s + i, (uint8_t *)buf + 512 * i);
        } else {
            memset((uint8_t *)buf + 512 * i, 0, 512);
        }
    }
    return 0;
}

static int wr(void *ctx, uint32_t s, const void *buf, uint32_t n)
{
    (void)ctx;
    CHECK(s < s_size && n <= s_size - s);
    if (s_cut >= 0 && s_writes >= s_cut) {
        return 8;
    }
    s_writes++;
    if (s_real && s >= s_real) {
        if (!s_wraps) {
            return 0;
        }
        s %= s_real;
    }
    static const uint8_t zero[SD_FAT32_BUF * 512];
    if (n > 1) {                            /* the long run of zeros from sector 1 on, without gaps */
        CHECK(!memcmp(buf, zero, n * 512) && s <= (s_zero_to ? s_zero_to : 1));
        for (int i = 0; i < s_n; i++) {
            if (s_sec[i].at >= s && s_sec[i].at < s + n) {
                s_sec[i--] = s_sec[--s_n];
            }
        }
        s_zero_to = s + n;
    } else if ((int64_t)s != s_deaf || s_writes <= s_deaf_from) {
        put(s, buf);
        if (s == s_zero_to) {
            s_zero_to = s + 1;
        }
    }
    return 0;
}

static void progress(void *ctx, uint32_t done, uint32_t total)
{
    (void)ctx;
    s_back += done < s_last || done > total;
    s_last = done;
}

static const sd_disk_t D = {rd, wr, progress, NULL};
static _Alignas(4) uint8_t s_buf[SD_FAT32_BUF * 512];

static void card(uint32_t sectors)
{
    s_size = sectors;
    s_n = 0;
    s_writes = 0;
    s_cut = s_bad = s_deaf = -1;
    s_deaf_from = 0;
    s_drop_from = s_drop_to = s_real = 0;
    s_zero_to = 0;
    s_old_from = 0;
    s_old_to = sectors;
    s_last = 0;
}

static uint32_t u32(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static uint32_t u16(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8; }
static board_sd_found_t found(void)
{
    board_sd_found_t f = {.sectors = s_size};
    sd_fs_look(&D, s_buf, &f);
    return f;
}
static board_sd_kind_t look(void)
{
    return found().kind;
}

/* ---- the layout, read as another system reads it */
static void check_layout(uint32_t cluster_bytes)
{
    uint8_t m[512], v[512], b[512], c[512];
    get(0, m);
    CHECK(u16(m + 510) == 0xAA55 && m[446 + 4] == 0x0C && u32(m + 440) == 0xCAFE1234);
    const uint32_t part = u32(m + 454), size = u32(m + 458);
    CHECK(part == 8192 && part + size == s_size);
    for (int i = 462; i < 510; i++) {
        CHECK(m[i] == 0);
    }
    get(part, v);
    const uint32_t spc = v[13], rsv = u16(v + 14), fat = u32(v + 36), data = rsv + 2 * fat;
    CHECK(u16(v + 510) == 0xAA55 && v[0] == 0xEB && v[2] == 0x90 && u16(v + 11) == 512 && v[16] == 2 && v[21] == 0xF8);
    CHECK(u16(v + 17) == 0 && u16(v + 19) == 0 && u16(v + 22) == 0 && u16(v + 42) == 0 && u16(v + 40) == 0);
    CHECK(spc * 512 == cluster_bytes && u32(v + 28) == part && u32(v + 32) == size && u32(v + 44) == 2);
    CHECK(!memcmp(v + 71, "SENTINEL   FAT32   ", 19) && v[66] == 0x29);
    CHECK((part + data) % 8192 == 0);                       /* the first cluster on an erase block */
    const uint32_t n = (size - data) / spc;
    CHECK(n >= 65525 && n < 0x0FFFFFF5 && (uint64_t)fat * 128 >= (uint64_t)n + 2);
    get(part + 1, b);
    CHECK(u32(b) == 0x41615252 && u32(b + 484) == 0x61417272 && u32(b + 488) == n - 1 && u32(b + 492) == 3 && u32(b + 508) == 0xAA550000);
    for (uint32_t i = 0; i < 3; i++) {                      /* the copy */
        get(part + i, b);
        get(part + u16(v + 50) + i, c);
        CHECK(!memcmp(b, c, 512) && u16(b + 510) == 0xAA55);
    }
    get(part + rsv, b);
    get(part + rsv + fat, c);
    CHECK(!memcmp(b, c, 512) && u32(b) == 0x0FFFFFF8 && u32(b + 4) == 0x0FFFFFFF && u32(b + 8) == 0x0FFFFFFF && u32(b + 12) == 0);
    get(part + data, b);
    CHECK(!memcmp(b, "SENTINEL   \x08", 12) && b[32] == 0);
    CHECK(s_zero_to == part + data + spc);                  /* tables and root folder zeroed to their ends */
    CHECK(s_n == 12);                                       /* and nothing else was written but those, sector 0 and the two far ones */
    for (int i = 0; i < s_n; i++) {                         /* which are zeros again */
        CHECK(s_sec[i].at <= part + data || (s_sec[i].b[0] == 0 && !memcmp(s_sec[i].b, s_sec[i].b + 1, 511)));
    }
    get(s_size - 1, b);
    CHECK(b[0] == 0 && !memcmp(b, b + 1, 511));
}

static void test_sizes(void)
{
    static const struct {
        uint32_t sectors, cluster;
    } t[] = {{131072, 1024 / 2}, {250000, 1024}, {1000000, 4096}, {1984000, 8192}, {3900000, 16384}, {7744512, 32768}, {15523840, 32768},
             {62333952, 32768}, {124735488, 32768}, {249737216, 32768}, {1000215216, 32768}, {1953525168, 32768}, {0x7FFFFFFF, 32768}};
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        sd_fat32_t p;
        card(t[i].sectors);
        CHECK(sd_fat32_plan(t[i].sectors, &p));
        CHECK(sd_fat32_format(&D, &p, 0xCAFE1234, s_buf) == 0);
        check_layout(t[i].cluster);
        CHECK(look() == BOARD_SD_FAT && !s_back);
    }
    sd_fat32_t p;
    static const uint32_t no[] = {0, 1, 8192, 16384, 16385, 60000, 80000};
    for (unsigned i = 0; i < sizeof(no) / sizeof(no[0]); i++) {
        CHECK(!sd_fat32_plan(no[i], &p));
    }
    for (uint32_t s = 82000; s < 0x7FFF0000u; s += s / 97 + 1) {        /* every size between, by its numbers */
        if (sd_fat32_plan(s, &p)) {
            CHECK(p.clusters >= 65541 && p.reserved >= 32 && p.reserved <= 65535 && p.cluster <= 64);
            CHECK((uint64_t)p.reserved + 2 * (uint64_t)p.fat + (uint64_t)p.clusters * p.cluster <= s - 8192);
            CHECK((uint64_t)p.fat * 128 >= (uint64_t)p.clusters + 2);
        } else {
            CHECK(s < 100000);
        }
    }
}

static void test_cuts(void)
{
    sd_fat32_t p;
    sd_fat32_plan(15523840, &p);
    card(15523840);
    sd_fat32_format(&D, &p, 1, s_buf);
    const long all = s_writes;
    for (long n = 0; n <= all; n++) {
        card(15523840);
        sd_fat32_format(&D, &p, 1, s_buf);          /* a card in use before */
        s_zero_to = 0;
        s_writes = 0;
        s_cut = n;
        CHECK((sd_fat32_format(&D, &p, 0xCAFE1234, s_buf) == 0) == (n == all));
        s_cut = -1;
        CHECK(look() == (n == 0 || n == all ? BOARD_SD_FAT : BOARD_SD_UNFINISHED));
        uint8_t m[512];
        get(0, m);
        CHECK(n == 0 || n == all || u16(m + 510) != 0xAA55);        /* no other system mounts it either */
        s_zero_to = 0;
        CHECK(sd_fat32_format(&D, &p, 0xCAFE1234, s_buf) == 0);
        check_layout(32768);
    }
    /* A write that the card reports as done and did not do: noticed, and the card stays marked. */
    for (int i = 0; i < 9; i++) {
        static const uint32_t at[] = {0, 1, 2, 6, 7, 8};
        card(15523840);
        s_deaf = i < 6 ? 8192 + at[i] : 8192 + p.reserved + (uint32_t)(i - 6) * p.fat;
        CHECK(sd_fat32_format(&D, &p, 1, s_buf) == -1 && look() == BOARD_SD_UNFINISHED);
    }
    card(15523840);
    s_deaf = 0;
    CHECK(sd_fat32_format(&D, &p, 1, s_buf) == -1 && s_writes == 1);        /* the mark itself: nothing more is written */
    for (int last = 1; last <= 2; last++) {     /* the partition table, the last write; before it a table, as above */
        card(15523840);
        s_deaf = last == 1 ? 0 : 8192 + p.reserved + 2 * p.fat;
        s_deaf_from = all - last;
        CHECK(sd_fat32_format(&D, &p, 1, s_buf) == -1 && look() == BOARD_SD_UNFINISHED);
    }
}

/* Zeros that the card reports as written and that are not there, and a card that has less than it says. */
static void test_lost(void)
{
    static const uint32_t sizes[] = {1000000, 15523840, 62333952, 1953525168};
    for (unsigned i = 0; i < 4; i++) {
        sd_fat32_t p;
        CHECK(sd_fat32_plan(sizes[i], &p));
        const uint32_t fats = 8192 + p.reserved, end = fats + 2 * p.fat + p.cluster;
        const uint32_t runs = i < 2 ? end / 64 : 300;
        for (uint32_t k = 0; k < runs; k++) {       /* any one of the writes; the last ones in big tables */
            card(sizes[i]);
            s_old = 0xA5;
            s_drop_from = (end - 1) / 64 * 64 - 64 * k;
            s_drop_to = s_drop_from + 64;
            CHECK(sd_fat32_format(&D, &p, k, s_buf) == -1 && look() == BOARD_SD_UNFINISHED);
        }
        const uint32_t ends[] = {fats + p.fat - 1, fats + 2 * p.fat - 1};
        for (int k = 0; k < 2; k++) {            /* a table's last sector alone */
            card(sizes[i]);
            s_drop_from = ends[k];
            s_drop_to = ends[k] + 1;
            CHECK(sd_fat32_format(&D, &p, 1, s_buf) == -1 && look() == BOARD_SD_UNFINISHED);
        }
        for (int wraps = 0; wraps < 2; wraps++) {
            for (uint32_t real = 1u << 31; real > end; real /= 2) {
                card(sizes[i]);
                s_real = real;
                s_wraps = wraps;
                const int err = sd_fat32_format(&D, &p, 1, s_buf);
                CHECK(real >= sizes[i] ? err == 0 : err == -1 && look() == BOARD_SD_UNFINISHED);
            }
            card(sizes[i]);                         /* a few sectors only */
            s_real = sizes[i] - 8;
            s_wraps = wraps;
            CHECK(sd_fat32_format(&D, &p, 1, s_buf) == -1);
        }
        card(sizes[i]);
        CHECK(sd_fat32_format(&D, &p, 0, s_buf) == 0);
        for (int k = 0; k < s_n; k++) {             /* nothing is left of the marks */
            static const uint8_t zero[512];
            CHECK(s_sec[k].at < end || !memcmp(s_sec[k].b, zero, 512));
        }
    }
}

/* ---- what is on a card */
static void boot(uint32_t at, const char *what)
{
    uint8_t b[512] = {0};
    if (!strcmp(what, "exfat")) {
        memcpy(b, "\xEB\x76\x90" "EXFAT   ", 11);
    } else if (!strcmp(what, "fat32")) {
        memcpy(b, "\xEB\x58\x90" "MSDOS5.0", 11);
        memcpy(b + 82, "FAT32   ", 8);
    } else if (!strcmp(what, "ntfs")) {
        memcpy(b, "\xEB\x52\x90" "NTFS    ", 11);
    } else {
        memset(b, 0x33, 400);
    }
    b[510] = 0x55;
    b[511] = 0xAA;
    put(at, b);
}

static void table(uint32_t a, uint32_t b, uint8_t type)
{
    uint8_t m[512] = {0};
    const uint32_t at[2] = {a, b};
    for (int i = 0; i < 2; i++) {
        if (at[i]) {
            m[446 + 16 * i + 4] = type;
            for (int k = 0; k < 4; k++) {
                m[446 + 16 * i + 8 + k] = (uint8_t)(at[i] >> (8 * k));
            }
        }
    }
    m[510] = 0x55;
    m[511] = 0xAA;
    put(0, m);
}

/* Each sector that a look reads, failing: never anything but "unread". Returns how many it reads. */
static int each_read_fails(void)
{
    static const uint32_t at[] = {0, 1, 2, 63, 2048, 8192, 32768, 100000, 200000, 15523839};
    int n = 0;
    for (unsigned i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
        const board_sd_kind_t good = look();
        s_bad = at[i];
        const board_sd_kind_t bad = look();
        CHECK(bad == good || bad == BOARD_SD_UNREADABLE);
        n += bad == BOARD_SD_UNREADABLE;
        s_bad = -1;
    }
    return n;
}

static void test_look(void)
{
    for (int fill = 0; fill <= 0xFF; fill += 0xFF) {
        card(15523840);
        s_old = (uint8_t)fill;
        CHECK(look() == BOARD_SD_BLANK);
        CHECK(each_read_fails() == 8);
        static const uint32_t rest[] = {1, 63, 2048, 8192, 32768, 15523839};
        for (unsigned i = 0; i < sizeof(rest) / sizeof(rest[0]); i++) {     /* its first sector lost: not blank */
            card(15523840);
            boot(rest[i], i % 2 ? "exfat" : "fat32");
            CHECK(look() == BOARD_SD_OTHER);
        }
    }
    s_old = 0xA5;
    card(15523840);
    CHECK(look() == BOARD_SD_OTHER);
    s_old = 0;
    boot(0, "exfat");
    CHECK(look() == BOARD_SD_EXFAT && each_read_fails() == 1);
    card(15523840);
    boot(0, "ntfs");
    CHECK(look() == BOARD_SD_OTHER);
    card(15523840);
    table(32768, 0, 7);
    boot(32768, "exfat");
    CHECK(look() == BOARD_SD_EXFAT && each_read_fails() == 2);
    table(32768, 100000, 7);
    boot(100000, "exfat");
    CHECK(look() == BOARD_SD_EXFAT && each_read_fails() == 3);
    boot(100000, "ntfs");
    CHECK(look() == BOARD_SD_OTHER);               /* something else beside it */
    boot(100000, "fat32");
    CHECK(look() == BOARD_SD_FAT);
    boot(32768, "junk");
    CHECK(look() == BOARD_SD_FAT);
    table(32768, 0, 7);
    CHECK(look() == BOARD_SD_OTHER);
    table(0, 0, 0);
    CHECK(look() == BOARD_SD_OTHER);               /* a partition table without partitions */
    table(1, 0, 0xEE);
    CHECK(look() == BOARD_SD_OTHER);               /* GPT */
    table(0xFFFFFFF0u, 32768, 7);
    boot(32768, "exfat");
    CHECK(look() == BOARD_SD_OTHER);               /* a partition behind the card's end */
    /* Two looks of the same card agree, and a change shows. */
    table(32768, 0, 7);
    const board_sd_found_t a = found(), b = found();
    CHECK(a.kind == BOARD_SD_EXFAT && a.parts == 1 && !memcmp(&a, &b, sizeof(a)));
    uint8_t v[512];
    get(32768, v);
    v[100] ^= 1;                                /* the serial number: another exFAT */
    put(32768, v);
    const board_sd_found_t c = found();
    CHECK(c.kind == BOARD_SD_EXFAT && c.sum != a.sum);
    /* A second partition shows, whatever is in it. */
    for (int i = 0; i < 2; i++) {
        boot(32768, i ? "fat32" : "exfat");
        table(32768, 100000, 7);
        boot(100000, "junk");
        CHECK(found().parts == 2 && look() == (i ? BOARD_SD_FAT : BOARD_SD_OTHER));
    }
    boot(0, "fat32");
    CHECK(found().parts == 0);
}

/* Random first sectors with and without the signatures: no read past the card, and never a go for what is none of the three. */
static void test_fuzz(void)
{
    srand(1);
    int exfat = 0;
    for (int i = 0; i < 200000; i++) {
        uint8_t m[512];
        card(82000 + (uint32_t)rand() % 1000000);
        s_old = 0;
        for (int k = 0; k < 512; k++) {
            m[k] = (uint8_t)(rand() >> 5);
        }
        if (i & 1) {
            m[510] = 0x55;
            m[511] = 0xAA;
            for (int k = 0; k < 4; k++) {
                m[446 + 16 * k + 10] &= 0x0F;
                m[446 + 16 * k + 11] = 0;
            }
            if (i & 2) {
                boot(u32(m + 454) ? u32(m + 454) : 1, "exfat");
            }
            if (i & 4) {
                memset(m + 462, 0, 48);
            }
        }
        put(0, m);
        const board_sd_kind_t fs = look();
        CHECK(fs == BOARD_SD_OTHER || (fs == BOARD_SD_EXFAT && (i & 3) == 3));
        exfat += fs == BOARD_SD_EXFAT;
    }
    CHECK(exfat > 1000);
}

int main(void)
{
    test_sizes();
    test_cuts();
    test_lost();
    test_look();
    test_fuzz();
    return DONE();
}
