/* tab5_board/sd.c, included, over stand-ins for ESP-IDF: which cards board_sd_look() lets through and board_sd_format() writes to, mounted or
 * not, lent, over SPI, taken out, swapped for its twin. The steps without the hardware: test_sd_format.c and test_sd_fat32.c. */
#include <string.h>
#include "../../tab5_board/sd.c"
#include "t.h"

#define SECTORS 15523840u
#define START   20000u                  /* sectors kept: the zeros end at 16448 */
typedef struct {
    uint8_t (*b)[512];
    struct {
        uint32_t at;
        uint8_t b[512];
    } far[4];
    int nfar, writes, serial;
} disk_t;
static disk_t s_a, s_b, *s_in;          /* in the slot; NULL: none */
static const sdmmc_card_t *s_on;        /* the one that was started last */
static bool s_spi_only, s_no_mem, s_no_dma, s_mounts;
static int s_bad_read = -1, s_fast_writes_fail, s_slots, s_unmounts, s_locked, s_status, s_early;
static uint32_t s_done, s_total;

int xSemaphoreCreateMutexStatic(StaticSemaphore_t *b) { (void)b; return 1; }
void xSemaphoreTake(SemaphoreHandle_t s, int ticks) { (void)s; (void)ticks; CHECK(s_locked++ == 0); }
void xSemaphoreGive(SemaphoreHandle_t s) { (void)s; CHECK(--s_locked == 0); }
void *heap_caps_aligned_alloc(size_t align, size_t size, int caps)
{
    return s_no_mem || (s_no_dma && caps & MALLOC_CAP_DMA) ? NULL : aligned_alloc(align, size);
}
esp_err_t sd_card_do_sd(int slot, sdmmc_command_t *c) { (void)slot; (void)c; return ESP_OK; }
esp_err_t sd_card_do_spi(int slot, sdmmc_command_t *c) { (void)slot; (void)c; return ESP_OK; }
void sd_card_finish_on_restart(void) { }
sd_wake_t sd_wake(const sd_wake_pins_t *p) { (void)p; return SD_WAKE_SILENT; }

static void started(const sdmmc_host_t *h, sdmmc_card_t *c)
{
    *c = (sdmmc_card_t){.host = *h, .csd = {SECTORS, 512}, .cid = {3, 0x5344, 0x80, s_in->serial, 0x1A5, "SU08G"}, .is_mem = 1};
    s_on = c;
}

esp_err_t sdmmc_host_init(void) { return ESP_OK; }
esp_err_t sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *c)
{
    CHECK(slot == 0 && c->clk == 43 && s_slots++ == 0 && !s_card);          /* never beside a mounted card */
    return ESP_OK;
}
esp_err_t sdmmc_host_deinit_slot(int slot) { CHECK(slot == 0 && --s_slots == 0); s_on = NULL; return ESP_OK; }
esp_err_t sdmmc_card_init(const sdmmc_host_t *h, sdmmc_card_t *c)
{
    if (!s_in || s_spi_only) {
        return ESP_ERR_TIMEOUT;
    }
    started(h, c);
    return ESP_OK;
}
esp_err_t sdmmc_get_status(sdmmc_card_t *c) { CHECK(c == s_card); s_status++; return s_in && s_on == c ? ESP_OK : ESP_ERR_TIMEOUT; }

static uint8_t *sector(disk_t *d, size_t at)
{
    if (at < START) {
        return d->b[at];
    }
    for (int i = 0; i < d->nfar; i++) {
        if (d->far[i].at == at) {
            return d->far[i].b;
        }
    }
    if (d->nfar == 4) {
        abort();
    }
    d->far[d->nfar].at = (uint32_t)at;
    return memset(d->far[d->nfar++].b, 0, 512);
}

esp_err_t sdmmc_read_sectors(sdmmc_card_t *c, void *dst, size_t at, size_t n)
{
    CHECK(s_locked == 1);
    if (!s_in || s_on != c || (int)at == s_bad_read) {
        return ESP_ERR_INVALID_CRC;
    }
    for (size_t i = 0; i < n; i++) {
        memcpy((uint8_t *)dst + 512 * i, sector(s_in, at + i), 512);
    }
    return ESP_OK;
}
esp_err_t sdmmc_write_sectors(sdmmc_card_t *c, const void *src, size_t at, size_t n)
{
    CHECK(s_locked == 1 && !s_card);                /* the file system is off */
    s_early += c->host.max_freq_khz < SDMMC_FREQ_DEFAULT;
    if (!s_in || s_on != c || (c->host.max_freq_khz == SDMMC_FREQ_HIGHSPEED && s_fast_writes_fail && s_in->writes >= s_fast_writes_fail)) {
        return ESP_ERR_TIMEOUT;
    }
    s_in->writes++;
    for (size_t i = 0; i < n; i++) {
        memcpy(sector(s_in, at + i), (const uint8_t *)src + 512 * i, 512);
    }
    return ESP_OK;
}

