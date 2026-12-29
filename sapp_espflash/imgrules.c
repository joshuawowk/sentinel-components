/* Image, offset and chip rules, see imgrules.h. */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "imgrules.h"

typedef struct {
    const char *key, *name;
    uint32_t boot;
    bool flashable;
} chip_t;

static const chip_t CHIPS[CHIP_COUNT] = {
    {"esp8266", "ESP8266", 0x0, false},   {"esp32", "ESP32", 0x1000, true},     {"esp32s2", "ESP32-S2", 0x1000, true},
    {"esp32c3", "ESP32-C3", 0x0, true},   {"esp32s3", "ESP32-S3", 0x0, true},   {"esp32c2", "ESP32-C2", 0x0, true},
    {"esp32c5", "ESP32-C5", 0x2000, true}, {"esp32h2", "ESP32-H2", 0x0, true},  {"esp32c6", "ESP32-C6", 0x0, true},
    {"esp32p4", "ESP32-P4", 0x2000, true}, {"esp32c61", "ESP32-C61", 0x0, true}, {"esp32s31", "ESP32-S31", 0x2000, true},
    {"esp32h21", "ESP32-H21", 0x0, true}, {"esp32h4", "ESP32-H4", 0x2000, true},
};

const char *chip_key(int chip)
{
    return chip >= 0 && chip < CHIP_COUNT ? CHIPS[chip].key : "";
}

const char *chip_name(int chip)
{
    return chip >= 0 && chip < CHIP_COUNT ? CHIPS[chip].name : "unknown chip";
}

bool chip_flashable(int chip)
{
    return chip >= 0 && chip < CHIP_COUNT && CHIPS[chip].flashable;
}

uint32_t chip_bootloader_offset(int chip)
{
    return chip >= 0 && chip < CHIP_COUNT ? CHIPS[chip].boot : 0;
}

int chip_from_name(const char *name)
{
    char k[24];
    size_t n = 0;
    if (!name) {
        return CHIP_UNKNOWN;
    }
    for (; *name && n + 1 < sizeof(k); name++) {
        if (*name == '-' || *name == '_' || *name == ' ') {
            continue;
        }
        k[n++] = (char)tolower((unsigned char)*name);
    }
    k[n] = 0;
    for (int i = 0; i < CHIP_COUNT; i++) {
        if (!strcmp(k, CHIPS[i].key)) {
            return i;
        }
    }
    return CHIP_UNKNOWN;
}

chipchk_t chip_check(const char *image_chip, int connected)
{
    if (!chip_flashable(connected)) {
        return CHIPCHK_NOT_FLASHABLE;
    }
    if (!image_chip || !image_chip[0]) {
        return CHIPCHK_NO_INFO;
    }
    int want = chip_from_name(image_chip);
    if (want == CHIP_UNKNOWN) {
        return CHIPCHK_UNKNOWN_NAME;
    }
    return want == connected ? CHIPCHK_OK : CHIPCHK_MISMATCH;
}

void chip_explain(char *out, size_t cap, const char *image_chip, int connected, chipchk_t r)
{
    switch (r) {
    case CHIPCHK_OK:
        snprintf(out, cap, "The image is built for %s, the chip that answered.", chip_name(connected));
        break;
    case CHIPCHK_NO_INFO:
        snprintf(out, cap, "The image does not say which chip it is for. Check that it is for %s.", chip_name(connected));
        break;
    case CHIPCHK_MISMATCH:
        snprintf(out, cap, "This image is built for %s but the connected chip is %s. It would not start there, so it was not written.",
                 chip_name(chip_from_name(image_chip)), chip_name(connected));
        break;
    case CHIPCHK_UNKNOWN_NAME:
        snprintf(out, cap, "The image names the chip \"%s\", which this app does not know, so it cannot tell whether it fits %s.",
                 image_chip ? image_chip : "", chip_name(connected));
        break;
    case CHIPCHK_NOT_FLASHABLE:
    default:
        snprintf(out, cap, "%s cannot be flashed with this app.", chip_name(connected));
        break;
    }
}

/* ---- offsets ---- */

bool off_parse(const char *text, uint32_t *out)
{
    if (!text) {
        return false;
    }
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    int base = 10;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text += 2;
    }
    uint64_t v = 0;
    int digits = 0;
    for (; *text; text++) {
        int d;
        if (*text >= '0' && *text <= '9') {
            d = *text - '0';
        } else if (base == 16 && *text >= 'a' && *text <= 'f') {
            d = *text - 'a' + 10;
        } else if (base == 16 && *text >= 'A' && *text <= 'F') {
            d = *text - 'A' + 10;
        } else {
            break;
        }
        v = v * (uint64_t)base + (uint64_t)d;
        digits++;
        if (v > 0x7FFFFFFFu) {
            return false;
        }
    }
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
        text++;
    }
    if (!digits || *text) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

bool off_valid(uint32_t off)
{
    return off % FLASH_SECTOR == 0;
}

uint32_t flashsize_parse(const char *text)
{
    static const struct {
        const char *s;
        uint32_t bytes;
    } T[] = {{"256KB", 256u << 10}, {"512KB", 512u << 10}, {"1MB", 1u << 20},   {"2MB", 2u << 20},
             {"4MB", 4u << 20},     {"8MB", 8u << 20},     {"16MB", 16u << 20}, {"32MB", 32u << 20},
             {"64MB", 64u << 20},   {"128MB", 128u << 20}};
    if (!text) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        if (!strcmp(text, T[i].s)) {
            return T[i].bytes;
        }
    }
    return 0;
}

