/* tab5_board/sd_format.c: a card that is swapped, pulled out, changed or stops being readable, at every single call between the confirmation
 * and the last write. The one rule: no card but the confirmed one is ever written to, and none that failed to read. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "../../tab5_board/sd_format.h"
#include "t.h"

#define SECTORS 15523840u
typedef struct {
    board_sd_found_t id;
    uint8_t s0[512], s8192[512];        /* what sd_fs_look() needs; the rest is zeros */
    int writes;
} model_t;
static model_t s_a, s_b;
static model_t *s_in;                   /* the card in the slot; NULL: none */
static bool s_open;                     /* it was started since it was put in */
static int s_calls, s_at;               /* at call number s_at, s_event happens */
static void (*s_event)(void);
static int s_fail_open = -99, s_bad_reads, s_bad_writes, s_lie;
static int s_lowest, s_faster;

static void step(void)
{
    if (s_event && ++s_calls == s_at) {
        s_event();
    }
}

static int m_open(void *ctx, int speed, board_sd_found_t *f)
{
    (void)ctx;
    step();
    *(speed < 0 ? &s_lowest : &s_faster) += 1;
    if (!s_in) {
        return SD_OPEN_SILENT;
    }
    if (speed == s_fail_open) {
        return 5;
    }
    s_open = true;
    memcpy(f, &s_in->id, offsetof(board_sd_found_t, sum));
    return 0;
}

static void m_close(void *ctx)
{
    (void)ctx;
    step();
    s_open = false;
}

static int m_read(void *ctx, uint32_t s, void *buf, uint32_t n)
{
    (void)ctx;
    step();
    CHECK(n == 1);
    if (!s_in || !s_open || (s_bad_reads && --s_bad_reads >= 0)) {
        return 6;
    }
    memset(buf, 0, 512);
    if (s == 0 || s == 8192) {
        memcpy(buf, s ? s_in->s8192 : s_in->s0, 512);
    } else if (s_in->writes) {
        return 99;                      /* this model keeps two sectors: reading back is test_sd_fat32.c's */
    }
    if (s_lie && --s_lie == 0) {
        ((uint8_t *)buf)[3] ^= 1;
    }
    return 0;
}

static int m_write(void *ctx, uint32_t s, const void *buf, uint32_t n)
{
    (void)ctx;
    (void)n;
    step();
    if (!s_in || !s_open) {
        return 7;
    }
    if (s_bad_writes && --s_bad_writes >= 0) {
        return 8;
    }
    s_in->writes++;
    if (s == 0 || s == 8192) {
        memcpy(s ? s_in->s8192 : s_in->s0, buf, 512);
    }
    return 0;
}

static sd_card_t C = {m_open, m_close, {m_read, m_write, NULL, NULL}, 3};
static _Alignas(4) uint8_t s_buf[SD_FAT32_BUF * 512];
static sd_fat32_t s_plan;

static void boot(uint8_t *b, const char *fs)
{
    memset(b, 0, 512);
    memcpy(b, !strcmp(fs, "exfat") ? "\xEB\x76\x90" "EXFAT   " : "\xEB\x58\x90" "MSDOS5.0", 11);
    memcpy(b + 82, !strcmp(fs, "fat") ? "FAT32   " : "        ", 8);
    b[510] = 0x55;
    b[511] = 0xAA;
}

static void table(uint8_t *b)
{
    memset(b, 0, 512);
    b[450] = 7;
    b[455] = 0x20;                      /* partition at 8192 */
    b[510] = 0x55;
    b[511] = 0xAA;
}

static void fresh(const char *fs)
{
    memset(&s_a, 0, sizeof(s_a));
    s_a.id = (board_sd_found_t){.sectors = SECTORS, .serial = 0x1234, .maker = 0x035344, .made = 0x8001A5, .name = "SU08G"};
    if (fs) {
        table(s_a.s0);
        boot(s_a.s8192, fs);
    }
    s_b = s_a;
    s_b.id.serial = 0x1235;             /* the same make and size, bought together */
    s_in = &s_a;
    s_open = false;
    s_calls = s_at = s_bad_reads = s_bad_writes = s_lie = s_lowest = s_faster = 0;
    s_event = NULL;
    s_fail_open = -99;
}