static sdmmc_card_t s_mounted;
esp_err_t esp_vfs_fat_sdmmc_mount(const char *at, const sdmmc_host_t *h, const sdmmc_slot_config_t *s, const esp_vfs_fat_sdmmc_mount_config_t *c,
                                  sdmmc_card_t **out)
{
    CHECK(!strcmp(at, "/sdcard") && s->d3 == 42 && !c->format_if_mount_failed);
    if (!s_in || s_spi_only || !s_mounts) {
        return !s_in || s_spi_only ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }
    started(h, &s_mounted);
    *out = &s_mounted;
    return ESP_OK;
}
esp_err_t esp_vfs_fat_sdspi_mount(const char *at, const sdmmc_host_t *h, const sdspi_device_config_t *s, const esp_vfs_fat_sdmmc_mount_config_t *c,
                                  sdmmc_card_t **out)
{
    CHECK(!strcmp(at, "/sdcard") && s->gpio_cs == 42 && !c->format_if_mount_failed);
    if (!s_in) {
        return ESP_ERR_TIMEOUT;
    }
    started(h, &s_mounted);
    *out = &s_mounted;
    return ESP_OK;
}
esp_err_t esp_vfs_fat_sdcard_unmount(const char *at, sdmmc_card_t *c) { CHECK(at && c == s_card); s_unmounts++; s_on = NULL; return ESP_OK; }

/* ---- the cards */
static void boot(uint8_t *b, bool fat, uint8_t id)
{
    memset(b, 0, 512);
    memcpy(b, fat ? "\xEB\x58\x90" "MSDOS5.0" : "\xEB\x76\x90" "EXFAT   ", 11);
    b[67] = id;
    memcpy(b + 82, fat ? "FAT32   " : "        ", 8);
    b[510] = 0x55;
    b[511] = 0xAA;
}

static void disk(disk_t *d, const char *fs, uint8_t id)
{
    uint8_t (*b)[512] = d->b ? d->b : malloc(START * 512);
    memset(b, 0, START * 512);
    *d = (disk_t){.b = b, .serial = 0x1234};        /* both have the same identification */
    if (*fs != 'b') {
        for (int i = 0; i < (*fs == '2' ? 2 : 1); i++) {
            b[0][450 + 16 * i] = 7;
            b[0][454 + 16 * i] = (uint8_t)(63 + i);
        }
        b[0][510] = 0x55;
        b[0][511] = 0xAA;
        boot(b[63], *fs != 'e', id);
        memset(b[64], 0x83, 512);                   /* "2": what the Tab5 doesn't know, beside FAT */
    }
}

/* fs: "fat", "2 partitions", "exfat", "blank" */
static void fresh(const char *fs)
{
    s_lent = s_spi_only = s_no_mem = s_no_dma = false;
    board_sd_unmount();
    disk(&s_a, fs, 1);
    disk(&s_b, fs, 2);
    s_in = &s_a;
    s_mounts = *fs == 'f' || *fs == '2';
    s_bad_read = -1;
    s_fast_writes_fail = s_unmounts = s_status = s_early = 0;
    s_done = s_total = 0;
}

static board_sd_found_t look(void)
{
    board_sd_found_t f;
    board_sd_look(&f);
    CHECK(s_slots == 0 && s_a.writes + s_b.writes == 0);
    return f;
}

static void progress(void *user, uint32_t done, uint32_t total) { CHECK(user == &s_done && done <= total); s_done = done; s_total = total; }
static esp_err_t format(const board_sd_found_t *f)
{
    const esp_err_t e = board_sd_format(f, progress, &s_done);
    CHECK(s_slots == 0 && s_b.writes == 0 && s_early == 0);
    CHECK(e == ESP_OK || e == ESP_FAIL || s_a.writes == 0);
    return e;
}