/* ---- what is on the card ---- */

const uint32_t IMG_OFFSET_CHOICES[4] = {0x0, 0x1000, 0x8000, 0x10000};

static bool ends_with_ci(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lx = strlen(suffix);
    if (ls < lx) {
        return false;
    }
    for (size_t i = 0; i < lx; i++) {
        if (tolower((unsigned char)s[ls - lx + i]) != tolower((unsigned char)suffix[i])) {
            return false;
        }
    }
    return true;
}

img_kind_t img_classify(const char *name, bool is_dir, bool dir_has_flasher_args)
{
    if (!name || !name[0] || name[0] == '.') {
        return IMG_NONE;
    }
    if (is_dir) {
        return dir_has_flasher_args ? IMG_BUILD : IMG_NONE;
    }
    if (!ends_with_ci(name, ".bin") || strlen(name) <= 4) {
        return IMG_NONE;
    }
    if (ends_with_ci(name, "-merged.bin") || ends_with_ci(name, "-factory.bin")) {
        return IMG_MERGED;
    }
    return IMG_BIN;
}

void img_sidecar_names(const char *bin_name, char *first, char *second, size_t cap)
{
    snprintf(first, cap, "%s.offset", bin_name);
    size_t n = strlen(bin_name);
    if (n > 4 && ends_with_ci(bin_name, ".bin")) {
        n -= 4;
    }
    snprintf(second, cap, "%.*s.offset", (int)n, bin_name);
}

/* ---- regions ---- */

regcheck_t regions_check(const region_t *r, int n, uint32_t flash_size, int *bad)
{
    if (bad) {
        *bad = -1;
    }
    if (n <= 0) {
        return REG_EMPTY;
    }
    for (int i = 0; i < n; i++) {
        if (r[i].len == 0) {
            if (bad) {
                *bad = i;
            }
            return REG_EMPTY;
        }
        if (!off_valid(r[i].off)) {
            if (bad) {
                *bad = i;
            }
            return REG_UNALIGNED;
        }
        if ((uint64_t)r[i].off + pad4(r[i].len) > 0xFFFFFFFFu || pad4(r[i].len) < r[i].len) {
            if (bad) {
                *bad = i;
            }
            return REG_TOO_LONG;
        }
    }
    for (int i = 0; i < n; i++) {
        uint64_t ai = r[i].off, ei = ai + pad4(r[i].len);
        for (int k = i + 1; k < n; k++) {
            uint64_t ak = r[k].off, ek = ak + pad4(r[k].len);
            if (ai < ek && ak < ei) {
                if (bad) {
                    *bad = ai >= ak ? i : k;        /* the later one of the two */
                }
                return REG_OVERLAP;
            }
        }
    }
    if (flash_size) {
        for (int i = 0; i < n; i++) {
            if ((uint64_t)r[i].off + pad4(r[i].len) > flash_size) {
                if (bad) {
                    *bad = i;
                }
                return REG_BEYOND_FLASH;
            }
        }
    }
    return REG_OK;
}

const char *regcheck_text(regcheck_t c)
{
    switch (c) {
    case REG_OK: return "ok";
    case REG_EMPTY: return "nothing to write";
    case REG_UNALIGNED: return "an offset is not a multiple of 4096";
    case REG_OVERLAP: return "two files overlap in flash";
    case REG_BEYOND_FLASH: return "a file does not fit in the target's flash";
    case REG_TOO_LONG: return "a file is too long for a 32-bit flash address";
    }
    return "?";
}

wcheck_t write_check(bool sec_known, bool flash_enc, bool secure_boot, bool secure_dl,
                     uint32_t flash_size, uint32_t built_for, uint32_t *use_size)
{
    *use_size = flash_size;
    if (sec_known && secure_dl) {
        return WCHK_SECURE_DL;
    }
    if (sec_known && flash_enc) {
        return WCHK_FLASH_ENC;
    }
    if (sec_known && secure_boot) {
        return WCHK_SECURE_BOOT;
    }
    if (!flash_size) {
        if (!built_for) {
            return WCHK_SIZE_UNKNOWN;
        }
        *use_size = built_for;
    }
    return WCHK_OK;
}

const char *wcheck_text(wcheck_t c)
{
    switch (c) {
    case WCHK_OK: return "ok";
    case WCHK_FLASH_ENC: return "the target has flash encryption on: a plain image would not boot, not written";
    case WCHK_SECURE_BOOT: return "the target has secure boot on: an unsigned image would not boot, not written";
    case WCHK_SECURE_DL: return "the target is in secure download mode: it cannot be written this way";
    case WCHK_SIZE_UNKNOWN: return "the target's flash size is unknown and the image does not give one: not written";
    }
    return "?";
}

/* ---- backups ---- */

void backup_name(char *out, size_t cap, const uint8_t mac[6], int year, int mon, int day, int hour, int min, int sec)
{
    char date[24];
    if (year < 2020) {
        snprintf(date, sizeof(date), "nodate");
    } else {
        snprintf(date, sizeof(date), "%04d%02d%02d-%02d%02d%02d", year, mon, day, hour, min, sec);
    }
    snprintf(out, cap, "%02x%02x%02x%02x%02x%02x-%s.bin", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], date);
}
