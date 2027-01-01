/*
 * nvs_set_blob() and power cuts, on ESP-IDF's own NVS code: after a cut at any word written or sector erased, the next start must
 * find the old value or the new one. ESP-IDF up to 6.1.1 loses both at one point (idf_fixes/nvs_page/README.md).
 * Exit status: 0 nothing lost, 1 something lost, 2 the test itself failed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_partition.h"
#include "nvs.h"
#include "nvs_flash.h"

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 16); }
/* ---- a power cut ---- */
/*
 * After `cut_in` more words written or sectors erased the flash stands still: nothing that follows changes it, until power_on().
 * (esp_partition_fail_after() fails one call only and lets the next ones through, so the code under test cleans up on a flash that is
 * supposed to have no power.) The word or sector at the cut itself is done in part: some of its bits, at random.
 */
static size_t cut_in = SIZE_MAX;
static bool dead, half_done;
esp_err_t __real_esp_partition_write(const esp_partition_t *p, size_t at, const void *src, size_t n);
esp_err_t __real_esp_partition_write_raw(const esp_partition_t *p, size_t at, const void *src, size_t n);
esp_err_t __real_esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t n);
static esp_err_t wr(const esp_partition_t *p, size_t at, const void *src, size_t n)
{
    if (dead) return ESP_FAIL;
    size_t words = (n + 3) / 4;
    if (cut_in == SIZE_MAX || words <= cut_in) {
        cut_in -= cut_in == SIZE_MAX ? 0 : words;
        return __real_esp_partition_write(p, at, src, n);
    }
    if (cut_in) __real_esp_partition_write(p, at, src, cut_in * 4);
    if (half_done) {
        uint32_t w;
        memcpy(&w, (const uint8_t *)src + cut_in * 4, 4);
        w |= rnd();                     /* a 1 is a bit that was not programmed yet */
        __real_esp_partition_write(p, at + cut_in * 4, &w, 4);
    }
    dead = true;
    return ESP_FAIL;
}
esp_err_t __wrap_esp_partition_write(const esp_partition_t *p, size_t at, const void *src, size_t n) { return wr(p, at, src, n); }
esp_err_t __wrap_esp_partition_write_raw(const esp_partition_t *p, size_t at, const void *src, size_t n) { return wr(p, at, src, n); }
esp_err_t __wrap_esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t n)
{
    if (dead) return ESP_FAIL;
    for (size_t o = 0; o < n; o += 4096) {
        if (cut_in == 0) {
            if (half_done) {            /* some bits are 1 already */
                static uint32_t sec[1024];
                esp_partition_read(p, at + o, sec, 4096);
                for (int i = 0; i < 1024; i++) sec[i] |= rnd() ^ (rnd() << 16);
                __real_esp_partition_erase_range(p, at + o, 4096);
                __real_esp_partition_write(p, at + o, sec, 4096);
            }
            dead = true;
            return ESP_FAIL;
        }
        cut_in -= cut_in == SIZE_MAX ? 0 : 1;
        esp_err_t e = __real_esp_partition_erase_range(p, at + o, 4096);
        if (e != ESP_OK) return e;
    }
    return ESP_OK;
}
/* The size of the NVS partition: 64 KiB (partitions.csv), or less, as the 24 KiB that the launcher gives an app without a table */
static size_t nvs_size = 0x10000;
const esp_partition_t *__real_esp_partition_find_first(esp_partition_type_t t, esp_partition_subtype_t st, const char *label);
const esp_partition_t *__wrap_esp_partition_find_first(esp_partition_type_t t, esp_partition_subtype_t st, const char *label)
{
    static esp_partition_t small;
    const esp_partition_t *p = __real_esp_partition_find_first(t, st, label);
    if (!p || p->subtype != ESP_PARTITION_SUBTYPE_DATA_NVS || nvs_size == p->size) return p;
    small = *p;
    small.size = (uint32_t)nvs_size;
    return &small;
}
static void power_on(void) { cut_in = SIZE_MAX; dead = false; }

#define PART 0x10000
#define KEY_BLOB "blob"
static const esp_partition_t *part;
static uint8_t old_val[6000], new_val[6000], got[6000], snap[PART];
static long all_cuts, all_lost;