static void test_look(void)
{
    fresh("fat");
    board_sd_found_t f = look();
    CHECK(f.kind == BOARD_SD_UNREADABLE);           /* FAT, and it isn't mounted */
    CHECK(board_sd_mount() == ESP_OK);
    f = look();
    CHECK(f.kind == BOARD_SD_FAT && f.parts == 1 && f.sectors == SECTORS && f.serial == 0x1234 && !strcmp(f.name, "SU08G") && board_sd_mounted());
    for (int i = 0; i < 2; i++) {                   /* mounted, and it can't be read */
        s_bad_read = i ? 63 : 0;
        CHECK(look().kind == BOARD_SD_UNREADABLE);
    }
    s_bad_read = -1;
    s_a.b[63][82] = 'X';                            /* mounted, and not FAT */
    CHECK(look().kind == BOARD_SD_UNREADABLE);
    s_on = NULL;                                    /* out and in again */
    CHECK(look().kind == BOARD_SD_NONE && board_sd_mounted());
    fresh("2 partitions");
    board_sd_mount();
    f = look();
    CHECK(f.kind == BOARD_SD_FAT && f.parts == 2);
    s_lent = true;
    CHECK(look().kind == BOARD_SD_NONE && format(&f) == ESP_ERR_INVALID_STATE);
    fresh("fat");
    s_spi_only = true;
    CHECK(board_sd_mount() == ESP_OK && board_sd_is_spi() && look().kind == BOARD_SD_SPI);
    CHECK(format(&f) == ESP_ERR_INVALID_STATE && board_sd_mounted() && s_unmounts == 0);
    static const struct {
        const char *fs;
        board_sd_kind_t kind;
    } t[] = {{"exfat", BOARD_SD_EXFAT}, {"blank", BOARD_SD_BLANK}};
    for (int i = 0; i < 2; i++) {
        fresh(t[i].fs);
        CHECK(board_sd_mount() != ESP_OK && look().kind == t[i].kind);
        s_bad_read = 0;
        CHECK(look().kind == BOARD_SD_UNREADABLE);
        s_bad_read = -1;
        s_no_dma = true;
        CHECK(look().kind == t[i].kind);
        s_no_mem = true;
        CHECK(look().kind == BOARD_SD_UNREADABLE);
        s_in = NULL;
        s_no_mem = false;
        CHECK(look().kind == BOARD_SD_NONE);
    }
}

static void test_format(void)
{
    static const char *const fs[] = {"fat", "2 partitions", "exfat", "blank"};
    for (int i = 0; i < 4; i++) {
        const bool mounted = i < 2;
        fresh(fs[i]);
        board_sd_mount();
        const board_sd_found_t want = look();
        CHECK(want.kind >= BOARD_SD_FAT);
        CHECK(format(&want) == ESP_OK && s_unmounts == mounted && !board_sd_mounted() && s_done == s_total && s_total > 16384);
        CHECK(s_a.b[0][450] == 0x0C && !memcmp(s_a.b[8192] + 82, "FAT32", 5));
        /* What the caller confirmed isn't what is in there: nothing is written, and a mounted card stays mounted. */
        for (int k = BOARD_SD_NONE; k <= BOARD_SD_OTHER; k++) {
            board_sd_found_t w = want;
            w.kind = (board_sd_kind_t)k;
            fresh(fs[i]);
            board_sd_mount();
            CHECK(w.kind == want.kind || format(&w) == (k < BOARD_SD_FAT ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_FOUND));
            CHECK(!mounted || k == BOARD_SD_FAT || board_sd_mounted());
        }
        board_sd_found_t w = want;
        w.sectors = 70000;
        CHECK(format(&w) == ESP_ERR_INVALID_SIZE);
        w.sectors = 0x80000000u;
        CHECK(format(&w) == ESP_ERR_INVALID_SIZE);
        fresh(fs[i]);
        board_sd_mount();
        s_no_mem = true;
        CHECK(format(&want) == ESP_ERR_NO_MEM && board_sd_mounted() == mounted);
        s_no_mem = false;
        /* Out, or out and in again. */
        s_on = NULL;
        CHECK(!mounted || (format(&want) == ESP_ERR_NOT_FOUND && s_unmounts == 0));
        s_in = NULL;
        CHECK(format(&want) == ESP_ERR_NOT_FOUND);
        /* Its twin, with the same identification and the same kind of file system: mounted, or put in after the unmount. */
        for (int late = 0; late < 2 && i < 3; late++) {
            fresh(fs[i]);
            s_in = &s_b;
            if (!late) {
                board_sd_mount();
            }
            CHECK(format(&want) == ESP_ERR_NOT_FOUND);
        }
        /* Written to in a computer meanwhile; a read that fails. */
        fresh(fs[i]);
        s_a.b[i < 3 ? 63 : 1][100] ^= 1;
        CHECK(format(&want) == ESP_ERR_NOT_FOUND);
        fresh(fs[i]);
        s_bad_read = 0;
        CHECK(format(&want) == ESP_ERR_INVALID_RESPONSE);
        /* Writing fails at the highest speed, from the third write on: done at the next one. */
        fresh(fs[i]);
        board_sd_mount();
        s_fast_writes_fail = 3;
        CHECK(format(&want) == ESP_OK && s_a.writes > 100 && s_a.b[0][450] == 0x0C);
    }
}

int main(void)
{
    test_look();
    test_format();
    free(s_a.b);
    free(s_b.b);
    return DONE();
}