static void twin(void);
static void swap(void) { s_in = s_in == &s_a ? &s_b : &s_a; s_open = false; }
/* Two cheap cards with the same identification: only what is on them differs. */
static void twin(void)
{
    if (s_in == &s_a) {
        s_b.id = s_a.id;
        memset(s_b.s0 + 440, 0x77, 4);          /* the signature in its partition table */
        swap();
    }
}
static void pull(void) { s_in = NULL; s_open = false; }
static void change(void) { s_a.s8192[100] ^= 0x55; }        /* written to in a computer meanwhile */
static void stop_reading(void) { s_bad_reads = 1 << 20; }

static board_sd_found_t look(void)
{
    board_sd_found_t f;
    sd_look(&C, s_buf, &f);
    return f;
}

static sd_format_t format(const board_sd_found_t *want) { return sd_format(&C, want, &s_plan, 1, s_buf); }

static void test_look(void)
{
    static const struct {
        const char *fs;
        board_sd_kind_t kind;
    } t[] = {{NULL, BOARD_SD_BLANK}, {"exfat", BOARD_SD_EXFAT}, {"fat", BOARD_SD_FAT}, {"ntfs", BOARD_SD_OTHER}};
    for (int i = 0; i < 4; i++) {
        fresh(t[i].fs);
        const board_sd_found_t f = look();
        CHECK(f.kind == t[i].kind && f.serial == 0x1234 && f.sectors == SECTORS && !strcmp(f.name, "SU08G"));
        CHECK(s_lowest == 2 && s_faster == 0);
        /* Anything that happens between, or one read that fails or differs, at every call of the two looks. */
        void (*const ev[])(void) = {swap, pull, stop_reading, change};
        fresh(t[i].fs);
        s_event = stop_reading;
        look();
        const int calls = s_calls;
        for (int e = 0; e < 4; e++) {
            for (int at = 1; at <= calls; at++) {
                fresh(t[i].fs);
                s_event = ev[e];
                s_at = at;
                const board_sd_found_t g = look();
                const bool whole = g.kind == t[i].kind;         /* nothing noticed: then it is one card, read twice */
                CHECK(g.kind == BOARD_SD_UNREADABLE || (at == 1 && g.kind == BOARD_SD_NONE) || whole || (e == 3 && g.kind == BOARD_SD_OTHER));
                CHECK(!whole || e == 3 || at == 1 || at >= calls);
                CHECK(s_a.writes + s_b.writes == 0);
            }
        }
        for (int n = 1; n <= 20; n++) {
            fresh(t[i].fs);
            s_lie = n;
            const board_sd_found_t g = look();
            CHECK(s_lie > 0 || g.kind == BOARD_SD_UNREADABLE);
        }
    }
    fresh(NULL);
    pull();
    CHECK(look().kind == BOARD_SD_NONE);
    fresh(NULL);
    s_fail_open = SD_SPEED_LOWEST;
    CHECK(look().kind == BOARD_SD_UNREADABLE);
    fresh(NULL);
    s_a.id.sectors = 0;
    CHECK(look().kind == BOARD_SD_UNREADABLE);
}