#define OK(x) do { esp_err_t e_ = (x); if (e_ != ESP_OK) { printf("%s:%d: %s: %s\n", __FILE__, __LINE__, #x, esp_err_to_name(e_)); exit(2); } } while (0)

static void fill(uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)rnd();
}

static esp_err_t set_blob(const uint8_t *p, size_t n)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open("ns", NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    e = nvs_set_blob(h, KEY_BLOB, p, n);
    nvs_close(h);
    return e;
}

static bool holds(const uint8_t *p, size_t n)
{
    nvs_handle_t h;
    size_t len = sizeof(got);
    OK(nvs_open("ns", NVS_READONLY, &h));
    esp_err_t e = nvs_get_blob(h, KEY_BLOB, got, &len);
    nvs_close(h);
    return e == ESP_OK && len == n && memcmp(got, p, n) == 0;
}

static esp_err_t set_int(const char *key, int32_t v)
{
    nvs_handle_t h;
    OK(nvs_open("ns", NVS_READWRITE, &h));
    esp_err_t e = nvs_set_i32(h, key, v);
    nvs_close(h);
    return e;
}

/*
 * A partition of `size` bytes with `saves` saves of an n-byte blob behind it (what the pages look like depends on them), then one
 * more save, cut after 0, 1, 2... words until it gets through.
 */
static void sweep(size_t size, size_t n, int saves, bool half)
{
    long cuts = 0, lost = 0, first = -1, other = 0;
    nvs_flash_deinit();
    nvs_size = size;
    OK(esp_partition_erase_range(part, 0, PART));
    OK(nvs_flash_init());
    OK(set_int("other", 7));
    for (int i = 0; i < saves; i++) {
        fill(old_val, n);
        OK(set_blob(old_val, n));
        if (saves > 2) OK(set_int("x", (int32_t)rnd()));
    }
    fill(new_val, n);
    OK(nvs_flash_deinit());
    OK(esp_partition_read(part, 0, snap, size));
    for (size_t c = 0;; c++) {
        OK(esp_partition_erase_range(part, 0, size));
        OK(esp_partition_write(part, 0, snap, size));
        OK(nvs_flash_init());
        half_done = half;
        cut_in = c;
        set_blob(new_val, n);
        bool was_cut = dead;
        nvs_flash_deinit();
        power_on();
        OK(nvs_flash_init());
        if (!was_cut) {
            if (!holds(new_val, n)) { printf("a save that was not cut is not there\n"); exit(2); }
            break;
        }
        cuts++;
        if (!holds(old_val, n) && !holds(new_val, n)) {
            lost++;
            if (first < 0) first = (long)c;
        }
        nvs_handle_t h;
        int32_t v = 0;
        OK(nvs_open("ns", NVS_READONLY, &h));
        nvs_get_i32(h, "other", &v);
        nvs_close(h);
        other += v != 7;
        OK(nvs_flash_deinit());
    }
    if (lost || other)
        printf("%2u KiB, %4u bytes, save %2d, %s words: %5ld cuts, %ld lost the blob (the first after %ld words), %ld another key\n",
               (unsigned)size / 1024, (unsigned)n, saves + 1, half ? "half" : "whole", cuts, lost, first, other);
    all_cuts += cuts;
    all_lost += lost + other;
}

void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_NONE);
    nvs_flash_init();
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NULL);
    if (!part) exit(2);
    static const size_t sizes[] = {0x3000, 0x6000, 0x10000}, blobs[] = {1, 8, 100, 1000, 2000, 3900, 6000};
    sweep(0x3000, 8, 1, false);         /* the smallest case that loses both: an 8-byte blob saved twice */
    for (int s = 0; s < 3; s++)
        for (int b = 0; b < 7; b++) {
            if (blobs[b] * 2 + 2500 > sizes[s] - 4096) continue;        /* no room for both values */
            sweep(sizes[s], blobs[b], 1, false);
            sweep(sizes[s], blobs[b], 2, false);
            sweep(sizes[s], blobs[b], 10, false);
            sweep(sizes[s], blobs[b], 11, true);
        }
    printf("%ld cuts, %ld lost\n", all_cuts, all_lost);
    exit(all_cuts < 1000 ? 2 : all_lost != 0);
}