static void test_format(void)
{
    static const char *const fs[] = {NULL, "exfat", "fat", "ntfs"};
    CHECK(sd_fat32_plan(SECTORS, &s_plan));
    for (int i = 0; i < 4; i++) {
        fresh(fs[i]);
        const board_sd_found_t want = look();
        /* Up to the first write: count the calls. */
        s_event = pull;
        s_calls = 0;
        s_at = 1 << 30;
        format(&want);
        const int all = s_calls;
        void (*const ev[])(void) = {swap, pull, stop_reading, change, twin};
        for (int e = 0; e < 5; e++) {
            for (int at = 1; at <= all; at++) {
                fresh(fs[i]);
                s_event = ev[e];
                s_at = at;
                const sd_format_t r = format(&want);
                CHECK(s_b.writes == 0);                         /* never the other card */
                CHECK(r != SD_FORMAT_CHANGED || s_a.writes == 0);
                CHECK(r != SD_FORMAT_UNREAD || s_a.writes == 0);
                CHECK(r != SD_FORMATTED);                       /* the model can't read back */
            }
        }
        /* Each other kind, another size, name, maker or date, other content: refused, and nothing written. */
        for (int k = 0; k <= BOARD_SD_OTHER + 5; k++) {
            board_sd_found_t w = want;
            w.kind = k < BOARD_SD_OTHER + 1 ? (board_sd_kind_t)k : want.kind;
            w.sectors -= k == BOARD_SD_OTHER + 1;
            w.name[2] ^= k == BOARD_SD_OTHER + 2;
            w.maker ^= k == BOARD_SD_OTHER + 3;
            w.made ^= k == BOARD_SD_OTHER + 4;
            w.sum ^= k == BOARD_SD_OTHER + 5;
            if (w.kind == want.kind && k <= BOARD_SD_OTHER) {
                continue;
            }
            fresh(fs[i]);
            CHECK(format(&w) == SD_FORMAT_CHANGED && s_a.writes == 0 && s_faster == 0);
        }
        /* One read in two looks fails: nothing is written. */
        for (int n = 1; n <= 20; n++) {
            fresh(fs[i]);
            s_lie = n;
            const sd_format_t r = format(&want);
            CHECK(s_faster || (r == SD_FORMAT_UNREAD && s_a.writes == 0));
        }
    }
    /* A card that doesn't start at the first speed: the next one. */
    fresh("exfat");
    const board_sd_found_t want = look();
    s_fail_open = 0;
    s_faster = 0;
    CHECK(format(&want) == SD_FORMAT_CUT && s_faster == 3);
    /* A first write that fails leaves the card as it was, or marked; the slower tries check the card again. */
    fresh("exfat");
    s_bad_writes = 1 << 20;
    CHECK(format(&want) == SD_FORMAT_CUT && s_a.writes == 0);
    fresh("exfat");
    s_a.s8192[5] = 'N';
    const board_sd_found_t other = look();
    CHECK(other.kind == BOARD_SD_OTHER && format(&other) == SD_FORMAT_CUT && s_a.writes > 0);
    fresh("exfat");                     /* it was something else when it was confirmed */
    CHECK(format(&other) == SD_FORMAT_CHANGED && s_a.writes == 0);
    /* Swapped for its twin after a write that failed: not touched at the next speed either, unless formatting it was not finished. */
    for (int writes = 0; writes < 2; writes++) {
        for (int at = 1; at < 60; at++) {
            fresh("fat");
            s_b = s_a;
            s_b.s8192[67] ^= 1;
            const board_sd_found_t fat = look();
            s_calls = 0;
            s_at = at;
            s_event = swap;
            s_bad_writes = writes ? 0 : 1 << 20;
            CHECK(format(&fat) != SD_FORMATTED && s_b.writes == 0);
        }
    }
    /* A read error before the first write ends it, at every speed. */
    for (int n = 0; n < 6; n++) {
        fresh("exfat");
        s_event = stop_reading;
        s_at = 1 << 30;
        s_calls = 0;
        look();
        s_at = s_calls + n + 1;
        const sd_format_t r = format(&want);
        CHECK(s_a.writes ? r == SD_FORMAT_CUT : r == SD_FORMAT_UNREAD && s_faster <= 1);
    }
    /* What is not to be formatted isn't, whoever asks. */
    for (int k = BOARD_SD_NONE; k < BOARD_SD_FAT; k++) {
        board_sd_found_t w = want;
        w.kind = (board_sd_kind_t)k;
        fresh("exfat");
        CHECK(format(&w) == SD_FORMAT_CHANGED && s_a.writes == 0);
        fresh("exfat");
        stop_reading();
        CHECK(format(&w) == SD_FORMAT_UNREAD && s_a.writes == 0);
    }
}

int main(void)
{
    test_look();
    test_format();
    return DONE();
}
